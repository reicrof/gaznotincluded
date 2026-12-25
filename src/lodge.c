#include "grenville.h"
#include <fieldwork/editor_document.h>
#include <sys/stat.h>

// One authored scene. The game submits instances and live lights itself,
// never a second copy of the imported map's draw list.
enum { GEOMETRY, COLLIDERS, PROPS_GROUP, SPAWNS, LIGHTING, ENVIRONMENT, GROUPS };
static const char *const groups[] = {"Geometry", "Colliders", "Props", "SpawnPoints", "Lighting", "Environment"};
enum { BLACKOUT, POWERED, MOON, FOG, ENV_COUNT };
static const char *const env_names[] = {"Blackout", "Powered", "Moonlight", "Fog"};

typedef struct
{
   LightSettings defaults;
   LightRig rig;
   EditableMarker *lamps[LAMP_COUNT], *environment[ENV_COUNT];
   uint64_t hash;
} MapLighting;

static bool property(const cgltf_node *node, const char *key, char text[128])
{
   fw_map_marker_t marker = {.extras_json = node->extras.data};
   return fw_map_marker_string(&marker, key, text, 128) == FW_MAP_STRING;
}

static bool number(const cgltf_node *node, const char *key, float *out)
{
   char text[128], *end;
   if (!property(node, key, text))
      return false;
   *out = strtof(text, &end);
   return end != text && !*end && isfinite(*out);
}

static bool integer(const cgltf_node *node, const char *key, int min, int max, int *out)
{
   float n;
   if (!number(node, key, &n) || n < min || n > max || n != floorf(n))
      return false;
   *out = (int)n;
   return true;
}

static bool triple(const cgltf_node *node, const char *key, V *out)
{
   char text[128], tail;
   return property(node, key, text) && sscanf(text, "%f %f %f %c", &out->x, &out->y, &out->z, &tail) == 3 &&
          isfinite(out->x) && isfinite(out->y) && isfinite(out->z);
}

static V column(const float *m)
{
   return v(m[0], m[1], m[2]);
}

// A source may use TRS or the matrix form written by Fieldwork. Lodge boxes
// support X tilt followed by Y yaw. Reject shear or roll instead of dropping it.
static bool box_transform(const cgltf_node *node, fw_instance_t *box)
{
   float m[16];
   cgltf_node_transform_local(node, m);
   V x = column(m), y = column(m + 4), z = column(m + 8);
   box->center = column(m + 12);
   box->size = node->has_matrix ? v(len(x), len(y), len(z)) : column(node->scale);
   V size = box->size;
   if (!(size.x > 0 && size.y > 0 && size.z > 0) || len(size) > 500 || len(box->center) > 500)
      return false;
   box->yaw = atan2f(-x.z, x.x);
   box->tilt = atan2f(-z.y / size.z, y.y / size.y);
   fw_part_pose_t pose = fw_box_pose(*box);
   return len(sub(x, pose.x)) < .0001f && len(sub(y, pose.y)) < .0001f && len(sub(z, pose.z)) < .0001f;
}

// Three optional debug tables each add one top and two legs.
enum { DEBUG_BOXES = 9 };

static bool geometry(LodgeMap *map, const cgltf_node *node, bool collider)
{
   fw_instance_t b = {0};
   int layouts, tile, fixture = -2;
   if (!node->mesh || !box_transform(node, &b) || !integer(node, "layouts", 1, 7, &layouts))
      return false;
   if (collider)
   {
      char type[128];
      if (b.yaw != 0 || !property(node, "collision", type) || strcmp(type, "box"))
         return false;
   }
   else
   {
      if (!triple(node, "tint", &b.tint) || !integer(node, "tile", FW_CONCRETE, FW_SIGNAL, &tile) ||
          !integer(node, "fixture", -2, LAMP_COUNT - 1, &fixture))
         return false;
      b.tile = tile;
   }
   // Preserve the original submission order within each roster variant.
   for (int i = 0; i < COUNT(map->layouts); i++)
   {
      if (!(layouts & (1 << i)))
         continue;
      Lodge *l = &map->layouts[i];
      if (collider)
      {
         if (l->ns >= COUNT(l->solid) - DEBUG_BOXES)
            return false;
         l->solid[l->ns++] = (Wall){b.center, b.size, b.tilt};
      }
      else
      {
         if (l->n >= COUNT(l->art) - DEBUG_BOXES)
            return false;
         if (fixture != -2)
         {
            if (l->nl == COUNT(l->lights))
               return false;
            l->lights[l->nl].box = l->n;
            l->lights[l->nl++].source = fixture;
         }
         l->art[l->n++] = b;
      }
   }
   return true;
}

