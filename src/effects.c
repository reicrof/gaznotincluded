#include "grenville.h"
#include "catalog.h"
#include "fieldwork_effects.h"

bool create_effects(fw_alloc_t *level, Simulation *s)
{
   return fw_particles_create(level, (fw_particle_limits_t){GRENVILLE_PARTICLES, GRENVILLE_BURSTS}, &s->effectTick) &&
          fw_decals_create(level, GRENVILLE_DECALS, &s->effectTick);
}

void age_effects(Simulation *s)
{
   for (int i = 0; i < COUNT(s->fx); ++i)
      if (s->fx[i].time > 0 || (s->fx[i].kind == FX_MUZZLE && s->fx[i].time > -MUZZLE_SMOKE_MS * .001f))
         s->fx[i].time -= DT;
}

static void visual(App *g, uint32_t id, V at, fw_effect_params_t params)
{
   if (!g->game)
      return;
   // Old recordings and isolated asset tests have pools but no live tick.
   if (g->reviewLevel || !g->game->engine)
      fw_effect_burst(g->reviewLevel ? g->reviewLevel : g->game->level, fw_generated_effects, id, at, params);
   else
      fw_effect_emit_ex(g->game, id, at, params);
}

// The same authoritative contact determines the artwork on every peer.
void surface_mark(App *g, Effect e)
{
   uint32_t seed = (uint32_t)(int32_t)roundf(e.a.x * 100) * 73856093u ^
                   (uint32_t)(int32_t)roundf(e.a.y * 100) * 19349663u ^
                   (uint32_t)(int32_t)roundf(e.a.z * 100) * 83492791u;
   fw_effect_params_t p = {.direction = e.b, .decal_rotation = 2 * PI * noise(seed)};
   switch (e.kind)
   {
      case FX_BULLET:
         p.decal_radius = .064f + .024f * noise(seed + 1);
         p.decal_variant = seed % 3;
         visual(g, FX_GREN_HOLE, e.a, p);
         break;
      case FX_SMOKE:
         visual(g, FX_GREN_SOOT, e.a, p);
         break;
      case FX_FRAG:
         p.decal_variant = seed % 2;
         visual(g, FX_GREN_CRATER, e.a, p);
         break;
      case FX_MOLOTOV:
         visual(g, FX_GREN_SCORCH, e.a, p);
         visual(g, FX_GREN_GLOW, e.a, p);
         break;
   }
}

static uint32_t burst_seed(uint32_t tick, V at)
{
   return tick * 1987u + (unsigned)(int32_t)(at.x * 131 + at.z * 139 + 50000);
}

static void emit_at(App *g, uint32_t id, V at, fw_effect_params_t params)
{
   params.seed = burst_seed(g->sim->now, at);
   visual(g, id, at, params);
}

static bool interaction_sparks(int sound)
{
   return sound == S_PICKUP || sound == S_BUY || sound == S_HEAL || sound == S_BREAKER ||
          sound == S_GENERATOR || sound == S_RIDE || sound == S_SWITCH;
}

void burst_fx(App *g, Effect e)
{
   uint32_t id = e.kind == FX_MUZZLE ? FX_GREN_FLASH :
                 e.kind == FX_SPARK ? FX_GREN_SPARKS :
                 e.kind == FX_BLAST ? FX_GREN_EXPLOSION :
                 e.kind == FX_DEPOSIT || interaction_sparks(e.sound) ? FX_GREN_INTERACTION : 0;
   if (id)
      emit_at(g, id, e.a, (fw_effect_params_t){0});
}

static V flame_position(uint32_t tick, V p, float width, int id)
{
   float w = width * .5;
   return add(p, v(w * (noise(tick + id) - .5), 0, w * 1.8 * (noise(tick + 31 * id + 9) - .5)));
}

static void hearth(fw_ambient_t *out, uint32_t tick, V p, float width, int id)
{
   if ((tick + id) % 3)
      return;
   V base = flame_position(tick, p, width, id);
   fw_ambient_emit(out, FX_GREN_FLAME, base, burst_seed(tick, base), ZERO, 0);
   if ((tick + id) % 12 == 0)
      fw_ambient_emit(out, FX_GREN_EMBERS, base, burst_seed(tick, base), ZERO, 0);
}

