#include "grenville.h"

// Render between authoritative poses. Never interpolate identities, inventory,
// damage or other discrete state. A teleport must not sweep across the map.
static V blend(V a, V b, float t)
{
   return fw_net_lerp_position(a, b, t, 3);
}
static Pose blend_pose(Pose a, Pose b, float t)
{
   t = fw_net_pose_alpha(a.pos, b.pos, t, 3);
   if (t < 1)
      b.pos = fw_lerp(a.pos, b.pos, t);
   // Quantized quaternions need normalization even at the destination.
   fw_net_lerp_rotation(b.q, a.q, b.q, t);
   return b;
}

static Quad blend_bike(const Quad *a, Quad b, float t)
{
   t = fw_net_pose_alpha(a->pos, b.pos, t, 3);
   if (t < 1)
   {
      b.pos = fw_lerp(a->pos, b.pos, t);
      b.yaw = fw_net_lerp_angle(a->yaw, b.yaw, t);
      b.pitch = fw_net_lerp_angle(a->pitch, b.pitch, t);
      b.roll = fw_net_lerp_angle(a->roll, b.roll, t);
   }
   return b;
}

static GuestPose blend_actor(GuestPose a, GuestPose b, float t)
{
   t = fw_net_pose_alpha(a.pos, b.pos, t, 3);
   if (t < 1)
   {
      b.pos = fw_lerp(a.pos, b.pos, t);
      b.yaw = fw_net_lerp_angle(a.yaw, b.yaw, t);
      b.pitch = fw_net_lerp_angle(a.pitch, b.pitch, t);
   }
   return b;
}

// Snapshot admission has already replaced new identities and seats. Take
// the previous fixed pose here so a reused slot never blends from its owner.
static void remember_poses(App *g)
{
   const Match *m = &g->sim->m;
   GuestFrame *frame = &g->mp.previous;
   for (int i = 0; i < MAXP; ++i)
      frame->player[i] = (GuestPose){m->player[i].pos, m->player[i].yaw, m->player[i].pitch};
   for (int i = 0; i < ENEMIES; ++i)
      frame->enemy[i] = (GuestPose){m->enemy[i].pos, m->enemy[i].yaw, 0};
   frame->bike = m->bike;
   memcpy(frame->prop, m->prop, sizeof frame->prop);
   for (int i = 0; i < DROPS; ++i)
      frame->loot[i] = m->loot[i].pos;
   frame->valid = true;
}

static bool interpolate(const App *g)
{
   return g->guest && g->connected && playing(g) && g->mp.previous.valid;
}

Quad display_bike(const App *g, float alpha)
{
   Quad q = g->sim->m.bike;
   return interpolate(g) ? blend_bike(&g->mp.previous.bike, q, alpha) : q;
}

Pose display_prop(const App *g, int slot, float alpha)
{
   Pose p = g->sim->m.prop[slot];
   return interpolate(g) ? blend_pose(g->mp.previous.prop[slot], p, alpha) : p;
}

V display_drop(const App *g, int slot, float alpha)
{
   V pos = g->sim->m.loot[slot].pos;
   return interpolate(g) ? blend(g->mp.previous.loot[slot], pos, alpha) : pos;
}

static float load_duration(int id)
{
   return id == APPLE ? 2 : item[id].reload;
}

void guest_actions_tick(App *g, bool sameRun)
{
   for (int i = 0; i < MAXP; ++i)
   {
      Player *p = &g->sim->m.player[i];
      GuestActions *a = &g->mp.actions[i];
      int id = held(p)->type;
      if (!sameRun || !p->hp || a->generation != p->generation || a->slot != p->sel || a->item != id)
         *a = (GuestActions){.generation = p->generation, .slot = p->sel, .item = id};
      if (!p->hp)
         continue;
      bool shell = id >= BENELLI && id <= FIELD;
      float load = shell && p->aim ? 0 : p->load;
      bool nextShell = fw_net_animation_timer(&a->reload, load, load_duration(id), FW_NET_TIMER_REMAINING);
      a->feeding = shell && load > 0 && (a->feeding || nextShell);
      fw_net_animation_timer(&a->swipe, p->swipe, .32f, FW_NET_TIMER_REMAINING);
      fw_net_animation_timer(&a->charge, p->charge, .7f, FW_NET_TIMER_ELAPSED);
      fw_net_animation_timer(&a->toss, p->throwTime, .7f, FW_NET_TIMER_ELAPSED);
      fw_net_animation_timer(&a->flash, p->flash, .65f, FW_NET_TIMER_REMAINING);
      if (i != g->sim->me)
         fw_net_animation_timer(&a->recoil, p->kick, .15f, FW_NET_TIMER_REMAINING);
   }
   const Match *m = &g->sim->m;
   for (int i = 0; i < ENEMIES; ++i)
   {
      const Robot *r = &m->enemy[i];
      GuestRobotActions *a = &g->mp.robots[i];
      if (!sameRun || !r->hp || a->wave != m->wave || a->kind != r->kind)
         *a = (GuestRobotActions){.wave = m->wave, .kind = r->kind};
      if (!r->hp)
         continue;
      fw_net_animation_timer(&a->attack, r->timer, attacks[r->kind].charge, FW_NET_TIMER_REMAINING);
      fw_net_animation_timer(&a->recovery, r->rest, attacks[r->kind].recovery, FW_NET_TIMER_REMAINING);
      fw_net_animation_timer(&a->flash, r->flash, .12f, FW_NET_TIMER_REMAINING);
   }
}

