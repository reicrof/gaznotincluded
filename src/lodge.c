#include "grenville.h"
#include <fieldwork/map_file.h>
#include <sys/stat.h>

// The immutable map supplies authoring data. Only the current layout gets live IDs.
enum { GEOMETRY, COLLIDERS, PROPS_GROUP, SPAWNS, LIGHTING, ENVIRONMENT, CONTROLS, GROUPS };
enum { BLACKOUT, POWERED, MOON, FOG, ENV_COUNT };
enum { GRID_CIRCUIT, ALWAYS_ON };
enum { NO_BODY, SENSOR, SOLID };
typedef struct { uint32_t role; } Role;
typedef struct { uint32_t role, model; } Control;
typedef struct { uint32_t layouts, control; } Collider;
typedef struct
{
   uint32_t layouts, tile, body;
   V tint;
   fw_authored_id_t lamp;
   bool breaker;
} Surface;
typedef struct
{
   uint32_t part, body;
   V body_size, body_offset;
} Scenery;
typedef struct { uint32_t slot; } Spawn;
typedef struct { uint32_t role, body; } Fixture;
typedef struct
{
   uint32_t slot, circuit, body;
   bool flicker;
   float pulse, frequency, phase, sway, sway_frequency;
} Drive;
typedef struct { uint32_t mode; float ambient; } Sky;
typedef struct { V color, direction; float intensity; } Moon;
typedef struct { float density; } Fog;

static const char *const groups[] = {"Geometry", "Colliders", "Props", "SpawnPoints", "Lighting", "Environment", "Controls"};
static const char *const controls[] = {"button", "store", "breaker", "generator", "eye"};
static const char *const tiles[] = {"concrete", "panel", "hazard", "signal"};
static const char *const kinds[] = {"chair", "table", "barrel", "crate", "shelf", "couch", "canoe", "woodpile", "log"};
static const char *const circuits[] = {"grid", "always"};
static const char *const modes[] = {"blackout", "powered"};
static const char *const bodies[] = {"none", "sensor", "solid"};
static const char *const fixtures[] = {
    "north_search", "south_search", "hearth", "campfire", "breaker", "generator"};
_Static_assert(COUNT(fixtures) == FIXTURES, "Missing fixture role");
_Static_assert(COUNT(groups) == GROUPS && COUNT(controls) == CONTROL_COUNT, "Missing lodge role");
_Static_assert(COUNT(tiles) == FW_SIGNAL + 1 && COUNT(kinds) == LOG + 1, "Missing material or prop kind");

#define FIELD(T, member, type, lo, hi) \
   {.name = #member, .kind = FW_FIELD_##type, .offset = offsetof(T, member), .flags = FW_FIELD_AUTHORED, \
    .min = lo, .max = hi}
#define CHOICE(T, member, labels) \
   {.name = #member, .kind = FW_FIELD_ENUM, .offset = offsetof(T, member), .flags = FW_FIELD_AUTHORED, \
    .choices = labels, .choice_count = COUNT(labels)}
static const fw_component_field_t group_fields[] = {CHOICE(Role, role, groups)};
static const char *const prizes[] = {"Golden Eye", "Gold Desert Eagle", "M1911", "M4"};
static const int prize_models[] = {0, EAGLE, PISTOL, M4};
static const fw_component_field_t control_fields[] = {CHOICE(Control, role, controls), CHOICE(Control, model, prizes)};
static const fw_component_field_t surface_fields[] = {
    FIELD(Surface, layouts, UINT, 1, 7), CHOICE(Surface, tile, tiles), FIELD(Surface, tint, COLOR, 0, 16),
    FIELD(Surface, lamp, REFERENCE, 0, 0), FIELD(Surface, breaker, BOOL, 0, 1), CHOICE(Surface, body, bodies)};
static const char *const control_links[] = {"none", "button", "store", "breaker", "generator", "eye"};
_Static_assert(COUNT(control_links) == CONTROL_COUNT + 1, "Missing control link");
static const fw_component_field_t collider_fields[] = {
    FIELD(Collider, layouts, UINT, 1, 7), CHOICE(Collider, control, control_links)};
