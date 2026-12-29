#include "grenville.h"

bool create_effects(fw_alloc_t *level, Simulation *s)
{
   return fw_particles_create(level, (fw_particle_limits_t){24576, 4096}, &s->effectTick) &&
          fw_decals_create(level, 768, &s->effectTick);
}

void age_effects(Simulation *s)
{
   for (int i = 0; i < COUNT(s->fx); ++i)
      if (s->fx[i].time > 0)
         s->fx[i].time -= DT;
}

static fw_alloc_t *effect_level(App *g)
{
   return g->reviewLevel ? g->reviewLevel : g->game->level;
}

// The host sends the final contact in the effect packet. Position seeds
// keep the artwork identical across viewers, independent of arrival time.
void surface_mark(App *g, Effect e)
{
   if (!g->game)
      return;
   uint32_t seed = (uint32_t)(int32_t)roundf(e.a.x * 100) * 73856093u ^
                   (uint32_t)(int32_t)roundf(e.a.y * 100) * 19349663u ^
                   (uint32_t)(int32_t)roundf(e.a.z * 100) * 83492791u;
   fw_decal_t mark = {
       .position = e.a,
       .normal = e.b,
       .rotation = 2 * PI * noise(seed),
       .depth = .055f,
       .lifetime_ms = MARK_SECONDS * 1000,
       .fade_ms = 5000};
   switch (e.kind)
   {
      case FX_BULLET:
         mark.radius = .064f + .024f * noise(seed + 1);
         mark.sprite = 1 + seed % 3;
         break;
      case FX_SMOKE:
         mark.sprite = 4;
         mark.radius = .44f;
         mark.lifetime_ms = SOOT_SECONDS * 1000;
         break;
      case FX_FRAG:
         mark.sprite = 5 + seed % 2;
         mark.radius = 1.72f;
         mark.grow_ms = 85;
         break;
      case FX_MOLOTOV:
         mark.sprite = 7;
         mark.radius = 1.92f;
         mark.grow_ms = 680;
         fw_decals_emit(effect_level(g), mark);
         mark.sprite = 8;
         mark.blend = FW_DECAL_ADDITIVE;
         mark.lifetime_ms = 9300;
         mark.fade_ms = 4400;
         break;
      default:
         return;
   }
   fw_decals_emit(effect_level(g), mark);
}

// Live play and match review use the same sprites, timing and seeded motion.
static unsigned burst_seed(unsigned tick, V at)
{
   return tick * 1987u + (unsigned)(int32_t)(at.x * 131 + at.z * 139 + 50000);
}

void muzzle_burst(fw_alloc_t *level, unsigned tick, V at)
{
   unsigned seed = burst_seed(tick, at);
   fw_particles_emit(level, at, (fw_particle_burst_t){
       .count = 5, .seed = seed, .lifetime_ms = 57, .radius = .047, .spread = 1.42, .color = {4, 1.65, .21}});
   fw_particles_emit(level, at, (fw_particle_burst_t){
       .count = 4, .seed = seed, .sprite = 5, .sprite_count = 2, .spin_variation = 1,
       .lifetime_ms = MUZZLE_SMOKE_MS, .radius = .03, .end_radius = .19, .spread = .38,
       .velocity = {0, .28, 0}, .color = {.33, .35, .38}, .opacity = .25, .flags = FW_PARTICLE_ALPHA});
}