static void update_gait(Gait *g, V pos, bool active)
{
   float rise = pos.y - g->last.y, vertical = fabsf(rise);
   V delta = flat(sub(pos, g->last));
   float step = len(delta);
   g->last = pos;
   if (!active || step > .81 || vertical > .6)
   {
      g->weight = g->air = g->speed = g->airborne = g->landing = 0;
      g->travel = ZERO;
      return;
   }
   g->speed += (step / DT - g->speed) * .16f;
   g->landing = fmaxf(0, g->landing - DT);
   if (rise > .043f || (g->airborne > 0 && (vertical > .012f || g->airborne < .34f)))
      g->airborne += DT;
   else if (g->airborne)
   {
      g->landing = .24f;
      g->airborne = 0;
   }
   float tuck = g->airborne ? 1 : 0;
   g->air += (tuck - g->air) * (tuck > g->air ? .31 : .082);
   if (step > .001)
   {
      g->travel = unit(fw_lerp(g->travel, unit(delta), .37f));
      g->stride = fmodf(g->stride + step * 3.89f, PI * 2);
   }
   g->weight += (clamp(step * 28, 0, 1) - g->weight) * .17;
}
void gaits_tick(App *g)
{
   for (int i = 0; i < MAXP; i++)
   {
      Player *p = &g->sim->m.player[i];
      Gait *pose = g->sim->gait + i;
      update_gait(pose, p->pos, p->hp && p->in && !p->seat);
      pose->down = p->in && !p->hp ? fminf(1, pose->down + DT) : 0;
      pose->hurt = p->hp && p->hp < pose->health ? .42f : fmaxf(0, pose->hurt - DT);
      pose->health = p->in ? p->hp : 0;
   }
   for (int i = 0; i < ENEMIES; i++)
      update_gait(g->sim->gait + MAXP + i, g->sim->m.enemy[i].pos, g->sim->m.enemy[i].hp);
}

void visuals_tick(App *g)
{
   gaits_tick(g);
   if (playing(g) && !g->guest)
      ground_contacts(g);
   Player *p = self(g);
   bool same = g->sim->seenRun == g->sim->m.run && playing(g);
   g->sim->hitTime = same && p->hits > g->sim->seenHits ? .14f : fmaxf(0, g->sim->hitTime - DT);
   g->sim->killTime = same && p->kills > g->sim->seenKills ? .26f : fmaxf(0, g->sim->killTime - DT);
   g->sim->seenHits = p->hits;
   g->sim->seenKills = p->kills;
   Match *m = &g->sim->m;
   g->sim->receiptTime = same ? fmaxf(0, g->sim->receiptTime - DT) : 0;
   if (same && m->purchases != g->sim->seenPurchases)
   {
      snprintf(
          g->sim->receipt,
          sizeof g->sim->receipt,
          "P%d   %s   -%d cores",
          1 + m->lastBuyer,
          item[m->lastItem].name,
          m->debug ? 0 : item[m->lastItem].price);
      g->sim->receiptTime = 2.2f;
   }
   else if (same && m->deposits > g->sim->seenDeposits)
   {
      snprintf(
          g->sim->receipt, sizeof g->sim->receipt, "+%u deposited    /    %d shared", m->deposits - g->sim->seenDeposits, m->balance);
      g->sim->receiptTime = 1.5f;
   }
   if (same && p->refused != g->sim->seenRefused)
   {
      ui_sound(g, S_DENIED);
      snprintf(g->sim->receipt, sizeof g->sim->receipt, "Order declined. Check stock and balance.");
      g->sim->receiptTime = 2.2f;
   }
   g->sim->seenRefused = p->refused;
   g->sim->seenPurchases = m->purchases;
   g->sim->seenDeposits = m->deposits;
   g->sim->seenRun = g->sim->m.run;
   hands_tick(g, same);
   ambient_tick(g, 0);
}