// Moving bodies and player starts must fit the routing grid. Scenery
// and the static snow plane can extend beyond the playable area.
static bool playable(V p)
{
   return fabsf(p.x) <= 44 && fabsf(p.z) <= 44 && p.y >= 0 && p.y <= 15;
}

static bool prop(LodgeMap *map, const cgltf_node *node)
{
   fw_instance_t b = {0};
   int part, kind, slot;
   char value[128];
   if (!box_transform(node, &b) || b.tilt != 0)
      return false;
   if (property(node, "part", value))
   {
      if (!integer(node, "part", 14, 31, &part) || b.size.x != b.size.y || b.size.x != b.size.z)
         return false;
      for (int i = 0; i < COUNT(map->layouts); i++)
      {
         Lodge *l = &map->layouts[i];
         if (l->nm == COUNT(l->mesh))
            return false;
         int k = l->nm++;
         l->mesh[k] = part;
         l->xyz[k] = b.center;
         l->scale[k] = b.size.x;
         l->angle[k] = -b.yaw;
      }
      return true;
   }
   if (!integer(node, "kind", CHAIR, LOG, &kind) || !integer(node, "slot", 0, PROPS - 1, &slot) ||
       map->props[slot].size.x || !playable(b.center) ||
       b.size.x < .05f || b.size.y < .05f || b.size.z < .05f ||
       b.size.x > 10 || b.size.y > 10 || b.size.z > 10)
      return false;
   map->props[slot] = (Furniture){.pos = b.center, .size = b.size, .kind = kind, .yaw = b.yaw};
   return true;
}

static bool read_lamp(MapLighting *lights, const cgltf_node *node, EditableMarker *m)
{
   char name[128], value[128];
   strcpy(name, m->name);
   for (char *p = name; *p; p++)
      if (*p == '_')
         *p = ' ';
   int i = 0;
   while (i < LAMP_COUNT && strcmp(lamp_names[i], name))
      i++;
   if (i == LAMP_COUNT || lights->lamps[i] || !property(node, "grenville_light", value) || strcmp(value, "point"))
      return false;
   lights->lamps[i] = m;
   Lamp *p = &lights->defaults.lamps[i];
   LampAxes *r = &lights->rig.lamps[i];
   p->position = column(m->local + 12);
   r->right = unit(column(m->local));
   r->direction = mul(unit(column(m->local + 8)), -1);
   int shadows, flicker;
   if (!triple(node, "light_color", &p->color) || !number(node, "intensity", &p->intensity) ||
       !number(node, "radius", &p->radius) || !integer(node, "shadows", 0, 1, &shadows) ||
       !integer(node, "flicker", 0, 1, &flicker) || !number(node, "pulse", &p->pulse) ||
       !number(node, "frequency", &p->frequency) || !number(node, "phase", &p->phase) ||
       !number(node, "sway", &p->sway) || !number(node, "sway_frequency", &p->swayFrequency) ||
       !property(node, "circuit", value) || (strcmp(value, "grid") && strcmp(value, "always")))
      return false;
   p->grid = !strcmp(value, "grid");
   p->shadows = shadows;
   p->flicker = flicker;
   return len(r->right) > .99f && len(r->direction) > .99f && fabsf(dot(r->direction, r->right)) < .0001f;
}

static bool environment(MapLighting *lights, const cgltf_node *node, EditableMarker *m)
{
   int i = 0;
   while (i < ENV_COUNT && strcmp(env_names[i], m->name))
      i++;
   if (i == ENV_COUNT || lights->environment[i])
      return false;
   lights->environment[i] = m;
   LightSettings *s = &lights->defaults;
   if (i == MOON)
   {
      V *c = &lights->rig.moonColor;
      return number(node, "intensity", &s->moon) && triple(node, "direction", &lights->rig.moonDirection) &&
             len(lights->rig.moonDirection) > .01f && len(lights->rig.moonDirection) < 10 &&
             triple(node, "light_color", c) && c->x >= 0 && c->y >= 0 && c->z >= 0 && len(*c) <= 4;
   }
   if (i == FOG)
      return number(node, "density", &s->density);
   return number(node, "ambient", &s->ambient[i]) && triple(node, "fog_color", &s->fog[i]);
}