// Emit on simulation ticks only. Additional views and shadow passes sample the same burst history.
static void emit_at(App *g, V at, fw_particle_burst_t b)
{
   b.seed ^= burst_seed(g->sim->now, at);
   fw_particles_emit(effect_level(g), at, b);
}
void burst_fx(App *g, Effect e)
{
   if (!g->game || g->opts.headless)
      return;
   if (e.kind == FX_MUZZLE)
      muzzle_burst(effect_level(g), g->sim->now, e.a);
   else if (e.kind == FX_SPARK || e.kind == FX_BLAST)
   {
      bool big = e.kind == FX_BLAST;
      emit_at(
          g,
          e.a,
          (fw_particle_burst_t){
              .count = big ? 58 : 11,
              .lifetime_ms = big ? 820 : 320,
              .radius = big ? .136 : .081,
              .spread = big ? 8 : 3.4,
              .spread_drag = 2,
              .gravity = 8.5,
              .velocity = {0, 1.3, 0},
              .color = {4, 1.38, .24},
              .lifetime_variation = .48,
              .sprite = 7,
              .flags = FW_PARTICLE_ALONG_VELOCITY});
      if (big)
      {
         emit_at(
             g,
             e.a,
             (fw_particle_burst_t){
                 .count = 30,
                 .lifetime_ms = 470,
                 .radius = .56,
                 .spread = 5,
                 .spread_drag = 1,
                 .velocity = {0, 1, 0},
                 .color = {3, .54, .06},
                 .stagger_ms = 120});
         emit_at(
             g,
             e.a,
             (fw_particle_burst_t){
                 .count = 21,
                 .sprite = 5,
                 .sprite_count = 2,
                 .spin_variation = 1,
                 .lifetime_ms = 1770,
                 .radius = .33,
                 .end_radius = 1.13,
                 .spread = 2.3,
                 .spread_drag = 1,
                 .velocity = {0, 1, 0},
                 .color = {.11, .13, .14},
                 .opacity = .61,
                 .fade_in = .15,
                 .flags = FW_PARTICLE_ALPHA});
      }
   }
   else if (e.kind == FX_DEPOSIT || e.sound == S_PICKUP || e.sound == S_BUY || e.sound == S_HEAL ||
            e.sound == S_BREAKER || e.sound == S_GENERATOR || e.sound == S_RIDE || e.sound == S_SWITCH)
   {
      emit_at(
          g,
          e.a,
          (fw_particle_burst_t){
              .count = 14,
              .lifetime_ms = 440,
              .velocity = {0, .7, 0},
              .spread = 1,
              .radius = .033,
              .color = {.12, 2, 1.87}});
   }
}
static void flame(App *g, V p, float width, int id)
{
   if ((g->sim->now + id) % 3)
      return;
   float w = width * .5;
   V base = add(p, v(w * (noise(g->sim->now + id) - .5), 0, w * 1.8 * (noise(g->sim->now + 31 * id + 9) - .5)));
   emit_at(
       g,
       base,
       (fw_particle_burst_t){
           .count = 7,
           .sprite = 1,
           .sprite_count = 4,
           .lifetime_ms = 770,
           .radius = .312,
           .end_radius = .094,
           .velocity = {0, 1.47, 0},
           .stagger_ms = 48,
           .spread = .28,
           .turbulence = .082,
           .color = {1.74, .42, .023},
           .opacity = .62,
           .lifetime_variation = .39,
           .fade_in = .11,
           .fade_out = .54});
   emit_at(
       g,
       base,
       (fw_particle_burst_t){
           .count = 5,
           .sprite = 1,
           .sprite_count = 4,
           .lifetime_ms = 438,
           .radius = .254,
           .velocity = {0, .97, 0},
           .spread = .28,
           .turbulence = .057,
           .color = {3.33, 1.21, .126},
           .opacity = .62,
           .fade_out = .65});
   if ((g->sim->now + id) % 12 == 0)
      emit_at(
          g,
          base,
          (fw_particle_burst_t){
              .count = 4,
              .lifetime_ms = 1553,
              .radius = .022,
              .velocity = {.24, 1.26, 0},
              .spread = .57,
              .turbulence = .22,
              .color = {4, 1.44, .21},
              .stagger_ms = 182,
              .lifetime_variation = .34});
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

// Emit one fixed tick. On a seek, only include sources already active
// at that tick, so a fresh smoke grenade never starts fully developed.
void ambient_tick(App *g, unsigned age)
{
   if (g->opts.headless)
      return;
   ground_spray(g, age);
   flame(g, v(-5.94, .62, -.35), .94, 0);
   flame(g, v(-6.06, .62, .34), .95, 1);
   flame(g, v(13, .2, 25), 1.04, 1);
   if (g->sim->now % 6 == 0)
   {
      emit_at(
          g,
          v(-6.98, 9.47, 0),
          (fw_particle_burst_t){
              .count = 3,
              .sprite = 5,
              .sprite_count = 2,
              .spin_variation = .3,
              .lifetime_ms = 5760,
              .velocity = {.94, 1.15, .05},
              .turbulence = .48,
              .spread = .35,
              .radius = .47,
              .end_radius = 2.39,
              .fade_in = .09,
              .opacity = .19,
              .color = {.21, .265, .36},
              .flags = FW_PARTICLE_ALPHA});
   }
   // Use the spawn tick on both paths. Subtracting a seek offset from
   // accumulated float time changes the wind and the particle velocities.
   float wind = gust(g->sim->now * DT);
   // Wind-blown snow outside the roof perimeter. The ground shader handles drifting mist.
   for (unsigned i = 0; i < 4; i++)
   {
      float a = (noise(g->sim->now * 4 + i) - .5) * 76;
      V spot = i < 2 ? v(a, 10 + (i + 1) * .72, i ? 24 : -26) : v(i == 2 ? 26 : -28, 12, a);
      if (i < 2 || fabsf(a) < 24)
      {
         // Start with some flakes below the eaves during the initial seconds.
         if (g->sim->now < 300 && i % 2 == g->sim->now % 2)
            spot.y = 1.8f + noise(g->sim->now * 17 + i) * 8.2f;
         emit_at(
             g,
             spot,
             (fw_particle_burst_t){
                 .count = 3,
                 .sprite = 8,
                 .spin_variation = 2,
                 .lifetime_ms = 6830,
                 .velocity = {.4 + wind * 1.35, -1.93 - wind * .38, .06 + wind * .29},
                 .lifetime_variation = .16,
                 .spread = .68,
                 .turbulence = .46 + wind * .54,
                 .radius = .048,
                 .end_radius = .034,
                 .color = {.62, .72, .91},
                 .opacity = .61,
                 .fade_in = .13,
                 .fade_out = .2,
                 .flags = FW_PARTICLE_ALPHA});
      }
   }
   if (g->sim->now % 3 == 0)
   {
      float x = -18 + 36 * noise(g->sim->now + 203);
      V flurry = v(x, 2.6f + noise(g->sim->now + 249) * 2.7f, (g->sim->now % 2 ? -1 : 1) * 19.5f);
      emit_at(
          g,
          flurry,
          (fw_particle_burst_t){
              .count = 4,
              .sprite = 8,
              .lifetime_ms = 2970,
              .velocity = {.6f + wind * 1.55f, -1.25f, .02f},
              .spread = .51f,
              .turbulence = .4f,
              .spin_variation = 1,
              .radius = .032f,
              .end_radius = .016f,
              .color = {.64f, .78f, .97f},
              .opacity = .63f,
              .fade_in = .18f,
              .fade_out = .23f,
              .flags = FW_PARTICLE_ALPHA});
   }
   const Match *m = &g->sim->m;
   bool powered = g->sim->grid.powered;
   if (age && (age > m->ticks || m->ticks - age < OUTAGE_TICK))
      powered = true;
   else if (age && m->ticks - age < m->powerTick)
      powered = !powered;
   if (powered && g->sim->now % 12 == 0)
      for (int j = -1; j <= 1; j++)
      {
         emit_at(
             g,
             v(0, 2.88, j * 8.8),
             (fw_particle_burst_t){
                 .count = 5,
                 .lifetime_ms = 3700,
                 .radius = .013,
                 .end_radius = .009,
                 .velocity = {.07, -.17, .1},
                 .spread = .51,
                 .turbulence = .15,
                 .fade_in = .35,
                 .fade_out = .5,
                 .color = {1, .63, .34},
                 .opacity = .61});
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
      if (type == FIRE)
         flame(g, at, 3, i + 2);
      if (type == SMOKE && g->sim->now % 8 == 0)
         emit_at(
             g,
             add(at, up(.64)),
             (fw_particle_burst_t){
                 .count = 14,
                 .sprite = 5,
                 .sprite_count = 2,
                 .spin_variation = .43,
                 .lifetime_ms = 2600,
                 .radius = .41,
                 .end_radius = 2.57,
                 .velocity = {0, .53, 0},
                 .spread = 2.25,
                 .spread_drag = .61,
                 .turbulence = .43,
                 .color = {.16, .21, .25},
                 .opacity = .77,
                 .fade_in = .15,
                 .fade_out = .31,
                 .flags = FW_PARTICLE_ALPHA});
   }
}