Robot display_robot(const App *g, int slot, float alpha)
{
   Robot r = g->sim->m.enemy[slot];
   if (interpolate(g))
   {
      GuestPose shown = blend_actor(g->mp.previous.enemy[slot], (GuestPose){r.pos, r.yaw, 0}, alpha);
      r.pos = shown.pos;
      r.yaw = shown.yaw;
      const GuestRobotActions *a = &g->mp.robots[slot];
      if (a->attack.active && r.timer > 0)
         r.timer = fw_net_animation_seconds(&a->attack, alpha);
      if (a->recovery.active && r.rest > 0)
         r.rest = fw_net_animation_seconds(&a->recovery, alpha);
      if (a->flash.active && r.flash > 0)
         r.flash = fw_net_animation_seconds(&a->flash, alpha);
   }
   return r;
}

Player display_player(const App *g, int slot, float alpha)
{
   Player p = g->sim->m.player[slot];
   if (!g->guest || !g->connected || !playing(g) || !p.hp)
      return p;
   if (g->mp.previous.valid)
   {
      GuestPose prev = g->mp.previous.player[slot];
      if (slot == g->sim->me)
         p.pos = fw_net_lerp_position(prev.pos, p.pos, alpha, .8f);
      else
      {
         GuestPose shown = blend_actor(prev, (GuestPose){p.pos, p.yaw, p.pitch}, alpha);
         p.pos = shown.pos;
         p.yaw = shown.yaw;
         p.pitch = shown.pitch;
      }
      if (p.seat)
      {
         Quad bike = display_bike(g, alpha);
         p.pos = seat_pos(&bike, p.seat - 1);
      }
   }
   const GuestActions *a = &g->mp.actions[slot];
   if (a->generation != p.generation || a->slot != p.sel || a->item != held(&p)->type)
      return p;
   if (a->reload.active && p.load)
      p.load = fw_net_animation_seconds(&a->reload, alpha);
   if (a->swipe.active && p.swipe)
      p.swipe = fw_net_animation_seconds(&a->swipe, alpha);
   if (a->charge.active && p.charge)
      p.charge = fw_net_animation_seconds(&a->charge, alpha);
   if (a->toss.active && p.throwTime)
      p.throwTime = fw_net_animation_seconds(&a->toss, alpha);
   if (a->flash.active && p.flash)
      p.flash = fw_net_animation_seconds(&a->flash, alpha);
   if (a->recoil.active && p.kick)
      p.kick = fw_net_animation_seconds(&a->recoil, alpha);
   return p;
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
         if (i == g->sim->me || !a->in)
            continue;
         GuestPose next = blend_actor(mp->previous.player[i], (GuestPose){b->pos, b->yaw, b->pitch}, t);
         a->pos = next.pos;
         a->yaw = next.yaw;
         a->pitch = next.pitch;
      }
      for (int i = 0; i < ENEMIES; i++)
      {
         Robot *a = &g->sim->m.enemy[i], *b = &mp->target.enemy[i];
         if (!a->hp)
            continue;
         GuestPose next = blend_actor(mp->previous.enemy[i], (GuestPose){b->pos, b->yaw, 0}, t);
         a->pos = next.pos;
         a->yaw = next.yaw;
      }
      g->sim->m.bike = blend_bike(&g->sim->m.bike, mp->target.bike, t);
   }
   if (mp->propBlend)
   {
      float t = 1.f / mp->propBlend--;
      for (int i = 0; i < PROPS; i++)
         g->sim->m.prop[i] = blend_pose(g->sim->m.prop[i], mp->target.prop[i], t);
   }
}

