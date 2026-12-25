#include "grenville.h"

#define AUTH FW_FIELD_AUTHORED
#define NUMBER(T, name, member, lo, hi) {name, FW_FIELD_FLOAT, offsetof(T, member), AUTH, lo, hi, NULL, NULL, 0}
#define SLOT(T, member, limit) {#member, FW_FIELD_UINT, offsetof(T, member), AUTH, 0, (limit) - 1, NULL, NULL, 0}

static const fw_component_field_t fixture[] = {
    SLOT(Fixture, slot, LAMP_COUNT),
    NUMBER(Fixture, "pulse", pulse, 0, 1),
    NUMBER(Fixture, "frequency", frequency, 0, 20),
    NUMBER(Fixture, "phase", phase, -12, 12),
    NUMBER(Fixture, "sway", sway, 0, 2),
    NUMBER(Fixture, "sway_frequency", swayFrequency, 0, 20),
    {"flicker", FW_FIELD_BOOL, .offset = offsetof(Fixture, flicker), .flags = AUTH}};
static const fw_component_field_t weather[] = {
    {"brightness", FW_FIELD_FLOAT, offsetof(Weather, brightness), AUTH | FW_FIELD_WRITABLE, 0, 4, NULL, NULL, 0},
    NUMBER(Weather, "density", density, 0, 2)};
static const fw_component_field_t point[] = {
    SLOT(LodgePoint, slot, MAXP),
    NUMBER(LodgePoint, "radius", radius, 0, 5),
    {"position", FW_FIELD_VEC3, .offset = offsetof(LodgePoint, position), .min = -50, .max = 50}};
static const fw_component_field_t furnishing[] = {
    SLOT(Furnishing, slot, PROPS), SLOT(Furnishing, kind, LOG + 1)};

#define SCHEMA(key, T, list) {key, 1, sizeof(T), .fields = list, .field_count = COUNT(list)}
const fw_component_schema_t lodge_schemas[] = {
    [FIXTURE] = SCHEMA("grenville.fixture", Fixture, fixture),
    [WEATHER] = SCHEMA("grenville.weather", Weather, weather),
    [POINT] = SCHEMA("grenville.point", LodgePoint, point),
    [FURNISHING] = SCHEMA("grenville.furniture", Furnishing, furnishing)};

// Runtime types are registered separately. They are not legal GLB recipes.
#define LIVE_SLOT(T, n) {"slot", FW_FIELD_UINT, offsetof(T, slot), 0, 0, (n)-1, NULL, NULL, 0}
#define SWITCH(T, f) {#f, FW_FIELD_BOOL, .offset = offsetof(T, f), .flags = FW_FIELD_WRITABLE}
static const fw_component_field_t carryFields[] = {
    {"definition", FW_FIELD_ENTITY, .offset = offsetof(Carryable, definition)},
    LIVE_SLOT(Carryable, PROPS), SWITCH(Carryable, heavy), SWITCH(Carryable, grabbable)};
static const fw_component_field_t interactionFields[] = {
    LIVE_SLOT(Interaction, DROPS),
    {"radius", FW_FIELD_FLOAT, offsetof(Interaction, radius), FW_FIELD_WRITABLE, 0, 64, "m", NULL, 0},
    SWITCH(Interaction, enabled)};
static const fw_component_field_t brainFields[] = {LIVE_SLOT(RobotBrain, ENEMIES), SWITCH(RobotBrain, enabled)};
static const fw_component_field_t shotFields[] = {
    LIVE_SLOT(Ballistics, BULLETS),
    {"speed", FW_FIELD_FLOAT, offsetof(Ballistics, speed), FW_FIELD_WRITABLE, 0, 4096, "m/s", NULL, 0}};
static const fw_component_schema_t carrySchema = SCHEMA("grenville.carry", Carryable, carryFields);
static const fw_component_schema_t interactionSchema = SCHEMA("grenville.interaction", Interaction, interactionFields);
static const fw_component_schema_t brainSchema = SCHEMA("grenville.robot", RobotBrain, brainFields);
static const fw_component_schema_t shotSchema = SCHEMA("grenville.ballistics", Ballistics, shotFields);

fw_component_catalog_t lodge_components(void)
{
   return (fw_component_catalog_t){lodge_schemas, COUNT(lodge_schemas)};
}

static bool bind_point(App *g, fw_authored_id_t key, V position, Id *id)
{
   *id = fw_entity_find_authored(g->reg, (fw_placement_id_t){0}, key);
   LodgePoint *point = fw_component_edit(g->reg, *id, g->sim->pointType);
   if (!point)
      return false;
   point->position = position;
   return true;
}

