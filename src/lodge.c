#include "grenville.h"
#include <fieldwork/map_file.h>
#include <sys/stat.h>

// Authored values only. Keep static batches out of the match registry.
enum { GEOMETRY, COLLIDERS, PROPS_GROUP, SPAWNS, LIGHTING, ENVIRONMENT, CONTROLS, GROUPS };
enum { BLACKOUT, POWERED, MOON, FOG, ENV_COUNT };
enum { GRID_CIRCUIT, ALWAYS_ON };
typedef struct { uint32_t role; } Role;
typedef struct { uint32_t layouts, control; } Collider;
typedef struct
{
   uint32_t layouts, tile;
   V tint;
   fw_authored_id_t lamp;
   bool breaker;
} Surface;
typedef struct { uint32_t part; } Scenery;
typedef struct { uint32_t slot; } Spawn;
typedef struct
{
   uint32_t slot, circuit;
   bool flicker;
   float pulse, frequency, phase, sway, sway_frequency;
} Drive;
typedef struct { uint32_t mode; float ambient; } Sky;
typedef struct { V color, direction; float intensity; } Moon;
typedef struct { float density; } Fog;

static const char *const groups[] = {"Geometry", "Colliders", "Props", "SpawnPoints", "Lighting", "Environment", "Controls"};
static const char *const controls[] = {"button", "store", "breaker", "generator"};
static const char *const tiles[] = {"concrete", "panel", "hazard", "signal"};
static const char *const kinds[] = {"chair", "table", "barrel", "crate", "shelf", "couch", "canoe", "woodpile", "log"};
static const char *const circuits[] = {"grid", "always"};
static const char *const modes[] = {"blackout", "powered"};
_Static_assert(COUNT(groups) == GROUPS && COUNT(controls) == CONTROL_COUNT, "Missing lodge role");
_Static_assert(COUNT(tiles) == FW_SIGNAL + 1 && COUNT(kinds) == LOG + 1, "Missing material or prop kind");

#define FIELD(T, member, type, lo, hi) \
   {.name = #member, .kind = FW_FIELD_##type, .offset = offsetof(T, member), .flags = FW_FIELD_AUTHORED, \
    .min = lo, .max = hi}
#define CHOICE(T, member, labels) \
   {.name = #member, .kind = FW_FIELD_ENUM, .offset = offsetof(T, member), .flags = FW_FIELD_AUTHORED, \
    .choices = labels, .choice_count = COUNT(labels)}
static const fw_component_field_t group_fields[] = {CHOICE(Role, role, groups)};
static const fw_component_field_t control_fields[] = {CHOICE(Role, role, controls)};
static const fw_component_field_t surface_fields[] = {
    FIELD(Surface, layouts, UINT, 1, 7), CHOICE(Surface, tile, tiles), FIELD(Surface, tint, COLOR, 0, 16),
    FIELD(Surface, lamp, REFERENCE, 0, 0), FIELD(Surface, breaker, BOOL, 0, 1)};
static const char *const control_links[] = {"none", "button", "store", "breaker", "generator"};
static const fw_component_field_t collider_fields[] = {
    FIELD(Collider, layouts, UINT, 1, 7), CHOICE(Collider, control, control_links)};
static const fw_component_field_t scenery_fields[] = {FIELD(Scenery, part, UINT, 14, 31)};
static const fw_component_field_t prop_fields[] = {FIELD(LodgeProp, slot, UINT, 0, PROPS - 1), CHOICE(LodgeProp, kind, kinds)};
static const fw_component_field_t spawn_fields[] = {FIELD(Spawn, slot, UINT, 0, MAXP - 1)};
static const fw_component_field_t drive_fields[] = {
    FIELD(Drive, slot, UINT, 0, LAMP_COUNT - 1), CHOICE(Drive, circuit, circuits), FIELD(Drive, flicker, BOOL, 0, 1),
    FIELD(Drive, pulse, FLOAT, 0, 1), FIELD(Drive, frequency, FLOAT, 0, 20), FIELD(Drive, phase, FLOAT, -12, 12),
    FIELD(Drive, sway, FLOAT, 0, 2), FIELD(Drive, sway_frequency, FLOAT, 0, 20)};
