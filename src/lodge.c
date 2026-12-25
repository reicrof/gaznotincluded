#include "grenville.h"
#include <fieldwork/map_file.h>
#include <sys/stat.h>

// One authored scene. The game submits instances and live lights itself,
// never a second copy of the imported map's draw list.
enum { GEOMETRY, COLLIDERS, PROPS_GROUP, SPAWNS, LIGHTING, ENVIRONMENT, CONTROLS, GROUPS };
static const char *const groups[] = {
   "Geometry", "Colliders", "Props", "SpawnPoints", "Lighting", "Environment", "Controls"};

typedef struct
{
   LightSettings defaults;
   LightRig rig;
   int lamps[LAMP_COUNT], sky; // Authoring indices only. Never retained by the game.
   uint64_t hash;
} MapLighting;

static bool property(const fw_map_node_t *node, const char *key, char text[128])
{
   fw_map_marker_t marker = {.extras_json = node->extras_json};
   return fw_map_marker_string(&marker, key, text, 128) == FW_MAP_STRING;
}

static bool number(const fw_map_node_t *node, const char *key, float *out)
{
   char text[128], *end;
   if (!property(node, key, text))
      return false;
   *out = strtof(text, &end);
   return end != text && !*end && isfinite(*out);
}

static bool integer(const fw_map_node_t *node, const char *key, int min, int max, int *out)
{
   float n;
   if (!number(node, key, &n) || n < min || n > max || n != floorf(n))
      return false;
   *out = (int)n;
   return true;
}