// Static lodge sources share one stateless sampler on live ticks and seeks.
static void weather(fw_ambient_t *out, uint32_t tick)
{
   hearth(out, tick, v(-5.94, .62, -.35), .94, 0);
   hearth(out, tick, v(-6.06, .62, .34), .95, 1);
   hearth(out, tick, v(13, .2, 25), 1.04, 1);
   if (tick % 6 == 0)
   {
      V chimney = v(-6.98, 9.47, 0);
      fw_ambient_emit(out, FX_GREN_CHIMNEY, chimney, burst_seed(tick, chimney), ZERO, 0);
   }
   // Use the spawn tick on both paths. Subtracting a seek offset from
   // accumulated float time changes the wind and the particle velocities.
   float wind = gust(tick * DT);
   // Wind-blown snow outside the roof perimeter. The ground shader handles drifting mist.
   for (unsigned i = 0; i < 4; i++)
   {
      float a = (noise(tick * 4 + i) - .5) * 76;
      V spot = i < 2 ? v(a, 10 + (i + 1) * .72, i ? 24 : -26) : v(i == 2 ? 26 : -28, 12, a);
      if (i < 2 || fabsf(a) < 24)
      {
         // Start with some flakes below the eaves during the initial seconds.
         if (tick < 300 && i % 2 == tick % 2)
            spot.y = 1.8f + noise(tick * 17 + i) * 8.2f;
         fw_ambient_emit(out, FX_GREN_SNOW, spot, burst_seed(tick, spot),
                         v(wind * 1.35f, -wind * .38f, wind * .29f), wind * .54f);
      }
   }
   if (tick % 3 == 0)
   {
      float x = -18 + 36 * noise(tick + 203);
      V flurry = v(x, 2.6f + noise(tick + 249) * 2.7f, (tick % 2 ? -1 : 1) * 19.5f);
      fw_ambient_emit(out, FX_GREN_FLURRY, flurry, burst_seed(tick, flurry), v(wind * 1.55f, 0, 0), 0);
   }
}

fw_effect_catalog_t gren_effects(void)
{
   fw_effect_catalog_t catalog = fw_generated_effects;
   catalog.ambient = (fw_ambient_def_t){.revision = 1, .sample = weather};
   return catalog;
}

// Emit one fixed tick. On a seek, only include sources already active
// at that tick, so a fresh smoke grenade never starts fully developed.
void ambient_tick(App *g, unsigned age)
{
   ground_spray(g, age);
   const Match *m = &g->sim->m;
   bool powered = g->sim->grid.powered;
   if (age && (age > m->ticks || m->ticks - age < OUTAGE_TICK))
      powered = true;
   else if (age && m->ticks - age < m->powerTick)
      powered = !powered;
   if (powered && g->sim->now % 12 == 0)
      for (int j = -1; j <= 1; j++)
      {
         emit_at(g, FX_GREN_DUST, v(0, 2.88, j * 8.8), (fw_effect_params_t){0});
      }
   for (int i = 0; i < FIELDS; i++)
   {
      const Field *f = m->area + i;
      const FieldTail *tail = g->sim->tails + i;
      V at = f->pos;
      int type = f->type;
      if (age && tail->type && age > m->ticks - tail->ended)
      {
         at = tail->pos;
         type = tail->type;
      }
      else if (!type || (age && age >= roundf(((type == FIRE ? 8 : 10) - f->time) * FW_TICK_RATE)))
         continue;
      if (type == FIRE && (g->sim->now + i + 2) % 3 == 0)
      {
         V base = flame_position(g->sim->now, at, 3, i + 2);
         emit_at(g, FX_GREN_FLAME, base, (fw_effect_params_t){0});
         if ((g->sim->now + i + 2) % 12 == 0)
            emit_at(g, FX_GREN_EMBERS, base, (fw_effect_params_t){0});
      }
      if (type == SMOKE && g->sim->now % 8 == 0)
         emit_at(g, FX_GREN_SMOKE, add(at, up(.64)), (fw_effect_params_t){0});
   }
   if (g->game)
      fw_effect_ambient_tick(g->reviewLevel ? g->reviewLevel : g->game->level, gren_effects(), g->sim->now);
}
