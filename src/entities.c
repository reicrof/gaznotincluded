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