static const fw_component_field_t scenery_fields[] = {
    FIELD(Scenery, part, UINT, 14, 31), CHOICE(Scenery, body, bodies),
    FIELD(Scenery, body_size, VEC3, 0, 100), FIELD(Scenery, body_offset, VEC3, -100, 100)};
static const fw_component_field_t prop_fields[] = {FIELD(LodgeProp, slot, UINT, 0, PROPS - 1), CHOICE(LodgeProp, kind, kinds)};
static const fw_component_field_t spawn_fields[] = {FIELD(Spawn, slot, UINT, 0, MAXP - 1)};
static const fw_component_field_t fixture_fields[] = {CHOICE(Fixture, role, fixtures), CHOICE(Fixture, body, bodies)};
static const fw_component_field_t drive_fields[] = {
    FIELD(Drive, slot, UINT, 0, LAMP_COUNT - 1), CHOICE(Drive, circuit, circuits), FIELD(Drive, flicker, BOOL, 0, 1),
    FIELD(Drive, pulse, FLOAT, 0, 1), FIELD(Drive, frequency, FLOAT, 0, 20), FIELD(Drive, phase, FLOAT, -12, 12),
    FIELD(Drive, sway, FLOAT, 0, 2), FIELD(Drive, sway_frequency, FLOAT, 0, 20), CHOICE(Drive, body, bodies)};
static const fw_component_field_t sky_fields[] = {CHOICE(Sky, mode, modes), FIELD(Sky, ambient, FLOAT, 0, 4)};
static const fw_component_field_t moon_fields[] = {
    FIELD(Moon, color, COLOR, 0, 4), FIELD(Moon, direction, VEC3, -10, 10), FIELD(Moon, intensity, FLOAT, 0, 4)};
static const fw_component_field_t fog_fields[] = {FIELD(Fog, density, FLOAT, 0, 2)};
#define LABEL(name, id) name,
static const char *const rewards[] = {LODGE_REWARDS(LABEL)};
static const char *const sounds[] = {LODGE_CUES(LABEL)};
#undef LABEL
static const fw_component_field_t reward_fields[] = {
    CHOICE(SpawnItem, item, rewards), FIELD(SpawnItem, velocity, VEC3, -20, 20)};
static const fw_component_field_t cue_fields[] = {CHOICE(PlayCue, sound, sounds)};
static const fw_component_field_t award_fields[] = {FIELD(Award, amount, UINT, 1, 100)};
static const Award default_award = {2};
static const SpawnItem default_reward = {.velocity = {0, .65f, 0}};
#undef FIELD
#undef CHOICE

enum { GROUP_DATA, CONTROL_DATA, SURFACE_DATA, COLLIDER_DATA, SCENERY_DATA, FURNITURE_DATA,
       SPAWN_DATA, LAMP_DATA, SKY_DATA, MOON_DATA, FOG_DATA, FIXTURE_DATA };
#define SCHEMA(key, T, fields, defaults) {"grenville." key, 1, sizeof(T), defaults, fields, COUNT(fields), NULL}
static const Surface surface_default = {.layouts = 7, .tint = {1, 1, 1}};
static const Collider collider_default = {7};
static const Scenery scenery_default = {14};
static const fw_component_schema_t schemas[] = {
    [GROUP_DATA] = SCHEMA("group", Role, group_fields, NULL),
    [CONTROL_DATA] = SCHEMA("control", Control, control_fields, NULL),
    [SURFACE_DATA] = SCHEMA("surface", Surface, surface_fields, &surface_default),
    [COLLIDER_DATA] = SCHEMA("collider", Collider, collider_fields, &collider_default),
    [SCENERY_DATA] = SCHEMA("scenery", Scenery, scenery_fields, &scenery_default),
    [FURNITURE_DATA] = SCHEMA("furniture", LodgeProp, prop_fields, NULL),
    [SPAWN_DATA] = SCHEMA("spawn", Spawn, spawn_fields, NULL),
    [LAMP_DATA] = SCHEMA("lamp", Drive, drive_fields, NULL),
    [SKY_DATA] = SCHEMA("sky", Sky, sky_fields, NULL),
    [MOON_DATA] = SCHEMA("moon", Moon, moon_fields, NULL),
    [FOG_DATA] = SCHEMA("fog", Fog, fog_fields, NULL),
    [FIXTURE_DATA] = SCHEMA("fixture", Fixture, fixture_fields, NULL),
    SCHEMA("reward", SpawnItem, reward_fields, &default_reward),
    SCHEMA("cue", PlayCue, cue_fields, NULL),
    SCHEMA("award", Award, award_fields, &default_award)};