static const fw_component_field_t sky_fields[] = {CHOICE(Sky, mode, modes), FIELD(Sky, ambient, FLOAT, 0, 4)};
static const fw_component_field_t moon_fields[] = {
    FIELD(Moon, color, COLOR, 0, 4), FIELD(Moon, direction, VEC3, -10, 10), FIELD(Moon, intensity, FLOAT, 0, 4)};
static const fw_component_field_t fog_fields[] = {FIELD(Fog, density, FLOAT, 0, 2)};
#undef FIELD
#undef CHOICE

enum { GROUP_DATA, CONTROL_DATA, SURFACE_DATA, COLLIDER_DATA, SCENERY_DATA, FURNITURE_DATA,
       SPAWN_DATA, LAMP_DATA, SKY_DATA, MOON_DATA, FOG_DATA };
#define SCHEMA(key, T, fields, defaults) {"grenville." key, 1, sizeof(T), defaults, fields, COUNT(fields), NULL}
static const Surface surface_default = {.layouts = 7, .tint = {1, 1, 1}};
static const Collider collider_default = {7};
static const Scenery scenery_default = {14};
static const fw_component_schema_t schemas[] = {
    [GROUP_DATA] = SCHEMA("group", Role, group_fields, NULL),
    [CONTROL_DATA] = SCHEMA("control", Role, control_fields, NULL),
    [SURFACE_DATA] = SCHEMA("surface", Surface, surface_fields, &surface_default),
    [COLLIDER_DATA] = SCHEMA("collider", Collider, collider_fields, &collider_default),
    [SCENERY_DATA] = SCHEMA("scenery", Scenery, scenery_fields, &scenery_default),
    [FURNITURE_DATA] = SCHEMA("furniture", LodgeProp, prop_fields, NULL),
    [SPAWN_DATA] = SCHEMA("spawn", Spawn, spawn_fields, NULL),
    [LAMP_DATA] = SCHEMA("lamp", Drive, drive_fields, NULL),
    [SKY_DATA] = SCHEMA("sky", Sky, sky_fields, NULL),
    [MOON_DATA] = SCHEMA("moon", Moon, moon_fields, NULL),
    [FOG_DATA] = SCHEMA("fog", Fog, fog_fields, NULL)};
#undef SCHEMA

fw_component_catalog_t lodge_catalog(void)
{
   return (fw_component_catalog_t){schemas, COUNT(schemas)};
}

bool lodge_bind_prop(App *g, int slot, Id id)
{
   LodgeProp data = {.slot = slot, .kind = g->map->props[slot].kind};
   return fw_entity_bind_authored(g->reg, id, (fw_placement_id_t){1}, g->map->propIds[slot]) &&
          fw_component_attach(g->reg, id, &schemas[FURNITURE_DATA], &data) == FW_COMPONENT_OK &&
          fw_entity_add_tag(g->reg, id, fw_tag_intern(g->reg, "grenville.furniture"));
}

typedef struct
{
   LightSettings defaults;
   LightRig rig;
   int lamps[LAMP_COUNT], environment[ENV_COUNT];
   uint64_t hash;
} MapLighting;

#define READ(file, node, type, out) \
   fw_map_file_read(file, (node)->index, NULL, &schemas[type], &(out), sizeof(out))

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