static bool decode(EditorDocument *doc, LodgeMap *map, MapLighting *lights)
{
   bool seen[GROUPS] = {0}, spawn[MAXP] = {0};
   const cgltf_scene *scene = doc->gltf->scenes;
   for (size_t n = 0; n < scene->nodes_count; n++)
   {
      const cgltf_node *root = scene->nodes[n];
      int group = 0;
      while (group < GROUPS && (!root->name || strcmp(groups[group], root->name)))
         group++;
      if (group == GROUPS)
         continue;
      fw_instance_t origin = {0};
      if (seen[group] || !box_transform(root, &origin) || len(origin.center) || origin.yaw || origin.tilt ||
          len(sub(origin.size, v(1, 1, 1))) > .0001f)
         return false;
      seen[group] = true;
      for (size_t k = 0; k < root->children_count; k++)
      {
         const cgltf_node *node = root->children[k];
         EditableMarker *m = doc->markers[node - doc->gltf->nodes];
         if (node->children_count || (group >= PROPS_GROUP && !m))
            return false;
         int slot;
         switch (group)
         {
            case GEOMETRY:
            case COLLIDERS:
               if (!geometry(map, node, group == COLLIDERS))
                  return false;
               break;
            case PROPS_GROUP:
               if (!prop(map, node))
                  return false;
               break;
            case SPAWNS:
               if (!integer(node, "slot", 0, MAXP - 1, &slot) || spawn[slot])
                  return false;
               spawn[slot] = true;
               map->spawn[slot] = column(m->local + 12);
               break;
            case LIGHTING:
               if (!read_lamp(lights, node, m))
                  return false;
               break;
            case ENVIRONMENT:
               if (!environment(lights, node, m))
                  return false;
               break;
         }
      }
   }
   for (int i = 0; i < COUNT(map->layouts); ++i)
   {
      Lodge *l = &map->layouts[i];
      if (!l->n || !l->ns || !l->nm)
         return false;
      l->doors = i + 2;
      l->windows = 2 * (i + 1);
   }
   for (int i = 0; i < PROPS; ++i)
      if (!map->props[i].size.x)
         return false;
   for (int i = 0; i < MAXP; ++i)
      if (!spawn[i] || !playable(map->spawn[i]))
         return false;
   for (int i = 0; i < LAMP_COUNT; ++i)
      if (!lights->lamps[i])
         return false;
   for (int i = 0; i < ENV_COUNT; ++i)
      if (!lights->environment[i])
         return false;
   lights->hash = lighting_hash(&lights->defaults, &lights->rig);
   return lights->hash != 0;
}

// Fieldwork stages and validates the GLB from the same bytes that will be
// committed. Reopen on save so unrelated scene edits are retained.
static bool stage(EditorFile *file, const char *path, EditorDocument *edits, LodgeMap *map, MapLighting *lights)
{
   char error[256];
   if (!editor_file_stage(file, path, edits, (fw_component_catalog_t){0}, error, sizeof error))
   {
      fprintf(stderr, "%s: %s\n", path, error);
      return false;
   }
   if (!map)
      map = fw_alloc_push_struct(file->document->arena, LodgeMap);
   if (decode(file->document, map, lights))
      return true;
   fprintf(stderr, "%s: invalid lodge layout or lighting\n", path);
   editor_file_close(file);
   return false;
}

bool lighting_check_map(const char *path)
{
   EditorFile file;
   MapLighting lights = {0};
   if (!stage(&file, path, NULL, NULL, &lights))
      return false;
   editor_file_close(&file);
   return true;
}

const char *lodge_file(void)
{
   char path[4096];
   struct stat info;
   // Both paths are relative to this executable, even when a package is run from the source checkout.
   bool author = fw_game_asset_path("map-source", path, sizeof path) && !stat(path, &info) && S_ISDIR(info.st_mode);
   return author ? "map-source/grenville.glb" : "maps/grenville.glb";
}

bool lodge_load(App *g, const void *bytes, size_t length)
{
   const char *fileName = lodge_file();
   char path[4096];
   if (!fw_game_asset_path(fileName, path, sizeof path))
      return false;
   LodgeMap *map = fw_alloc_push_struct(g->game->engine, LodgeMap);
   MapLighting lights = {0};
   EditorFile file;
   if (!stage(&file, path, NULL, map, &lights))
      return false;
   if (bytes && (length != file.document->length || memcmp(bytes, file.document->bytes, length)))
   {
      editor_file_close(&file);
      return false;
   }
   g->map = map;
   g->lighting.map = lights.defaults;
   g->lighting.rig = lights.rig;
   g->lighting.mapHash = lights.hash;
   if (!strncmp(fileName, "map-source/", 11))
      strcpy(g->lighting.source, path);
   editor_file_close(&file);
   return true;
}

static bool scalar(EditorDocument *doc, EditableMarker *m, const char *key, float old, float value)
{
   if (old == value)
      return true;
   char text[32];
   snprintf(text, sizeof text, "%.9g", value);
   return editor_marker_property(doc, m, key, text);
}