#undef SCHEMA

fw_component_catalog_t lodge_catalog(void)
{
   return (fw_component_catalog_t){schemas, COUNT(schemas), &lodge_flow};
}

bool lodge_bind_prop(App *g, int slot, Id id)
{
   LodgeProp data = {.slot = slot, .kind = g->map->props[slot].kind};
   return fw_entity_bind_authored(g->reg, id, (fw_placement_id_t){1}, g->map->propIds[slot]) &&
          fw_entity_set_name(g->reg, id, g->map->propNames[slot]) &&
          fw_component_attach(g->reg, id, &schemas[FURNITURE_DATA], &data) == FW_COMPONENT_OK &&
          fw_entity_add_tag(g->reg, id, fw_tag_intern(g->reg, "Furniture")) &&
          fw_entity_add_tag(g->reg, id, fw_tag_intern(g->reg, kinds[data.kind])) &&
          fw_entity_add_tag(g->reg, id, fw_tag_intern(g->reg, "grenville.furniture"));
}

typedef struct LodgeNode
{
   fw_authored_id_t uid;
   char name[128];
   unsigned schema, layouts, body;
   fw_box_t box;
   fw_instance_t shape;
   union
   {
      Surface surface;
      Scenery scenery;
      Collider collider;
      Drive drive;
      Fixture fixture;
   } data;
} LodgeNode;

static bool tag(App *g, Id id, const char *name)
{
   return fw_entity_add_tag(g->reg, id, fw_tag_intern(g->reg, name));
}

static bool attach_node(App *g, Id id, const LodgeNode *o)
{
   const fw_component_schema_t *schema = schemas + o->schema;
   return fw_entity_set_name(g->reg, id, o->name) && tag(g, id, schema->key) &&
          fw_component_attach(g->reg, id, schema, &o->data) == FW_COMPONENT_OK &&
          fw_component_attach(g->reg, id, fw_box_schema(), &o->box) == FW_COMPONENT_OK;
}

bool lodge_bind_lights(App *g)
{
   PowerGrid *grid = &g->sim->grid;
   for (unsigned i = 1; i <= g->map->count; ++i)
   {
      const LodgeNode *o = g->map->nodes + i;
      Id id;
      if (o->schema == LAMP_DATA)
         id = grid->lamps[o->data.drive.slot];
      else if (o->schema == FIXTURE_DATA)
      {
         unsigned role = o->data.fixture.role;
         Id *slot = &g->level->fixtures[role];
         id = *slot = fw_entity_create(g->reg, (fw_entity_desc_t){
             .object = slot, .kind = ENTITY_GRID, .local_only = true});
         if (!id.value || !fw_entity_bind_authored(g->reg, id, (fw_placement_id_t){1}, o->uid) ||
             fw_light_attach(g->reg, id, g->map->fixtures[role]) != FW_COMPONENT_OK)
            return false;
      }
      else
         continue;
      if (!attach_node(g, id, o) || !tag(g, id, "Light"))
         return false;
   }
   return true;
}

static bool attach_body(App *g, Id id, const LodgeNode *o)
{
   fw_instance_t box = o->shape;
   fw_physics_collider_t collider = {
       .center = box.center, .dimensions = box.size, .tilt = box.tilt, .trigger = o->body == SENSOR};
   fw_shape_t shape = {.size = box.size};
   fw_rigid_t rigid = {.shapes = &shape, .count = 1};
   if (box.yaw)
   {
      box.size = v(1, 1, 1);
      fw_part_pose_t pose = fw_box_pose(box);
      shape.axes[0] = pose.x;
      shape.axes[1] = pose.y;
      shape.axes[2] = pose.z;
      collider.tilt = 0;
      collider.rigid = &rigid;
   }
   return fw_entity_attach_collider(g->reg, id, g->level->world, collider) != NULL;
}