static bool geometry(const fw_map_file_t *file, LodgeMap *map, const MapLighting *lights,
                     const fw_map_node_t *node, bool collider)
{
   fw_instance_t b = {0};
   unsigned layouts, control = 0;
   int fixture = -2;
   if (!node->mesh || !box_transform(node, &b))
      return false;
   if (collider)
   {
      // Keep Fieldwork's native collision role in sync with the game batch.
      fw_map_marker_t marker = {.extras_json = node->extras_json};
      char type[8];
      Collider wall;
      if (b.yaw != 0 || !READ(file, node, COLLIDER_DATA, wall) ||
          fw_map_marker_string(&marker, "collision", type, sizeof type) != FW_MAP_STRING || strcmp(type, "box"))
         return false;
      layouts = wall.layouts;
      control = wall.control;
   }
   else
   {
      Surface art;
      if (!READ(file, node, SURFACE_DATA, art))
         return false;
      layouts = art.layouts;
      b.tint = art.tint;
      b.tile = art.tile;
      if (art.breaker)
         fixture = -1;
      if (art.lamp.high || art.lamp.low)
      {
         int i = 0;
         while (i < LAMP_COUNT &&
                (lights->rig.lampIds[i].high != art.lamp.high || lights->rig.lampIds[i].low != art.lamp.low))
            ++i;
         if (art.breaker || i == LAMP_COUNT)
            return false;
         fixture = i;
      }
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
         l->solid[l->ns++] = (Wall){b.center, b.size, b.tilt, control};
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
   LodgeProp body;
   Scenery model;
   bool fixed = READ(file, node, SCENERY_DATA, model);
   bool movable = READ(file, node, FURNITURE_DATA, body);
   if (fixed == movable || !box_transform(node, &b) || b.tilt != 0)
      return false;
   if (fixed)
   {
      if (b.size.x != b.size.y || b.size.x != b.size.z)
         return false;
      for (int i = 0; i < COUNT(map->layouts); i++)
      {
         Lodge *l = &map->layouts[i];
         if (l->nm == COUNT(l->mesh))
            return false;
         int k = l->nm++;
         l->mesh[k] = model.part;
         l->xyz[k] = b.center;
         l->scale[k] = b.size.x;
         l->angle[k] = -b.yaw;
      }
      return true;
   }
   unsigned slot = body.slot;
   if (!fw_map_file_has_tag(file, node->index, "grenville.furniture") || map->props[slot].size.x ||
       !playable(b.center) || b.size.x < .05f || b.size.y < .05f || b.size.z < .05f ||
       b.size.x > 10 || b.size.y > 10 || b.size.z > 10)
      return false;
   map->props[slot] = (Furniture){.pos = b.center, .size = b.size, .kind = body.kind, .yaw = b.yaw};
   map->propIds[slot] = node->uid;
   return true;
}

static bool read_lamp(const fw_map_file_t *file, const fw_map_node_t *node, MapLighting *lights)
{
   Drive drive;
   fw_light_settings_t native;
   if (!READ(file, node, LAMP_DATA, drive) || lights->lamps[drive.slot] >= 0 ||
       !fw_map_file_read(file, node->index, NULL, fw_light_schema(), &native, sizeof native) ||
       native.light.type != FW_LIGHT_POINT || !native.enabled || native.gain != 1 || native.flicker || native.light.volumetric)
      return false;
   unsigned i = drive.slot;
   lights->lamps[i] = node->index;
   lights->rig.lampIds[i] = node->uid;
   lights->defaults.lamps[i] = (Lamp){
       .position = native.light.position, .color = native.light.color,
       .intensity = native.light.intensity, .radius = native.light.radius, .shadows = native.light.cast_shadows,
       .grid = drive.circuit == GRID_CIRCUIT, .flicker = drive.flicker, .pulse = drive.pulse,
       .frequency = drive.frequency, .phase = drive.phase, .sway = drive.sway, .swayFrequency = drive.sway_frequency};
   LampAxes *r = &lights->rig.lamps[i];
   r->right = unit(column(node->local));
   r->direction = mul(unit(column(node->local + 8)), -1);
   return len(r->right) > .99f && len(r->direction) > .99f && fabsf(dot(r->direction, r->right)) < .0001f;
}

static bool environment(const fw_map_file_t *file, const fw_map_node_t *node, MapLighting *lights)
{
   Moon moon;
   Fog fog;
   Sky sky;
   bool sun = READ(file, node, MOON_DATA, moon);
   bool mist = READ(file, node, FOG_DATA, fog);
   bool room = READ(file, node, SKY_DATA, sky);
   if (sun + mist + room != 1)
      return false;
   unsigned i = sun ? MOON : mist ? FOG : sky.mode;
   if (lights->environment[i] >= 0)
      return false;
   lights->environment[i] = node->index;
   if (i == POWERED)
      lights->rig.skyId = node->uid;
   if (sun)
   {
      lights->defaults.moon = moon.intensity;
      lights->rig.moonColor = moon.color;
      lights->rig.moonDirection = moon.direction;
      return len(moon.direction) > .01f && len(moon.direction) < 10 && len(moon.color) <= 4;
   }
   if (mist)
      lights->defaults.density = fog.density;
   else
   {
      fw_environment_settings_t native;
      if (!fw_map_file_read(file, node->index, NULL, fw_environment_schema(), &native, sizeof native) || !native.enabled)
         return false;
      lights->defaults.ambient[i] = sky.ambient;
      lights->defaults.fog[i] = native.fog_color;
   }
   return true;
}

static bool decode(const fw_map_file_t *file, LodgeMap *map, MapLighting *lights)
{
   fw_map_node_t roots[GROUPS] = {0}, root;
   bool spawn[MAXP] = {0}, control[CONTROL_COUNT] = {0};
   for (int i = 0; i < LAMP_COUNT; ++i)
      lights->lamps[i] = -1;
   for (int i = 0; i < ENV_COUNT; ++i)
      lights->environment[i] = -1;

   // Resolve typed groups first. Labels and file order are for authors.
   for (unsigned n = 0; fw_map_file_child(file, -1, n, &root); ++n)
   {
      Role group;
      if (!READ(file, &root, GROUP_DATA, group))
         continue;
      fw_instance_t origin = {0};
      if (!root.children || root.mesh || roots[group.role].children || !box_transform(&root, &origin) ||
          len(origin.center) || origin.yaw || origin.tilt || len(sub(origin.size, v(1, 1, 1))) > .0001f)
         return false;
      roots[group.role] = root;
   }
   // Resolve lamps before following authored references from glass surfaces.
   static const int order[] = {LIGHTING, ENVIRONMENT, GEOMETRY, COLLIDERS, PROPS_GROUP, SPAWNS, CONTROLS};
   for (int n = 0; n < COUNT(order); ++n)
   {
      int group = order[n];
      root = roots[group];
      if (!root.children)
         return false;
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
               if (!geometry(file, map, lights, &node, group == COLLIDERS))
                  return false;
               break;
            case PROPS_GROUP:
               if (!prop(file, map, &node))
                  return false;
               break;
            case SPAWNS:
            {
               Spawn start;
               if (!READ(file, &node, SPAWN_DATA, start) || spawn[start.slot])
                  return false;
               spawn[start.slot] = true;
               map->spawn[start.slot] = column(node.local + 12);
               break;
            }
            case LIGHTING:
               if (!read_lamp(file, &node, lights))
                  return false;
               break;
            case ENVIRONMENT:
               if (!environment(file, &node, lights))
                  return false;
               break;
            case CONTROLS:
            {
               Role key;
               V p = column(node.local + 12);
               if (!READ(file, &node, CONTROL_DATA, key) || control[key.role] || !playable(p))
                  return false;
               control[key.role] = true;
               map->controls[key.role] = p;
               map->controlIds[key.role] = node.uid;
               for (unsigned slot = 0; slot < FW_INTERACTION_SLOTS; ++slot)
               {
                  fw_interaction_t *r = &map->actions[key.role][slot];
                  if (!fw_map_file_read(file, node.index, NULL, fw_interaction_schema_at(slot), r, sizeof *r))
                     continue;
                  // Only Use is carried as an interaction button on the ordered command stream.
                  if (r->action > ACT_SHOP || (!r->no_input && (r->binding != INTERACT || !r->range)) ||
                      (r->action == ACT_SHOP && (r->hit || r->proximity || r->collision || r->timer)))
                     return false;
                  map->proximity |= r->proximity;
                  map->timers |= r->timer;
                  map->contacts[key.role] |= r->collision;
               }
               break;
            }
         }
      }
   }
   for (int i = 0; i < CONTROL_COUNT; ++i)
      if (!control[i])
         return false;
   for (int i = 0; i < COUNT(map->layouts); ++i)
   {
      Lodge *l = &map->layouts[i];
      if (!l->n || !l->ns || !l->nm)
         return false;
      unsigned links = 0;
      for (int j = 0; j < l->ns; ++j)
         if (l->solid[j].control)
         {
            unsigned bit = 1u << (l->solid[j].control - 1);
            if (links & bit)
               return false;
            links |= bit;
         }
      if (links != (1u << CONTROL_COUNT) - 1)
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
      if (lights->lamps[i] < 0)
         return false;
   for (int i = 0; i < ENV_COUNT; ++i)
      if (lights->environment[i] < 0)
         return false;
   lights->hash = lighting_hash(&lights->defaults, &lights->rig);
   return lights->hash != 0;
}