static bool color(EditorDocument *doc, EditableMarker *m, const char *key, V old, V value)
{
   if (old.x == value.x && old.y == value.y && old.z == value.z)
      return true;
   char text[96];
   snprintf(text, sizeof text, "%.9g %.9g %.9g", value.x, value.y, value.z);
   return editor_marker_property(doc, m, key, text);
}

static bool apply_lighting(EditorDocument *doc, const MapLighting *lights, const LightSettings *s)
{
   // Preserve unedited properties, including fields beyond the inspector's editable limit.
   const LightSettings *old = &lights->defaults;
   for (int i = 0; i < LAMP_COUNT; i++)
   {
      EditableMarker *m = lights->lamps[i];
      const Lamp *a = &old->lamps[i], *p = &s->lamps[i];
      if (!scalar(doc, m, "intensity", a->intensity, p->intensity) ||
          !scalar(doc, m, "radius", a->radius, p->radius) ||
          !color(doc, m, "light_color", a->color, p->color) ||
          (a->grid != p->grid && !editor_marker_property(doc, m, "circuit", p->grid ? "grid" : "always")) ||
          !scalar(doc, m, "shadows", a->shadows, p->shadows) || !scalar(doc, m, "flicker", a->flicker, p->flicker) ||
          !scalar(doc, m, "pulse", a->pulse, p->pulse) || !scalar(doc, m, "frequency", a->frequency, p->frequency) ||
          !scalar(doc, m, "phase", a->phase, p->phase) || !scalar(doc, m, "sway", a->sway, p->sway) ||
          !scalar(doc, m, "sway_frequency", a->swayFrequency, p->swayFrequency))
         return false;
      if (memcmp(&p->position, &a->position, sizeof p->position))
      {
         m->local[12] = p->position.x;
         m->local[13] = p->position.y;
         m->local[14] = p->position.z;
         m->transformed = true;
      }
   }
   for (int i = 0; i < 2; i++)
      if (!scalar(doc, lights->environment[i], "ambient", old->ambient[i], s->ambient[i]) ||
          !color(doc, lights->environment[i], "fog_color", old->fog[i], s->fog[i]))
         return false;
   return scalar(doc, lights->environment[MOON], "intensity", old->moon, s->moon) &&
          scalar(doc, lights->environment[FOG], "density", old->density, s->density);
}

bool lighting_save_map(Lighting *l)
{
   EditorFile original, candidate;
   MapLighting before = {0}, after = {0};
   char error[256];
   l->status = "Cannot save map defaults.";
   uint64_t hash = lighting_hash(&l->draft, &l->rig);
   if (!l->source[0] || !hash || !stage(&original, l->source, NULL, NULL, &before))
      return false;
   bool saved = false;
   if (before.hash != l->mapHash)
      l->status = "Map lighting changed. Restart first.";
   else if (apply_lighting(original.document, &before, &l->draft) &&
            stage(&candidate, l->source, original.document, NULL, &after))
   {
      saved = after.hash == hash && editor_file_commit(&candidate, error, sizeof error);
      editor_file_close(&candidate);
   }
   editor_file_close(&original);
   if (saved)
   {
      l->mapHash = hash;
      l->map = l->saved = l->draft;
      l->status = "Map saved. Run zig build package to ship.";
   }
   return saved;
}

void build_lodge(App *g, int count)
{
   Lodge *l = &g->sim->lodge;
   *l = g->map->layouts[count <= 3 ? 0 : count <= 6 ? 1 : 2];
   memcpy(g->sim->furn, g->map->props, sizeof g->sim->furn);
   for (int i = 0; i < PROPS; ++i)
   {
      const Furniture *f = &g->sim->furn[i];
      g->sim->m.prop[i] = (Pose){f->pos, {0, sinf(f->yaw / 2), 0, cosf(f->yaw / 2)}};
   }
   // Test racks appear only in the debug equipment room.
   if (g->sim->m.debug)
      for (int j = 0; j < 3; j++)
         for (int piece = 0; piece < 3; piece++)
         {
            int k = (int[]){0, -1, 1}[piece];
            V p = v(-.86 + k * 3, k ? .41 : .89, -4 - j * 1.45);
            V size = k ? v(.24, .82, .8) : v(7.82, .18, 1.02);
            V tint = k ? v(.13, .17, .2) : mul(v(.56, .269, .116), .74);
            l->solid[l->ns++] = (Wall){p, size, 0};
            l->art[l->n++] = (fw_instance_t){.center = p, .size = size, .tint = tint, .tile = FW_CONCRETE};
         }
}
