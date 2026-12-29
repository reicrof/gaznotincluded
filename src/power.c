#include "grenville.h"

// The lodge has one placement. The grid survives the teardown of each match.
// Each slot in the level owns its record, including after a world relocation.
static bool member(App *g, Id *slot, fw_authored_id_t uid)
{
   *slot = fw_entity_create(g->reg, (fw_entity_desc_t){.object = slot, .kind = ENTITY_GRID, .local_only = true});
   return slot->value && fw_entity_bind_authored(g->reg, *slot, (fw_placement_id_t){1}, uid) &&
          fw_entity_add_tag(g->reg, *slot, g->sim->grid.tag);
}

static bool profiles(App *g, Id id, const fw_state_field_t *off, unsigned count)
{
   // An empty profile restores the authored values of all managed fields.
   return fw_entity_define_state(g->reg, id, "powered", NULL, 0) == FW_COMPONENT_OK &&
          fw_entity_define_state(g->reg, id, "blackout", off, count) == FW_COMPONENT_OK;
}

static fw_light_t point(const Lamp *p, int index)
{
   return (fw_light_t){.type = FW_LIGHT_POINT, .position = p->position, .color = p->color,
                       .intensity = p->intensity, .radius = p->radius, .cast_shadows = p->shadows,
                       .shadow_key = index + 1};
}

static fw_light_t moon(const LightRig *rig, float intensity)
{
   return (fw_light_t){.type = FW_LIGHT_SUN, .direction = rig->moonDirection, .color = rig->moonColor,
                       .intensity = intensity, .cast_shadows = true};
}

static fw_environment_settings_t sky(const LightSettings *s, bool lit)
{
   return (fw_environment_settings_t){
       .enabled = true, .night = true, .clouds = true,
       .ambient = mul(lit ? v(.132, .172, .259) : v(.018, .034, .067), s->ambient[lit]),
       .atmosphere_tint = lit ? v(.56, .69, .89) : v(.24, .32, .48),
       .fog_start = 12, .fog_color = mul(s->fog[lit], lit ? 1 : .53f),
       .fog_strength = fminf(1, .89f * s->density)};
}

bool grid_bind(App *g)
{
   PowerGrid *grid = &g->sim->grid;
   const LightRig *rig = &g->lighting.rig;
   const LightSettings *map = &g->lighting.map;
   grid->tag = fw_tag_intern(g->reg, "grenville.grid");
   const fw_state_field_t off = {fw_light_schema(), "enabled", FW_FIELD_BOOL, {.boolean = false}};
   for (int i = 0; i < LAMP_COUNT; ++i)
   {
      const Lamp *p = &map->lamps[i];
      fw_light_settings_t lamp = {.light = point(p, i), .enabled = true, .gain = 1};
      if (!member(g, &grid->lamps[i], rig->lampIds[i]) ||
          fw_light_attach(g->reg, grid->lamps[i], lamp) != FW_COMPONENT_OK ||
          !profiles(g, grid->lamps[i], &off, p->grid ? 1 : 0))
         return false;
   }

   // The powered marker owns the live sky. The other environment markers
   // supply its second profile, moonlight and fog, without extra draw entries.
   fw_light_settings_t sun = {.light = moon(rig, map->moon), .enabled = true, .gain = 1};
   fw_environment_settings_t dark = sky(map, false);
   const fw_component_schema_t *env = fw_environment_schema();
   const fw_state_field_t blackout[] = {
       {env, "ambient", FW_FIELD_COLOR, {.vector = dark.ambient}},
       {env, "atmosphere_tint", FW_FIELD_COLOR, {.vector = dark.atmosphere_tint}},
       {env, "fog_color", FW_FIELD_COLOR, {.vector = dark.fog_color}},
       {fw_light_schema(), "gain", FW_FIELD_FLOAT, {.number = .31f}}};
   if (!member(g, &grid->sky, rig->skyId) ||
       !fw_entity_set_name(g->reg, grid->sky, g->map->skyName) ||
       fw_environment_attach(g->reg, grid->sky, sky(map, true)) != FW_COMPONENT_OK ||
       fw_light_attach(g->reg, grid->sky, sun) != FW_COMPONENT_OK ||
       !profiles(g, grid->sky, blackout, COUNT(blackout)))
      return false;
   grid->powered = true;
   return lodge_bind_lights(g);
}