static fw_map_file_t *open_lodge(const char *path, LodgeMap *map, MapLighting *lights)
{
   fw_map_file_t *file = fw_map_file_open(path, lodge_catalog());
   if (file && decode(file, map ? map : fw_alloc_push_struct(fw_map_file_arena(file), LodgeMap), lights))
      return file;
   fprintf(stderr, "%s: invalid lodge layout or lighting\n", path);
   fw_map_file_close(file);
   return NULL;
}

bool lighting_check_map(const char *path)
{
   MapLighting lights = {0};
   fw_map_file_t *file = open_lodge(path, NULL, &lights);
   if (!file)
      return false;
   fw_map_file_close(file);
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

static void bind_lodge(App *g, LodgeMap *map, const MapLighting *lights)
{
   g->map = map;
   g->lighting.map = lights->defaults;
   g->lighting.rig = lights->rig;
   g->lighting.mapHash = lights->hash;
}

bool lodge_decode(App *g, LodgeMap *map, const void *bytes, size_t size)
{
   fw_map_file_t *file = fw_map_file_decode(bytes, size, lodge_catalog());
   MapLighting lights = {0};
   bool ok = file && decode(file, map, &lights);
   fw_map_file_close(file);
   if (ok)
      bind_lodge(g, map, &lights);
   return ok;
}

bool lodge_load(App *g, const void *bytes, size_t length)
{
   const char *fileName = lodge_file();
   char path[4096];
   if (!fw_game_asset_path(fileName, path, sizeof path))
      return false;
   LodgeMap *map = fw_alloc_push_struct(g->game->engine, LodgeMap);
   MapLighting lights = {0};
   fw_map_file_t *file = open_lodge(path, map, &lights);
   if (!file)
      return false;
   bool matches = !bytes || fw_map_file_matches(file, bytes, length);
   fw_map_file_close(file);
   if (!matches)
      return false;
   bind_lodge(g, map, &lights);
   if (!strncmp(fileName, "map-source/", 11))
      strcpy(g->lighting.source, path);
   return true;
}

static bool scalar(fw_map_file_t *file, int node, const fw_component_schema_t *schema,
                   const char *key, float old, float value)
{
   if (old == value)
      return true;
   char text[32];
   snprintf(text, sizeof text, "%.9g", value);
   return fw_map_file_field(file, node, NULL, schema, key, text);
}

static bool toggle(fw_map_file_t *file, int node, const fw_component_schema_t *schema,
                   const char *key, bool old, bool value)
{
   return old == value || fw_map_file_field(file, node, NULL, schema, key, value ? "true" : "false");
}

static bool color(fw_map_file_t *file, int node, const fw_component_schema_t *schema,
                  const char *key, V old, V value)
{
   if (old.x == value.x && old.y == value.y && old.z == value.z)
      return true;
   char text[96];
   snprintf(text, sizeof text, "%.9g %.9g %.9g", value.x, value.y, value.z);
   return fw_map_file_field(file, node, NULL, schema, key, text);
}

static bool apply_lighting(fw_map_file_t *file, const MapLighting *lights, const LightSettings *s)
{
   const LightSettings *old = &lights->defaults;
   const fw_component_schema_t *light = fw_light_schema(), *drive = &schemas[LAMP_DATA];
   for (int i = 0; i < LAMP_COUNT; i++)
   {
      int n = lights->lamps[i];
      const Lamp *a = &old->lamps[i], *p = &s->lamps[i];
      if (!scalar(file, n, light, "intensity", a->intensity, p->intensity) ||
          !scalar(file, n, light, "radius", a->radius, p->radius) ||
          !color(file, n, light, "color", a->color, p->color) ||
          !toggle(file, n, light, "cast_shadows", a->shadows, p->shadows) ||
          (a->grid != p->grid && !fw_map_file_field(file, n, NULL, drive, "circuit",
                                                      circuits[p->grid ? GRID_CIRCUIT : ALWAYS_ON])) ||
          !toggle(file, n, drive, "flicker", a->flicker, p->flicker) ||
          !scalar(file, n, drive, "pulse", a->pulse, p->pulse) ||
          !scalar(file, n, drive, "frequency", a->frequency, p->frequency) ||
          !scalar(file, n, drive, "phase", a->phase, p->phase) ||
          !scalar(file, n, drive, "sway", a->sway, p->sway) ||
          !scalar(file, n, drive, "sway_frequency", a->swayFrequency, p->swayFrequency) ||
          (memcmp(&p->position, &a->position, sizeof p->position) && !fw_map_file_translate(file, n, p->position)))
         return false;
   }
   for (int i = BLACKOUT; i <= POWERED; i++)
   {
      int n = lights->environment[i];
      if (!scalar(file, n, &schemas[SKY_DATA], "ambient", old->ambient[i], s->ambient[i]) ||
          !color(file, n, fw_environment_schema(), "fog_color", old->fog[i], s->fog[i]))
         return false;
   }
   return scalar(file, lights->environment[MOON], &schemas[MOON_DATA], "intensity", old->moon, s->moon) &&
          scalar(file, lights->environment[FOG], &schemas[FOG_DATA], "density", old->density, s->density);
}

// Review the exact staged bytes before Fieldwork's conflict check and atomic replacement.
static bool review_lodge(const fw_map_file_t *candidate, void *context)
{
   MapLighting after = {0};
   LodgeMap *map = fw_alloc_push_struct(fw_map_file_arena(candidate), LodgeMap);
   return decode(candidate, map, &after) && after.hash == *(const uint64_t *)context;
}

bool lighting_save_map(Lighting *l)
{
   MapLighting before = {0};
   l->status = "Cannot save map defaults.";
   uint64_t hash = lighting_hash(&l->draft, &l->rig);
   if (!l->source[0] || !hash)
      return false;
   fw_map_file_t *file = open_lodge(l->source, NULL, &before);
   if (!file)
      return false;
   bool saved = false;
   if (before.hash != l->mapHash)
      l->status = "Map lighting changed. Restart first.";
   else if (apply_lighting(file, &before, &l->draft))
      saved = fw_map_file_save(file, review_lodge, &hash);
   fw_map_file_close(file);
   if (saved)
   {
      l->mapHash = hash;
      l->map = l->saved = l->draft;
      // The live level keeps its original gameplay data until restart.
      l->overrideActive = true;
      l->status = "Map saved. Run zig build package to ship.";
   }
   return saved;
}

void build_lodge(App *g, int count)
{
   Lodge *l = &g->level->lodge;
   *l = g->map->layouts[count <= 3 ? 0 : count <= 6 ? 1 : 2];
   memcpy(g->level->furn, g->map->props, sizeof g->level->furn);
   for (int i = 0; i < PROPS; ++i)
   {
      const Furniture *f = &g->level->furn[i];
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