// Match records and IDs live in the simulation. The map and its strings
// remain outside checkpoints. Guests bind the same objects without physics.
bool lodge_bind_static(App *g)
{
   Simulation *s = g->sim;
   if (g->level->lodge.doors < 2 || g->level->lodge.doors > 4)
      return false;
   unsigned layout = 1u << (g->level->lodge.doors - 2);
   for (unsigned i = 1; i <= g->map->count; ++i)
   {
      const LodgeNode *o = g->map->nodes + i;
      if (!(o->layouts & layout))
         continue;
      Id id;
      if (o->schema == LAMP_DATA)
         id = s->grid.lamps[o->data.drive.slot];
      else if (o->schema == FIXTURE_DATA)
         id = g->level->fixtures[o->data.fixture.role];
      else
      {
         if (o->schema == COLLIDER_DATA && o->data.collider.control)
            continue; // The control itself owns this solid and its interaction slots.
         int kind = o->schema == SCENERY_DATA ? ENTITY_SCENERY :
                    o->schema == SURFACE_DATA ? ENTITY_SURFACE : ENTITY_COLLIDER;
         id = fw_entity_create(g->reg, (fw_entity_desc_t){
             .object = &g->level->fixed[i], .group = s->group, .kind = kind, .local_only = true});
         if (!id.value || !fw_entity_bind_authored(g->reg, id, (fw_placement_id_t){1}, o->uid) ||
             !attach_node(g, id, o))
            return false;
         if (kind == ENTITY_SCENERY)
         {
            unsigned part = o->data.scenery.part;
            const char *category = part <= 16 ? "Tree" : part == 28 ? "Bush" : part == 31 ? "Lighting" :
                                   part == 21 ? "Crate" : part == 17 ? "Rock" : "Kitchen";
            if (!tag(g, id, category) || !tag(g, id, "Scenery"))
               return false;
         }
      }
      g->level->fixed[i] = id;
      if (g->level->world && o->body && !attach_body(g, id, o))
         return false;
   }
   return true;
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

// Fieldwork stores half-extents in local units. The query, visible box and
// default collider all use the edited transform, including matrix saves.
static LodgeNode *read_box(const fw_map_file_t *file, LodgeMap *map, const fw_map_node_t *node,
                           unsigned schema, fw_instance_t *b)
{
   if (!node->editable || map->count >= LODGE_NODES || !box_transform(node, b))
      return NULL;
   LodgeNode *o = &map->nodes[++map->count];
   if (!fw_map_file_read(file, node->index, NULL, fw_box_schema(), &o->box, sizeof o->box))
      return NULL;
   V h = o->box.half_extents;
   o->box.center = b->center;
   for (int i = 0; i < 3; ++i)
      o->box.axes[i] = unit(column(node->local + 4 * i));
   o->box.half_extents = v(h.x * b->size.x, h.y * b->size.y, h.z * b->size.z);
   b->size = mul(o->box.half_extents, 2);
   if (len(b->size) > 500 || fminf(b->size.x, fminf(b->size.y, b->size.z)) < .001f)
      return NULL;
   o->uid = node->uid;
   strcpy(o->name, node->name);
   o->schema = schema;
   o->layouts = 7;
   o->shape = *b;
   return o;
}

// The route grid and guest prediction use X-tilted walls. Enclose yawed
// solids conservatively there, while physics keeps the exact oriented box.
static bool add_solid(Lodge *l, const LodgeNode *o, unsigned control)
{
   if (o->body != SOLID)
      return true;
   if (l->ns >= COUNT(l->solid) - DEBUG_BOXES)
      return false;
   fw_instance_t b = o->shape;
   if (b.yaw)
   {
      fw_part_pose_t p = fw_box_pose(b);
      b.size = v(fabsf(p.x.x) + fabsf(p.y.x) + fabsf(p.z.x),
                 fabsf(p.x.y) + fabsf(p.y.y) + fabsf(p.z.y),
                 fabsf(p.x.z) + fabsf(p.y.z) + fabsf(p.z.z));
      b.tilt = 0;
   }
   l->solid[l->ns++] = (Wall){b.center, b.size, b.tilt, control, true};
   return true;
}

static bool geometry(const fw_map_file_t *file, LodgeMap *map, const MapLighting *lights,
                     const fw_map_node_t *node, bool collider)
{
   fw_instance_t b = {0};
   unsigned control = 0;
   int fixture = -2;
   LodgeNode *o = read_box(file, map, node, collider ? COLLIDER_DATA : SURFACE_DATA, &b);
   if (!o)
      return false;
   if (collider)
   {
      Collider wall;
      if (!READ(file, node, COLLIDER_DATA, wall) || (wall.control && b.yaw))
         return false;
      o->data.collider = wall;
      o->layouts = wall.layouts;
      o->body = SOLID;
      control = wall.control;
   }
   else
   {
      Surface art;
      if (!READ(file, node, SURFACE_DATA, art))
         return false;
      o->data.surface = art;
      o->layouts = art.layouts;
      o->body = art.body;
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
      if (!(o->layouts & (1 << i)))
         continue;
      Lodge *l = &map->layouts[i];
      if (!control)
         ++l->fixedCount;
      if (!add_solid(l, o, control))
         return false;
      if (!collider)
      {
         l->artNode[l->n] = map->count;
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
   if (fixed == movable)
      return false;
   if (fixed)
   {
      LodgeNode *o = read_box(file, map, node, SCENERY_DATA, &b);
      if (!o || b.tilt)
         return false;
      o->data.scenery = model;
      o->body = model.body;
      // Trunks and appliances use a narrower collision proxy in metres.
      V size = model.body_size;
      if (len(size))
      {
         if (fminf(size.x, fminf(size.y, size.z)) < .001f)
            return false;
         o->shape.size = size;
         if (model.part <= 16)
            o->shape.yaw = 0; // Original axis-aligned trunks.
      }
      o->shape.center = add(b.center, model.body_offset);
      for (int i = 0; i < COUNT(map->layouts); i++)
      {
         Lodge *l = &map->layouts[i];
         if (l->nm == COUNT(l->mesh) || !add_solid(l, o, 0))
            return false;
         int k = l->nm++;
         ++l->fixedCount;
         l->meshNode[k] = map->count;
         l->mesh[k] = model.part;
         l->xyz[k] = b.center;
         l->scale[k] = b.size;
         l->angle[k] = -b.yaw;
      }
      return true;
   }
   if (!box_transform(node, &b) || b.tilt)
      return false;
   unsigned slot = body.slot;
   if (!fw_map_file_has_tag(file, node->index, "grenville.furniture") || map->props[slot].size.x ||
       !playable(b.center) || b.size.x < .05f || b.size.y < .05f || b.size.z < .05f ||
       b.size.x > 10 || b.size.y > 10 || b.size.z > 10)
      return false;
   map->props[slot] = (Furniture){.pos = b.center, .size = b.size, .kind = body.kind, .yaw = b.yaw};
   map->propIds[slot] = node->uid;
   strcpy(map->propNames[slot], node->name);
   return true;
}

static bool read_lamp(const fw_map_file_t *file, LodgeMap *map, const fw_map_node_t *node, MapLighting *lights)
{
   Drive drive;
   Fixture fixture;
   fw_light_settings_t native;
   bool special = READ(file, node, FIXTURE_DATA, fixture);
   if (special == READ(file, node, LAMP_DATA, drive) ||
       !fw_map_file_read(file, node->index, NULL, fw_light_schema(), &native, sizeof native))
      return false;
   fw_instance_t b = {0};
   LodgeNode *o = read_box(file, map, node, special ? FIXTURE_DATA : LAMP_DATA, &b);
   if (!o)
      return false;
   o->body = special ? fixture.body : drive.body;
   for (int k = 0; k < COUNT(map->layouts); ++k)
      if (!add_solid(&map->layouts[k], o, 0))
         return false;
   if (special)
   {
      unsigned role = fixture.role;
      if (map->fixtureNodes[role] || native.light.type != (role <= SOUTH_SEARCH ? FW_LIGHT_SPOT : FW_LIGHT_POINT))
         return false;
      o->data.fixture = fixture;
      map->fixtureNodes[role] = map->count;
      map->fixtures[role] = native;
      return true;
   }
   if (lights->lamps[drive.slot] >= 0 || native.light.type != FW_LIGHT_POINT ||
       !native.enabled || native.gain != 1 || native.flicker || native.light.volumetric)
      return false;
   o->data.drive = drive;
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

// A single authoritative contact journal belongs to each layout. A layer
// may sit on a solid box or be a standalone marker on the same flat deck.
static bool bind_ground(const fw_map_file_t *file, LodgeMap *map)
{
   unsigned count;
   const fw_surface_patch_t *patches = fw_map_surface_patches(fw_map_file_asset(file), &count);
   for (unsigned k = 0; k < count; ++k)
   {
      const fw_surface_patch_t *p = patches + k;
      if (p->material.thickness > .35f || p->material.recovery > 600)
         return false;
      unsigned support = 0;
      for (unsigned i = 1; i <= map->count; ++i)
      {
         const LodgeNode *o = map->nodes + i;
         const fw_instance_t *b = &o->shape;
         bool attached = o->uid.high == p->uid.high && o->uid.low == p->uid.low;
         if (o->schema == SURFACE_DATA && o->body == SOLID && !b->tilt && !b->yaw &&
             fabsf(p->center.y - b->center.y - .5f * b->size.y) < .01f &&
             2 * fabsf(p->center.x - b->center.x) + p->width <= b->size.x + .001f &&
             2 * fabsf(p->center.z - b->center.z) + p->length <= b->size.z + .001f)
         {
            support = i;
            if (attached)
               break;
         }
         else if (attached)
            return false;
      }
      if (!support)
         return false;
      for (int i = 0; i < COUNT(map->layouts); ++i)
      {
         if (!(map->nodes[support].layouts & (1 << i)))
            continue;
         Lodge *l = map->layouts + i;
         if (l->coverNode)
            return false;
         l->coverNode = support;
         ground_configure(l, p);
      }
   }
   return true;
}

typedef struct
{
   fw_map_node_t node;
   Control key;
   unsigned route;
} ControlNode;

// Duplicate keeps the parent, while clipboard paste creates scene roots.
// Bind the same slots in every layout regardless of scene traversal order.
static bool collect_control(const fw_map_file_t *file, fw_map_node_t node, Control key,
                            ControlNode slots[CONTROL_CAPACITY], int *eyes)
{
   if (!node.editable || node.children || !node.name || !*node.name || strlen(node.name) >= 128 ||
       !playable(column(node.local + 12)))
      return false;
   ControlNode entry = {.node = node, .key = key};
   int k = key.role;
   if (k == CONTROL_EYE)
   {
      fw_flow_node_t first;
      if (*eyes >= EYE_CAPACITY ||
          !fw_map_file_read(file, node.index, NULL, fw_flow_schema(), &first, sizeof first))
         return false;
      entry.route = first.quest;
      k += (*eyes)++;
      while (k > CONTROL_EYE && slots[k - 1].route > entry.route)
      {
         slots[k] = slots[k - 1];
         --k;
      }
   }
   else if (slots[k].node.name || key.model)
      return false;
   slots[k] = entry;
   return true;
}

static bool read_control(const fw_map_file_t *file, LodgeMap *map, fw_alloc_t *storage, const ControlNode *entry, int k)
{
   const fw_map_node_t *node = &entry->node;
   if (!node->name)
      return false;
   static const int actions_by_role[CONTROL_COUNT] = {
       [CONTROL_BUTTON] = ACT_START, [CONTROL_STORE] = ACT_SHOP, [CONTROL_BREAKER] = ACT_POWER,
       [CONTROL_GENERATOR] = ACT_GEN, [CONTROL_EYE] = ACT_CAPTURE};
   bool capture = entry->key.role == CONTROL_EYE;
   if (capture)
   {
      fw_instance_t eye = {0};
      if (!box_transform(node, &eye) || eye.tilt || eye.size.x < .25f || eye.size.x > 10 ||
          fabsf(eye.size.x - eye.size.y) > .0001f || fabsf(eye.size.x - eye.size.z) > .0001f)
         return false;
      map->eyePose[k - CONTROL_EYE] = fw_box_pose(eye);
      map->eyeModel[k - CONTROL_EYE] = prize_models[entry->key.model];
   }
   map->controls[k] = column(node->local + 12);
   map->controlIds[k] = node->uid;
   strcpy(map->controlNames[k], node->name);
   bool bound = false;
   for (unsigned slot = 0; slot < FW_INTERACTION_SLOTS; ++slot)
   {
      fw_interaction_t *r = &map->actions[k][slot];
      if (!fw_map_file_read(file, node->index, NULL, fw_interaction_schema_at(slot), r, sizeof *r))
         continue;
      if (r->action != actions_by_role[entry->key.role] || (capture && (!r->once || r->timer)) ||
          (!r->no_input && (r->binding != INTERACT || !r->range)) ||
          (r->no_input && !r->hit && !r->proximity && !r->collision && !r->timer) ||
          (r->action == ACT_SHOP && (r->hit || r->proximity || r->collision || r->timer)))
         return false;
      bound = true;
      map->proximity |= r->proximity;
      map->timers |= r->timer;
      map->contacts[k] |= r->collision;
   }
   if (!bound || (k == CONTROL_STORE && fw_map_file_has_tag(file, node->index, "flow.event")))
      return false;
   if (k != CONTROL_STORE)
   {
      const char *error;
      map->graphs[k] = fw_map_file_graph(file, node->index, storage, &error);
      if (!map->graphs[k])
      {
         fprintf(stderr, "Invalid graph on %s: %s\n", node->name, error);
         return false;
      }
   }
   return true;
}

static bool decode(const fw_map_file_t *file, LodgeMap *map, MapLighting *lights, fw_alloc_t *storage)
{
   if (!map->nodes)
      map->nodes = fw_alloc_push_struct_array(fw_map_file_arena(file), LodgeNode, LODGE_NODES + 1);
   const fw_reflection_probe_t *probes = fw_map_probes(fw_map_file_asset(file), &map->probeCount);
   if (map->probeCount)
      memcpy(map->probes, probes, sizeof(*probes) * map->probeCount);
   fw_map_node_t roots[GROUPS] = {0}, root;
   bool spawn[MAXP] = {0};
   ControlNode slots[CONTROL_CAPACITY] = {0};
   for (int i = 0; i < LAMP_COUNT; ++i)
      lights->lamps[i] = -1;
   for (int i = 0; i < ENV_COUNT; ++i)
      lights->environment[i] = -1;

   // Resolve typed groups first. Labels and file order are for authors.
   for (unsigned n = 0; fw_map_file_child(file, -1, n, &root); ++n)
   {
      Control key;
      if (READ(file, &root, CONTROL_DATA, key))
      {
         if (key.role != CONTROL_EYE || !collect_control(file, root, key, slots, &map->eyeCount))
            return false;
         continue;
      }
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
             !node.editable || !node.name || !*node.name || strlen(node.name) >= 128)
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
               if (!read_lamp(file, map, &node, lights))
                  return false;
               break;
            case ENVIRONMENT:
               if (!environment(file, &node, lights))
                  return false;
               if (lights->environment[POWERED] == node.index)
                  strcpy(map->skyName, node.name);
               break;
            case CONTROLS:
            {
               Control key;
               if (!READ(file, &node, CONTROL_DATA, key) ||
                   !collect_control(file, node, key, slots, &map->eyeCount))
                  return false;
               break;
            }
         }
      }
   }
   if (!map->eyeCount)
      return false;
   for (int i = 0; i < CONTROL_EYE + map->eyeCount; ++i)
      if (!read_control(file, map, storage, slots + i, i))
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
      for (int j = 1; j < map->eyeCount; ++j)
      {
         if (l->ns >= COUNT(l->solid) - DEBUG_BOXES)
            return false;
         fw_part_pose_t pose = map->eyePose[j];
         l->solid[l->ns++] = collectible_stand(pose.origin, len(pose.y), CONTROL_EYE + j);
      }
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
   for (int i = 0; i < FIXTURES; ++i)
      if (!map->fixtureNodes[i])
         return false;
   for (int i = 0; i < ENV_COUNT; ++i)
      if (lights->environment[i] < 0)
         return false;
   if (!bind_ground(file, map))
      return false;
   lights->hash = lighting_hash(&lights->defaults, &lights->rig);
   return lights->hash != 0;
}

static fw_map_file_t *open_lodge(const char *path, MapLighting *lights)
{
   fw_map_file_t *file = fw_map_file_open(path, lodge_catalog());
   if (file && decode(file, fw_alloc_push_struct(fw_map_file_arena(file), LodgeMap), lights, fw_map_file_arena(file)))
      return file;
   fprintf(stderr, "%s: invalid lodge layout or lighting\n", path);
   fw_map_file_close(file);
   return NULL;
}

bool lighting_check_map(const char *path)
{
   MapLighting lights = {0};
   fw_map_file_t *file = open_lodge(path, &lights);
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

// Local startup and shared F12 both supply an immutable snapshot. Decode
// those bytes once, keeping live node records in the receiving map's arena.
bool lodge_decode(App *g, fw_alloc_t *storage, const void *bytes, size_t size)
{
   fw_map_file_t *file = fw_map_file_decode(bytes, size, lodge_catalog());
   if (!file)
      return false;
   LodgeMap *map = fw_alloc_push_struct(storage, LodgeMap);
   map->nodes = fw_alloc_push_struct_array(storage, LodgeNode, LODGE_NODES + 1);
   MapLighting lights = {0};
   bool ok = decode(file, map, &lights, storage);
   if (ok)
   {
      g->mapRevision = fw_map_source_hash(fw_map_file_asset(file));
      g->map = map;
      g->lighting.map = lights.defaults;
      g->lighting.rig = lights.rig;
      g->lighting.mapHash = lights.hash;
   }
   fw_map_file_close(file);
   return ok;
}

// Custom presentation decodes the same layout as restart. No live bodies,
// player state or network snapshots are needed to render the draft.
const void *decode_map_preview(fw_alloc_t *storage, const void *glb, size_t size)
{
   App *preview = fw_alloc_push_struct(storage, App);
   return lodge_decode(preview, storage, glb, size) ? preview : NULL;
}

// Packaged games and non-authoritative sessions use the gameplay data loader.
bool load_lodge(fw_game_t *game, const void *bytes, size_t size)
{
   App *g = game->state;
   if (g->map)
      return false;
   const char *name = lodge_file();
   if (!strncmp(name, "map-source/", 11) &&
       !fw_game_asset_path(name, g->lighting.source, sizeof g->lighting.source))
      return false;
   if (lodge_decode(g, game->engine, bytes, size))
      return true;
   fprintf(stderr, "%s: invalid lodge layout or lighting\n", name);
   return false;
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
   return decode(candidate, map, &after, fw_map_file_arena(candidate)) && after.hash == *(const uint64_t *)context;
}

bool lighting_save_map(Lighting *l)
{
   MapLighting before = {0};
   l->status = "Cannot save map defaults.";
   uint64_t hash = lighting_hash(&l->draft, &l->rig);
   if (!l->source[0] || !hash)
      return false;
   fw_map_file_t *file = open_lodge(l->source, &before);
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

// Reuse only selection identities. Node order can change on a document reload.
void preview_owners(App *g, const App *live)
{
   for (unsigned i = 1; i <= g->map->count; ++i)
   {
      fw_authored_id_t uid = g->map->nodes[i].uid;
      const LodgeNode *n = i <= live->map->count ? live->map->nodes + i : NULL;
      g->level->fixed[i] = n && n->uid.high == uid.high && n->uid.low == uid.low ?
         live->level->fixed[i] : fw_entity_find_authored(live->reg, (fw_placement_id_t){1}, uid);
   }
   for (int i = 0; i < PROPS; ++i)
      g->level->furn[i].id = fw_entity_find_authored(live->reg, (fw_placement_id_t){1}, g->map->propIds[i]);
   for (int i = 0; i < CONTROL_COUNT; ++i)
      g->sim->control[i] = fw_entity_find_authored(live->reg, (fw_placement_id_t){1}, g->map->controlIds[i]);
   for (int i = 0; i < LAMP_COUNT; ++i)
      g->sim->grid.lamps[i] = fw_entity_find_authored(live->reg, (fw_placement_id_t){1}, g->lighting.rig.lampIds[i]);
   for (int i = 0; i < FIXTURES; ++i)
      g->level->fixtures[i] = g->level->fixed[g->map->fixtureNodes[i]];
   g->sim->atv = live->sim->atv;
}

void build_lodge(App *g, int count)
{
   Lodge *l = &g->level->lodge;
   *l = g->map->layouts[count <= 3 ? 0 : count <= 6 ? 1 : 2];
   // A viewer has already decoded the requested frame before binding its layout.
   if (!g->reviewLevel)
      memset(&g->level->tracks, 0, sizeof g->level->tracks);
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