const LodgePoint *lodge_point(const App *g, Id id)
{
   return fw_component_read(g->reg, id, g->sim->pointType);
}

bool lodge_bind(App *g)
{
   Simulation *s = g->sim;
   static const char *const labels[LODGE_KINDS] = {
      NULL, "lodge.props", "lodge.players", "lodge.robots", "lodge.atv", "lodge.drops", "lodge.zones", "lodge.rounds"};
   for (int i = 1; i < LODGE_KINDS; ++i)
      if (!(s->tags[i] = fw_tag_intern(g->reg, labels[i])).value)
         return false;
   s->chairs = fw_tag_intern(g->reg, "lodge.chairs");
   s->carryType = fw_component_register(g->reg, &carrySchema);
   s->interactionType = fw_component_register(g->reg, &interactionSchema);
   s->brainType = fw_component_register(g->reg, &brainSchema);
   s->ballisticsType = fw_component_register(g->reg, &shotSchema);
   if (!s->carryType.value || !s->interactionType.value || !s->brainType.value || !s->ballisticsType.value)
      return false;
   s->grid = fw_tag_find(g->reg, "lodge.grid");
   s->lamps = fw_tag_find(g->reg, "lodge.lamps");
   s->pointType = fw_component_find(g->reg, lodge_schemas[POINT].key);
   s->weatherType = fw_component_find(g->reg, lodge_schemas[WEATHER].key);
   s->fixtureType = fw_component_find(g->reg, lodge_schemas[FIXTURE].key);
   s->sky = fw_entity_find_authored(g->reg, (fw_placement_id_t){0}, g->map->sky);
   for (int i = 0; i < MAXP; ++i)
      if (!bind_point(g, g->map->starts[i], g->map->spawn[i], &s->starts[i]))
         return false;
   for (int i = 0; i < CONTROL_COUNT; ++i)
      if (!bind_point(g, g->map->controls[i], g->map->locations[i], &s->controls[i]))
         return false;
   return s->lamps.value && s->sky.value && s->fixtureType.value && s->weatherType.value && lighting_sync(g);
}

// Match records stay in the rewindable simulation. The host adds bodies to
// these same IDs. Guests keep only a view of the published records.
static void attach(App *g, Id *id, void *record, int kind, const fw_component_schema_t *schema, const void *initial)
{
   if (!id->value)
      *id = fw_entity_register_in(g->reg, g->sim->group, record, kind);
   if (!fw_entity_add_tag(g->reg, *id, g->sim->tags[kind]) ||
       fw_component_attach(g->reg, *id, schema, initial) != FW_COMPONENT_OK)
      abort();
}

void lodge_retire(App *g, Id *id)
{
   if (id->value)
   {
      if (!fw_entity_request_destroy(g->reg, *id))
         abort();
      *id = (Id){0};
   }
}

void lodge_prop(App *g, int i)
{
   Furniture *f = &g->sim->furn[i];
   Id source = fw_entity_find_authored(g->reg, (fw_placement_id_t){0}, g->map->furniture[i]);
   bool heavy = f->kind == TABLE || f->kind == COUCH || f->kind == SHELF || f->kind == CANOE || f->kind == WOODPILE;
   attach(g, &f->id, f, LODGE_PROP, &carrySchema, &(Carryable){source, i, heavy, true});
   if (!source.value || (f->kind == CHAIR && !fw_entity_add_tag(g->reg, f->id, g->sim->chairs)))
      abort();
}

const Carryable *carryable(const App *g, int i)
{
   return fw_component_read(g->reg, g->sim->furn[i].id, g->sim->carryType);
}

float interaction_radius(const App *g, Id id)
{
   const Interaction *action = fw_component_read(g->reg, id, g->sim->interactionType);
   return action && action->enabled ? action->radius : 0;
}

void lodge_player(App *g, int i)
{
   Simulation *s = g->sim;
   attach(g, &s->pawn[i], &s->m.player[i], LODGE_PLAYER, &interactionSchema, &(Interaction){i, .53f, true});
}

void lodge_robot(App *g, int i)
{
   Simulation *s = g->sim;
   if (s->botId[i].value)
      return;
   attach(g, &s->botId[i], &s->m.enemy[i], LODGE_ROBOT, &brainSchema, &(RobotBrain){i, true});
   if (s->world && !fw_entity_attach_navigation(g->reg, s->botId[i]))
      abort();
}

void lodge_drop(App *g, int i)
{
   Simulation *s = g->sim;
   attach(g, &s->dropId[i], &s->m.loot[i], LODGE_DROP, &interactionSchema, &(Interaction){i, .33f, true});
}

