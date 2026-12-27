#include "grenville.h"

// Render between authoritative poses. Never interpolate identities, inventory,
// damage or other discrete state. A teleport must not sweep across the map.
static V blend(V a, V b, float t)
{
   V d = sub(b, a);
   return dot(d, d) > 9 ? b : add(a, mul(d, t));
}
static float angle(float a, float b, float t)
{
   return a + t * remainderf(b - a, 2 * PI);
}
static void smooth_others(App *g)
{
   Multiplayer *mp = &g->mp;
   for (int page = 0; page < LOOT_PAGES; page++)
   {
      if (!mp->lootBlend[page])
         continue;
      float t = 1.f / mp->lootBlend[page]--;
      for (int i = page * LOOT_PER_PAGE; i < (page + 1) * LOOT_PER_PAGE; i++)
         if (g->sim->m.loot[i].gear.type)
            g->sim->m.loot[i].pos = blend(g->sim->m.loot[i].pos, mp->target.loot[i].pos, t);
   }
   if (mp->blend)
   {
      float t = 1.f / mp->blend--;
      for (int i = 0; i < MAXP; i++)
      {
         Player *a = &g->sim->m.player[i], *b = &mp->target.player[i];
         if (i == g->input.me || !a->in)
            continue;
         a->pos = blend(a->pos, b->pos, t);
         a->yaw = angle(a->yaw, b->yaw, t);
         a->pitch += (b->pitch - a->pitch) * t;
      }
      for (int i = 0; i < ENEMIES; i++)
      {
         Robot *a = &g->sim->m.enemy[i], *b = &mp->target.enemy[i];
         if (!a->hp)
            continue;
         a->pos = blend(a->pos, b->pos, t);
         a->yaw = angle(a->yaw, b->yaw, t);
         // Smooth the visible attack between host frames without starting
         // a new attack or predicting damage, a beam or a detonation.
         if (g->sim->now > mp->arrived)
         {
            if (a->timer > 0)
               a->timer = fmaxf(.001f, a->timer - DT);
            a->rest = fmaxf(0, a->rest - DT);
         }
      }
      g->sim->m.bike.pos = blend(g->sim->m.bike.pos, mp->target.bike.pos, t);
      g->sim->m.bike.yaw = angle(g->sim->m.bike.yaw, mp->target.bike.yaw, t);
      g->sim->m.bike.pitch = angle(g->sim->m.bike.pitch, mp->target.bike.pitch, t);
      g->sim->m.bike.roll = angle(g->sim->m.bike.roll, mp->target.bike.roll, t);
   }
   if (mp->propBlend)
   {
      float t = 1.f / mp->propBlend--;
      for (int i = 0; i < PROPS; i++)
      {
         Pose *a = &g->sim->m.prop[i], *b = &mp->target.prop[i];
         a->pos = blend(a->pos, b->pos, t);
         float same = 0, size = 0;
         for (int j = 0; j < 4; j++)
            same += a->q[j] * b->q[j];
         for (int j = 0; j < 4; j++)
         {
            a->q[j] += ((same < 0 ? -b->q[j] : b->q[j]) - a->q[j]) * t;
            size += a->q[j] * a->q[j];
         }
         if (size > .001f)
            for (int j = 0; j < 4; j++)
               a->q[j] /= sqrtf(size);
      }
   }
}

// The host alone solves rigid bodies and ramps. Clip short speculative strides
// against the static lodge, allowing the player to slide along a wall.
static void stride(App *g, V *p, V step)
{
   for (int i = 0; i < g->level->lodge.ns; i++)
   {
      Wall w = g->level->lodge.solid[i];
      V d = sub(*p, w.p);
      if (w.tilt || fabsf(d.y) >= .84f + w.sz.y * .5f)
         continue;
      float x = .32f + w.sz.x * .5f, z = .32f + w.sz.z * .5f;
      if (fabsf(d.z) < z && fabsf(d.x) >= x && fabsf(d.x + step.x) < x)
         step.x = copysignf(x, d.x) - d.x;
      if (fabsf(d.x + step.x) < x && fabsf(d.z) >= z && fabsf(d.z + step.z) < z)
         step.z = copysignf(z, d.z) - d.z;
   }
   *p = add(*p, step);
}