// The solver can settle a capsule slightly inside a wall. The snapshot
// rounds to centimetres. Stop inward travel at contact but allow backing out.
static float clip_step(float distance, float gap, float step)
{
   // Bounds relative to the capsule avoid subtracting nearly equal world coordinates.
   return fw_net_predict_axis(0, step, distance > 0 ? -gap : -INFINITY, distance < 0 ? gap : INFINITY);
}

// The host alone solves rigid bodies and ramps. Clip short speculative strides
// against the static lodge, allowing the player to slide along a wall.
static void stride(App *g, V *p, V step)
{
   for (int i = 0; i < g->sim->lodge.ns; i++)
   {
      Wall w = g->sim->lodge.solid[i];
      V d = sub(*p, w.p);
      if (w.tilt || fabsf(d.y) >= .84f + w.sz.y * .5f)
         continue;
      float x = .32f + w.sz.x * .5f, z = .32f + w.sz.z * .5f;
      // When already overlapping, only block the nearest face so that
      // motion parallel to the wall stays free.
      float dx = fabsf(d.x) - x, dz = fabsf(d.z) - z;
      if (dz < 0 && dx >= dz)
         step.x = clip_step(d.x, dx, step.x);
      if (fabsf(d.x + step.x) < x && (dz >= 0 || dz > dx))
         step.z = clip_step(d.z, dz, step.z);
   }
   *p = add(*p, step);
}

// Replay only unacknowledged commands from the latest authoritative pose.
// Cap speculation at 300 ms so a stalled connection cannot walk across the map.
static fw_net_prediction_window_t pending_inputs(const Multiplayer *mp)
{
   return fw_net_prediction_window(mp->prediction.ack, mp->seq, INPUT_HISTORY, FW_TICKS_MS(300));
}

static Player replay(App *g, fw_net_prediction_window_t window)
{
   Multiplayer *mp = &g->mp;
   Prediction *pr = &mp->prediction;
   Player p = mp->target.player[g->sim->me];
   if (!p.hp || p.seat)
      return p;
   bool grounded = pr->grounded;
   float vy = pr->vertical;
   // A resting capsule can sit below its nominal half-height. The fallback
   // floor limits speculative falls without lifting the server pose.
   const float floorY = .9f;
   if (!window.valid)
   {
      // Wait for a usable baseline once the ring has overwritten that path.
      p.pos = sub(self(g)->pos, pr->error);
      return p;
   }
   for (unsigned i = 0; i < window.count; ++i)
   {
      uint64_t n = window.first + i;
      const Sample *s = &pr->history[n % INPUT_HISTORY];
      if (s->sequence != n)
         break;
      V speed = mul(walk_velocity(&p, &s->cmd), ground_speed(g->sim, p.pos));
      p.jump = fmaxf(0, p.jump - DT);
      if ((s->cmd.actions & JUMP) && grounded && !p.jump)
      {
         grounded = false;
         vy = 6;
         p.jump = .25f;
      }
      if (!grounded)
         speed.y = (vy -= 18 * DT);
      V step = mul(speed, DT);
      step.y = fw_net_predict_axis(p.pos.y, step.y, floorY, INFINITY) - p.pos.y;
      stride(g, &p.pos, step);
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
   // The first snapshot after a long outage may not acknowledge enough
   // history to rebuild a complete path. Resume at that authoritative pose.
   fw_net_prediction_window_t window = pending_inputs(mp);
   if (!snap && !window.valid)
   {
      p->pos = mp->target.player[g->sim->me].pos;
      snap = true;
   }
   if (snap)
   {
      memset(pr->history, 0, sizeof pr->history);
      pr->ack = mp->seq;  // A respawn or seat change retires every previous input.
      pr->error = ZERO;
      pr->shownShots = p->shots;
      pr->kick = 0;
      pr->cooldown = p->cool;
      return;
   }
   V predicted = replay(g, window).pos;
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
   remember_poses(g);
   smooth_others(g);
   Player *p = self(g);
   Prediction *pr = &g->mp.prediction;
   if (!p->hp)
      return;
   Player predicted = replay(g, pending_inputs(&g->mp));
   // Acknowledgments can advance by a different number of ticks than
   // the simulation. Ease small horizontal corrections while walking.
   V drift = flat(pr->error);
   float decay = predicted.walk && dot(drift, drift) < .15f * .15f ? .92f : .68f;
   pr->error = add(mul(drift, decay), up(pr->error.y * .68f));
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