static bool triple(const fw_map_node_t *node, const char *key, V *out)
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
static bool box_transform(const fw_map_node_t *node, fw_instance_t *box)
{
   const float *m = node->local;
   V x = column(m), y = column(m + 4), z = column(m + 8);
   box->center = column(m + 12);
   box->size = node->matrix ? v(len(x), len(y), len(z)) : node->scale;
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

static bool geometry(LodgeMap *map, const fw_map_node_t *node, bool collider)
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

static bool prop(const fw_map_file_t *file, LodgeMap *map, const fw_map_node_t *node)
{
   fw_instance_t b = {0};
   int part;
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
   Furnishing def;
   if (!fw_map_file_read(file, node->index, NULL, lodge_schemas + FURNISHING, &def, sizeof def) ||
       !fw_map_file_has_tag(file, node->index, "lodge.furniture.starts") ||
       map->props[def.slot].size.x || !playable(b.center) ||
       b.size.x < .05f || b.size.y < .05f || b.size.z < .05f ||
       b.size.x > 10 || b.size.y > 10 || b.size.z > 10)
      return false;
   map->furniture[def.slot] = node->uid;
   map->props[def.slot] = (Furniture){.pos = b.center, .size = b.size, .kind = def.kind, .yaw = b.yaw};
   return true;
}

static bool read_lamp(const fw_map_file_t *file, MapLighting *lights, const fw_map_node_t *node)
{
   int n = node->index;
   Fixture drive;
   fw_light_settings_t on, off;
   if (!fw_map_file_has_tag(file, n, "lodge.lamps") || !fw_map_file_has_tag(file, n, "lodge.grid") ||
       !fw_map_file_read(file, n, NULL, lodge_schemas + FIXTURE, &drive, sizeof drive) ||
       !fw_map_file_read(file, n, "powered", fw_light_schema(), &on, sizeof on) ||
       !fw_map_file_read(file, n, "blackout", fw_light_schema(), &off, sizeof off) ||
       !on.enabled || on.light.type != FW_LIGHT_POINT || off.light.type != FW_LIGHT_POINT ||
       lights->lamps[drive.slot] >= 0)
      return false;
   unsigned i = drive.slot;
   lights->lamps[i] = n;
   lights->defaults.lamps[i] = (Lamp){.position = on.light.position, .color = on.light.color,
       .intensity = on.light.intensity, .radius = on.light.radius, .shadows = on.light.cast_shadows,
       .grid = !off.enabled, .pulse = drive.pulse, .frequency = drive.frequency, .phase = drive.phase,
       .sway = drive.sway, .swayFrequency = drive.swayFrequency, .flicker = drive.flicker};
   LampAxes *r = &lights->rig.lamps[i];
   r->right = unit(column(node->local));
   r->direction = mul(unit(column(node->local + 8)), -1);
   return len(r->right) > .99f && len(r->direction) > .99f && fabsf(dot(r->direction, r->right)) < .0001f;
}

static bool environment(const fw_map_file_t *file, MapLighting *lights, const fw_map_node_t *node)
{
   int n = node->index;
   fw_light_settings_t moon;
   if (lights->sky >= 0 || !fw_map_file_has_tag(file, n, "lodge.sky") ||
       !fw_map_file_has_tag(file, n, "lodge.grid") ||
       !fw_map_file_read(file, n, NULL, fw_light_schema(), &moon, sizeof moon) ||
       moon.light.type != FW_LIGHT_SUN || !moon.enabled || len(moon.light.color) > 4 ||
       len(moon.light.direction) <= .01f || len(moon.light.direction) >= 10)
      return false;
   lights->sky = n;
   lights->rig.moonDirection = moon.light.direction;
   lights->rig.moonColor = moon.light.color;
   lights->defaults.moon = moon.light.intensity;
   for (int i = 0; i < 2; ++i)
   {
      const char *profile = i ? "powered" : "blackout";
      fw_environment_settings_t env;
      Weather weather;
      if (!fw_map_file_read(file, n, profile, fw_environment_schema(), &env, sizeof env) || !env.enabled ||
          !fw_map_file_read(file, n, profile, lodge_schemas + WEATHER, &weather, sizeof weather))
         return false;
      if (!fw_map_file_read(file, n, profile, fw_light_schema(), &moon, sizeof moon))
         return false;
      lights->rig.room[i] = env;
      lights->rig.moonGain[i] = moon.gain;
      lights->defaults.ambient[i] = weather.brightness;
      lights->defaults.fog[i] = env.fog_color;
      lights->defaults.density = weather.density;
   }
   return true;
}

static bool decode(const fw_map_file_t *file, LodgeMap *map, MapLighting *lights)
{
   bool seen[GROUPS] = {0}, spawn[MAXP] = {0}, control[CONTROL_COUNT] = {0};
   lights->sky = -1;
   for (int i = 0; i < LAMP_COUNT; ++i)
      lights->lamps[i] = -1;
   fw_map_node_t root;
   for (unsigned n = 0; fw_map_file_child(file, -1, n, &root); ++n)
   {
      int group = 0;
      while (group < GROUPS && (!root.name || strcmp(groups[group], root.name)))
         ++group;
      if (group == GROUPS)
         continue;
      fw_instance_t origin = {0};
      if (seen[group] || !box_transform(&root, &origin) || len(origin.center) || origin.yaw || origin.tilt ||
          len(sub(origin.size, v(1, 1, 1))) > .0001f)
         return false;
      seen[group] = true;
      for (unsigned k = 0; k < root.children; ++k)
      {
         fw_map_node_t node;
         if (!fw_map_file_child(file, root.index, k, &node) || node.children ||
             (group >= PROPS_GROUP && !node.editable))
            return false;
         switch (group)
         {
            case GEOMETRY:
            case COLLIDERS:
               if (!geometry(map, &node, group == COLLIDERS))
                  return false;
               break;
            case PROPS_GROUP:
               if (!prop(file, map, &node))
                  return false;
               break;
            case SPAWNS:
            case CONTROLS:
            {
               LodgePoint p;
               V pos = column(node.local + 12);
               if (!fw_map_file_read(file, node.index, NULL, lodge_schemas + POINT, &p, sizeof p) || !playable(pos))
                  return false;
               if (group == SPAWNS)
               {
                  if (spawn[p.slot] || !fw_map_file_has_tag(file, node.index, "lodge.starts"))
                     return false;
                  spawn[p.slot] = true;
                  map->starts[p.slot] = node.uid;
                  map->spawn[p.slot] = pos;
               }
               else
               {
                  if (p.slot >= CONTROL_COUNT || control[p.slot] || p.radius <= 0 ||
                      !fw_map_file_has_tag(file, node.index, "lodge.controls"))
                     return false;
                  control[p.slot] = true;
                  map->controls[p.slot] = node.uid;
                  map->locations[p.slot] = pos;
               }
               break;
            }
            case LIGHTING:
               if (!read_lamp(file, lights, &node))
                  return false;
               break;
            case ENVIRONMENT:
               if (!environment(file, lights, &node))
                  return false;
               map->sky = node.uid;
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
      if (!spawn[i])
         return false;
   for (int i = 0; i < CONTROL_COUNT; ++i)
      if (!control[i])
         return false;
   for (int i = 0; i < LAMP_COUNT; ++i)
      if (lights->lamps[i] < 0)
         return false;
   lights->hash = lighting_hash(&lights->defaults, &lights->rig);
   return lights->sky >= 0 && lights->hash != 0;
}

// Both the command-line checker and the save review validate the entire lodge.
static bool review(const fw_map_file_t *file, void *expected)
{
   MapLighting lights = {0};
   return decode(file, fw_alloc_push_struct(fw_map_file_arena(file), LodgeMap), &lights) &&
          (!expected || lights.hash == *(const uint64_t *)expected);
}

bool lighting_check_map(const char *path)
{
   fw_map_file_t *file = fw_map_file_open(path, lodge_components());
   bool valid = file && review(file, NULL);
   fw_map_file_close(file);
   return valid;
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
   fw_map_file_t *file = fw_map_file_open(path, lodge_components());
   bool ok = file && fw_map_file_matches(file, bytes, length) && decode(file, map, &lights) &&
             fw_map_bind_entities(g->game->entities, fw_map_file_asset(file), (fw_placement_id_t){0}, NULL);
   fw_map_file_close(file);
   if (!ok)
      return false;
   g->map = map;
   g->lighting.map = lights.defaults;
   g->lighting.rig = lights.rig;
   g->lighting.mapHash = lights.hash;
   if (!strncmp(fileName, "map-source/", 11))
      strcpy(g->lighting.source, path);
   return true;
}

static bool scalar(fw_map_file_t *file, int i, const char *state, const fw_component_schema_t *schema,
                   const char *key, float old, float value)
{
   if (old == value)
      return true;
   char text[32];
   snprintf(text, sizeof text, "%.9g", value);
   return fw_map_file_field(file, i, state, schema, key, text);
}

static bool color(fw_map_file_t *file, int i, const char *state, const fw_component_schema_t *schema,
                  const char *key, V old, V value)
{
   if (old.x == value.x && old.y == value.y && old.z == value.z)
      return true;
   char text[96];
   snprintf(text, sizeof text, "%.9g %.9g %.9g", value.x, value.y, value.z);
   return fw_map_file_field(file, i, state, schema, key, text);
}

static bool flag(fw_map_file_t *file, int i, const char *state, const fw_component_schema_t *schema,
                 const char *key, bool old, bool value)
{
   return old == value || fw_map_file_field(file, i, state, schema, key, value ? "true" : "false");
}

static bool apply_lighting(fw_map_file_t *file, const MapLighting *lights, const LightSettings *s)
{
   const LightSettings *old = &lights->defaults;
   const fw_component_schema_t *light = fw_light_schema(), *drive = lodge_schemas + FIXTURE;
   for (int i = 0; i < LAMP_COUNT; i++)
   {
      int n = lights->lamps[i];
      const Lamp *a = &old->lamps[i], *p = &s->lamps[i];
      if (!scalar(file, n, NULL, light, "intensity", a->intensity, p->intensity) ||
          !scalar(file, n, NULL, light, "radius", a->radius, p->radius) ||
          !color(file, n, NULL, light, "color", a->color, p->color) ||
          !flag(file, n, "blackout", light, "enabled", !a->grid, !p->grid) ||
          !flag(file, n, NULL, light, "cast_shadows", a->shadows, p->shadows) ||
          !flag(file, n, NULL, drive, "flicker", a->flicker, p->flicker) ||
          !scalar(file, n, NULL, drive, "pulse", a->pulse, p->pulse) ||
          !scalar(file, n, NULL, drive, "frequency", a->frequency, p->frequency) ||
          !scalar(file, n, NULL, drive, "phase", a->phase, p->phase) ||
          !scalar(file, n, NULL, drive, "sway", a->sway, p->sway) ||
          !scalar(file, n, NULL, drive, "sway_frequency", a->swayFrequency, p->swayFrequency) ||
          (memcmp(&p->position, &a->position, sizeof p->position) && !fw_map_file_translate(file, n, p->position)))
         return false;
   }
   int sky = lights->sky;
   for (int i = 0; i < 2; i++)
   {
      const char *state = i ? NULL : "blackout";
      if (!scalar(file, sky, state, lodge_schemas + WEATHER, "brightness", old->ambient[i], s->ambient[i]) ||
          !color(file, sky, state, fw_environment_schema(), "fog_color", old->fog[i], s->fog[i]))
         return false;
   }
   return scalar(file, sky, NULL, light, "intensity", old->moon, s->moon) &&
          scalar(file, sky, NULL, lodge_schemas + WEATHER, "density", old->density, s->density);
}

bool lighting_save_map(Lighting *l)
{
   l->status = "Cannot save map defaults.";
   uint64_t hash = lighting_hash(&l->draft, &l->rig);
   if (!l->source[0] || !hash)
      return false;
   fw_map_file_t *file = fw_map_file_open(l->source, lodge_components());
   if (!file)
      return false;
   MapLighting before = {0};
   bool saved = false;
   if (!decode(file, fw_alloc_push_struct(fw_map_file_arena(file), LodgeMap), &before) || before.hash != l->mapHash)
      l->status = "Map lighting changed. Restart first.";
   else if (apply_lighting(file, &before, &l->draft))
      saved = fw_map_file_save(file, review, &hash);
   fw_map_file_close(file);
   if (saved)
   {
      l->mapHash = hash;
      l->map = l->saved = l->draft;
      l->personal = true; // Keep this session's local view until the next map load.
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