// Replay only unacknowledged commands from the latest authoritative pose.
// Cap speculation at 300 ms so a stalled connection cannot walk across the map.
static Player replay(App *g)
{
   Multiplayer *mp = &g->mp;
   Prediction *pr = &mp->prediction;
   Player p = mp->target.player[g->input.me];
   if (!p.hp || p.seat)
      return p;
   bool grounded = pr->grounded;
   float vy = pr->vertical;
   uint64_t end = mp->seq;
   uint64_t first = end > 18 ? end - 17 : 1;
   if (first <= pr->ack)
      first = pr->ack + 1;
   for (uint64_t n = first; n <= end; n++)
   {
      Sample *s = &pr->history[n % INPUT_HISTORY];
      if (s->sequence != n)
         continue;
      V speed = walk_velocity(&p, &s->cmd);
      p.jump = fmaxf(0, p.jump - DT);
      if ((s->cmd.actions & JUMP) && grounded && !p.jump)
      {
         grounded = false;
         vy = 6;
         p.jump = .25f;
      }
      if (!grounded)
         speed.y = (vy -= 18 * DT);
      stride(g, &p.pos, mul(speed, DT));
      p.pos.y = fmaxf(p.pos.y, .9f);
   }
   return p;
}

void local_flash(App *g, Player *p)
{
   int gun = held(p)->type;
   if (gun < PISTOL || gun > FIELD)
      return;
   V muzzle = add(eye(p), mul(look(p), .42f));
   int count = g->mp.prediction.shownShots + 1;
   effect(g, (Effect){muzzle, muzzle, FX_MUZZLE, shot_sound(gun, p->shots > count ? p->shots : count), 0});
   g->mp.prediction.kick = .15f;
   g->mp.prediction.feedbackCount++;
}

void reconcile(App *g, uint64_t ack, bool snap)
{
   Multiplayer *mp = &g->mp;
   Prediction *pr = &mp->prediction;
   Player *p = self(g);
   if (ack > pr->ack)
   {
      Sample *sample = &pr->history[ack % INPUT_HISTORY];
      if (sample->sequence == ack)
      {
         mp->ackMs += (g->sim->now - sample->sent) * (1000.0 * DT);
         mp->ackSamples++;
      }
      pr->ack = ack;
   }
   if (snap)
   {
      memset(pr->history, 0, sizeof pr->history);
      pr->error = ZERO;
      pr->shownShots = p->shots;
      pr->kick = 0;
      pr->cooldown = p->cool;
      return;
   }
   V predicted = replay(g).pos;
   pr->error = sub(p->pos, predicted);
   float correction = len(pr->error);
   if (correction > .8f || p->seat)
   {
      mp->snaps += correction > .8f;
      pr->error = ZERO;
   }
   else
      mp->maxCorrection = fmaxf(mp->maxCorrection, correction);
   // A missed local prediction can still be presented from the confirmed count.
   if (p->shots > pr->shownShots)
   {
      local_flash(g, p);
      pr->shownShots = p->shots;
      pr->cooldown = p->cool;
   }
   if (p->shots < pr->shownShots && g->sim->now - pr->predictedAt > 30)
      pr->shownShots = p->shots;
}

void client_tick(App *g, Cmd c)
{
   smooth_others(g);
   Player *p = self(g);
   Prediction *pr = &g->mp.prediction;
   if (!p->hp)
      return;
   Player predicted = replay(g);
   pr->error = mul(pr->error, .68f);
   p->pos = p->seat ? seat_pos(&g->sim->m.bike, p->seat - 1) : add(predicted.pos, pr->error);
   p->walk = predicted.walk;
   p->stamina = predicted.stamina;
   p->yaw = c.yaw;
   p->pitch = c.pitch;
   int gun = held(p)->type;
   bool firearm = gun >= PISTOL && gun <= FIELD && p->seat != 1 && !p->hold;
   pr->kick = fmaxf(0, pr->kick - DT);
   pr->cooldown = fmaxf(0, pr->cooldown - DT);
   bool trigger = (c.actions & DOWN) || (c.fire && item[gun].automatic);
   int pending = pr->shownShots - p->shots;
   bool firing = firearm && trigger && !pr->cooldown && !p->blocked && !c.slot &&
                 !(c.actions & (BASH | RELOAD | CANCEL | USE | DROP_WEAPON)) && (!p->load || gun >= BENELLI) &&
                 held(p)->ammo > pending;
   // Match the host's interruption of a shell insertion while the shot
   // is in flight. Inventory and the reload timer still come from the host.
   bool interrupt = gun >= BENELLI && (firing || (pending > 0 && pr->kick > 0));
   p->aim = firearm && c.ads && (!p->load || interrupt);
   if (firing)
   {
      local_flash(g, p);
      pr->shownShots++;
      pr->predictedAt = g->sim->now;
      pr->cooldown = item[gun].delay;
   }
   p->kick = pr->kick;
}