static bool supplied(int stage)
{
   return stage == POWER_MAINS || stage == POWER_RESTORED;
}

// Called on authoritative changes, accepted snapshots and round resets.
// The registry uses the level clock. Match ticks can restart or skip ahead.
void grid_sync(App *g)
{
   PowerGrid *grid = &g->sim->grid;
   bool on = supplied(g->sim->m.power);
   if (on == grid->powered)
      return;
   // State profiles require monotonic commands. In a review only the
   // sampled scene time rewinds. Each switch is still an immediate edit.
   uint64_t tick = g->reviewLevel ? ++g->reviewGridTick : g->sim->effectTick;
   fw_state_result_t result = fw_entities_set_state(g->reg, (fw_placement_id_t){1}, grid->tag,
                                                    on ? "powered" : "blackout", tick, 0);
   if (result.matched != LAMP_COUNT + 1 || result.missing || result.rejected)
   {
      fprintf(stderr, "Invalid lodge grid: %u matched, %u missing, %u rejected\n",
              result.matched, result.missing, result.rejected);
      abort();
   }
   grid->powered = on;
   if (!on && playing(g) && g->game && g->game->state == g)
   {
      record_sound(g, S_OUTAGE, ZERO);
      if (!g->reviewAudio.active)
         local_sound(g, S_OUTAGE);
   }
}

void grid_set_stage(App *g, int stage)
{
   Match *m = &g->sim->m;
   if (supplied(stage) != supplied(m->power))
      m->powerTick = m->ticks;
   m->power = stage;
   mark_objective(g);
   grid_sync(g);
}

// F12 and personal lighting are presentation layers. They can change a
// lamp's circuit independently of the map, even while the game is paused.
fw_light_t lighting_source(const App *g, int index)
{
   fw_light_t source;
   if (g->lighting.open || g->lighting.overrideActive)
   {
      const Lamp *p = &lighting_current(g)->lamps[index];
      source = point(p, index);
      if (p->grid && !lighting_powered(g))
         source.intensity = 0;
   }
   else
      fw_light_output(g->reg, g->sim->grid.lamps[index], &source);
   return source;
}

void lighting_environment(const App *g, fw_environment_t *env, fw_environment_t *steady)
{
   const LightSettings *settings = lighting_current(g);
   if (g->lighting.open || g->lighting.overrideActive)
   {
      bool lit = lighting_powered(g);
      fw_environment_settings_t local = sky(settings, lit);
      fw_environment_apply(env, &local, ZERO);
      env->sun = moon(&g->lighting.rig, settings->moon * (lit ? 1 : .31f));
   }
   else
   {
      Id id = g->sim->grid.sky;
      fw_environment_values_t values;
      if (fw_environment_get(g->reg, id, &values))
         fw_environment_apply(env, &values.effective, ZERO);
      fw_light_output(g->reg, id, &env->sun);
   }
   // The lodge roof shelters the floor out to the porch thresholds. Fade
   // outdoor radiance at the walls while preserving local lamp highlights.
   env->interior.center = v(0, 3, 0);
   env->interior.half_extents = v(20, 3.5f, 17);
   env->interior.fade = 1.5f;
   env->interior.outdoor_scale = .46f;
   // Sample the same grid preset without wind and flicker for the probe faces.
   if (steady)
   {
      *steady = *env;
      steady->weather_seconds = 0;
      steady->sun.intensity *= .39f;
      steady->fog_end = 12 + 39 / fmaxf(1, settings->density);
   }
   float t = g->sim->time, wind = gust(t);
   env->weather_seconds = t;
   env->sun.intensity *= .39 + .072 * sinf(t * .19f) - .17f * wind;
   env->fog_end = 12 + (39 - 9 * wind) / fmaxf(1, settings->density);
}