void lodge_zone(App *g, int i)
{
   Simulation *s = g->sim;
   Field *zone = &s->m.area[i];
   attach(g, &s->zoneId[i], zone, LODGE_ZONE, &interactionSchema,
          &(Interaction){i, zone->type == SMOKE ? 4 : 2.5f, true});
}

void lodge_round(App *g, int i)
{
   Simulation *s = g->sim;
   Round *r = &s->round[i];
   attach(g, &s->roundId[i], r, LODGE_ROUND, &shotSchema, &(Ballistics){i, item[r->gun].speed});
}

// Reconcile occupancy at a fixed boundary, including skipped guest packets.
// Active records keep their IDs through pose correction and page refreshes.
void lodge_sync(App *g)
{
   Simulation *s = g->sim;
   if (!s->group.value)
   {
      s->group = fw_entity_group_create(g->reg);
      if (!s->group.value)
         abort();
      for (int i = 0; i < PROPS; ++i)
         lodge_prop(g, i);
   }
   if (!s->atv.value)
      attach(g, &s->atv, &s->m.bike, LODGE_ATV, &interactionSchema, &(Interaction){0, .64f, true});
   for (int i = 0; i < MAXP; ++i)
   {
      if (s->m.player[i].in && !s->pawn[i].value)
      {
         if (s->world)
            place_pawn(g, i);
         else
            lodge_player(g, i);
      }
      else if (!s->m.player[i].in && !g->peers[i])
         lodge_retire(g, &s->pawn[i]);
   }
   for (int i = 0; i < ENEMIES; ++i)
   {
      if (!s->m.enemy[i].hp)
         lodge_retire(g, &s->botId[i]);
      else if (!s->botId[i].value)
         lodge_robot(g, i);
   }
   for (int i = 0; i < DROPS; ++i)
   {
      if (!s->m.loot[i].gear.type)
         lodge_retire(g, &s->dropId[i]);
      else if (!s->dropId[i].value)
         lodge_drop(g, i);
   }
   for (int i = 0; i < FIELDS; ++i)
   {
      if (!s->m.area[i].type)
         lodge_retire(g, &s->zoneId[i]);
      else if (!s->zoneId[i].value)
         lodge_zone(g, i);
   }
   for (int i = 0; i < BULLETS; ++i)
      if (s->round[i].left <= 0)
         lodge_retire(g, &s->roundId[i]);
}

static const char *lodge_name(uint16_t kind)
{
   static const char *const names[LODGE_KINDS] = {
      NULL, "Furniture", "Survivor", "Robot", "ATV", "Pickup", "Smoke or fire", "Projectile"};
   return kind < LODGE_KINDS ? names[kind] : NULL;
}

static bool lodge_bounds(const fw_game_t *game, Id id, fw_box_geometry_t *out)
{
   const App *g = game->state;
   fw_entity_ref_t ref = fw_entity_lookup(game->entities, id);
   if (!ref.object || ref.body)
      return false;
   switch (ref.kind)
   {
      case LODGE_PROP:
      {
         const Furniture *f = ref.object;
         int i = f - g->sim->furn;
         *out = (fw_box_geometry_t){g->sim->m.prop[i].pos, f->size, 0};
         break;
      }
      case LODGE_PLAYER:
         *out = (fw_box_geometry_t){((Player *)ref.object)->pos, v(.64, 1.8, .64), 0};
         break;
      case LODGE_ROBOT:
      {
         const Robot *r = ref.object;
         *out = (fw_box_geometry_t){r->pos, v(1, botHeight(r->kind), 1), 0};
         break;
      }
      case LODGE_ATV:
         *out = (fw_box_geometry_t){((Quad *)ref.object)->pos, v(1.6, 1.2, 2.8), 0};
         break;
      case LODGE_DROP:
         *out = (fw_box_geometry_t){((Drop *)ref.object)->pos, v(.33, .33, .33), 0};
         break;
      case LODGE_ZONE:
      {
         float d = fmaxf(.1f, 2 * interaction_radius(g, id));
         *out = (fw_box_geometry_t){((Field *)ref.object)->pos, v(d, d, d), 0};
         break;
      }
      case LODGE_ROUND:
         *out = (fw_box_geometry_t){((Round *)ref.object)->pos, v(.08, .08, .08), 0};
         break;
      default:
         return false;
   }
   return true;
}

const fw_game_timeline_ops_t lodge_hierarchy = {.name = lodge_name, .bounds = lodge_bounds};
