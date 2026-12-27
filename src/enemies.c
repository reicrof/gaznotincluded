#include "grenville.h"

static bool smoke(App *g, V a, V b)
{
   V dir = unit(sub(b, a));
   for (int i = 0; i < FIELDS; i++)
   {
      Field *f = &g->sim->m.area[i];
      if (f->type != SMOKE)
         continue;
      V gap = sub(f->pos, a);
      if (len(sub(gap, mul(dir, clamp(dot(dir, gap), 0, len(sub(b, a)))))) < 4)
         return true;
   }
   return false;
}
typedef struct
{
   float reach, stop, speed, charge, recovery;
} Attack;
static const Attack attacks[] = {
    [WALK] = {1.14f, .84f, 1.6f, 0, .7f},
    [LASER] = {16, 10, 1.6f, .3f, 1.2f},
    [BOMB] = {1.5f, 1, 4.8f, .65f, 0},
    [HEAVY] = {2.2f, 1.6f, 1, .8f, 1.4f},
    [DRONE] = {10, 6, 2.4f, .55f, 1.5f}};
float windup(const Robot *r)
{
   return r->timer > 0 && attacks[r->kind].charge > 0 ? clamp(1 - r->timer / attacks[r->kind].charge, 0, 1) : 0;
}

static bool visible(App *g, Robot *r, Player *p)
{
   if (!clear(g, r->pos, p->pos) || smoke(g, r->pos, p->pos))
      return false;
   // A center ray can graze a door jamb while the outside of the
   // eight-centimetre beam clips it. Approach until the shot can land.
   if (r->kind == LASER)
   {
      V d = sub(p->pos, r->pos);
      if (len(d) <= attacks[LASER].reach)
         return sample(g, r->pos, unit(d), attacks[LASER].reach, .08f, HUMAN, -1).what == HUMAN;
   }
   return true;
}

// Prefer a clear shot over chasing a nearer survivor behind a wall. A small
// bias for the previous target prevents two crossing players causing jitter.
static int choose(App *g, Robot *r)
{
   float best = 1e6;
   int pick = -1;
   for (int i = 0; i < MAXP; i++)
   {
      Player *p = &g->sim->m.player[i];
      if (!p->in || !p->hp)
         continue;
      float range = len(sub(p->pos, r->pos));
      float score = range - (r->kind != WALK && r->target == i ? .6f : 0);
      if (r->kind != WALK && range <= attacks[r->kind].reach && visible(g, r, p))
         score -= 100;
      if (score < best)
      {
         best = score;
         pick = i;
      }
   }
   return pick;
}

static bool sees_survivor(App *g, Robot *r)
{
   V eyes = add(r->pos, up(.62f));
   for (int i = 0; i < MAXP; i++)
   {
      Player *p = g->sim->m.player + i;
      if (p->in && p->hp && clear(g, eyes, eye(p)) && !smoke(g, eyes, eye(p)))
         return true;
   }
   return false;
}

static void strike(App *g, Robot *r)
{
   bool bomb = r->kind == BOMB;
   V origin = r->pos;
   for (int i = 0; i < MAXP; i++)
   {
      Player *p = g->sim->m.player + i;
      V diff = sub(p->pos, origin);
      if (!p->in || !p->hp || len(diff) > (bomb ? 3 : 2.2f))
         continue;
      if (!bomb && dot(unit(flat(diff)), forward(r->yaw)) < .5f)
         continue;
      if (clear(g, origin, p->pos))
         damage_player(g, i, 2, origin);
   }
   if (bomb)
   {
      // One core, no player credit and only one explosion.
      damage_bot_at(g, r - g->sim->m.enemy, 99, -1, origin, ZERO);
      frag_impulse(g, origin);
   }
   else
   {
      V end = add(origin, mul(forward(r->yaw), 2.2f));
      Hit h = cast(g, origin, forward(r->yaw), 2.2f, 0, -1);
      if (h.what == PROP)
      {
         fw_body_t *b = body(g, g->sim->furn[h.index].id);
         fw_body_push(b, mul(forward(r->yaw), 2.25f * fw_body_mass(b)), h.point);
      }
      cue(g, h.what ? h.point : add(flat(end), up(.12f)), origin, FX_SPARK, S_SLAM);
   }
}

static void volley(App *g, Robot *r, V dir)
{
   bool drone = r->kind == DRONE;
   int dealt[MAXP] = {0};
   for (int t = 0; t < (drone ? 9 : 1); t++)
   {
      V shot = drone ? spread(dir, 10, (r - g->sim->m.enemy) * 359 + g->sim->m.ticks + t) : dir;
      Hit h = sample(g, r->pos, shot, drone ? 10 : 16, drone ? .012f : .08f, HUMAN, -1);
      fall_shot(g, r->pos, h.point);
      if (h.what == HUMAN)
         dealt[h.index]++;
      cue(g, r->pos, h.point, drone ? FX_TRACER : FX_LASER, t ? -1 : drone ? S_DRONE : S_LASER);
   }
   for (int i = 0; i < MAXP; i++)
      if (dealt[i])
         damage_player(g, i, dealt[i] > 2 ? 2 : dealt[i], r->pos);
   if (drone)
   {
      r->recoil = mul(dir, -1);
      r->waypoint = ZERO;
   }
}

// Return true only if pursuit already reported motion to the nav agent.
static bool think(App *g, Robot *r)
{
   const Attack *attack = attacks + r->kind;
   bool committed = r->kind == HEAVY || r->kind == BOMB;
   r->rest = fmaxf(0, r->rest - DT);
   r->flash = fmaxf(0, r->flash - DT);
   if (r->kind == DRONE && r->rest > 0)
   {
      if (r->rest >= 1.25f - .0001f && dot(r->recoil, r->recoil) > 0)
         kick_drone(g, r);
      return false;
   }
   if (r->timer > 0)
   {
      // The heavy locks its cone and the fuse commits even if the target
      // disconnects. Ranged units must track the original victim until firing.
      V dir = ZERO;
      if (!committed)
      {
         Player *p = g->sim->m.player + r->target;
         V d = sub(p->pos, r->pos);
         if (!p->in || !p->hp || len(d) > attack->reach || !visible(g, r, p))
         {
            r->timer = 0;
            return false;
         }
         dir = unit(d);
         r->yaw = atan2f(d.x, -d.z);
      }
      r->timer -= DT;
      if (r->timer > 1e-5f)
         return false;
      r->timer = 0;
      r->rest = attack->recovery;
      if (committed)
         strike(g, r);
      else
         volley(g, r, dir);
      return false;
   }
   if (r->kind == HEAVY && r->rest > 1.05f)
      return false;
   int who = choose(g, r);
   if (who < 0)
      return false;
   if (r->target != who)
   {
      r->navigating = false;
      r->waypoint = ZERO;
      r->retry = r->stalled = 0;
   }
   r->target = who;
   Player *p = g->sim->m.player + who;
   V delta = sub(p->pos, r->pos);
   float distance = len(delta);
   bool seen = visible(g, r, p);
   r->yaw = atan2f(delta.x, -delta.z);
   if (distance <= attack->reach && (seen || (r->kind == WALK && clear(g, r->pos, p->pos))) && r->rest <= 0)
   {
      if (r->kind == WALK)
      {
         cue(g, r->pos, r->pos, 0, S_SWIPE);
         damage_player(g, who, 1, r->pos);
         r->rest = attack->recovery;
      }
      else
      {
         r->timer = attack->charge;
         int id = r->kind == HEAVY ? S_SERVO : r->kind == BOMB ? S_FUSE :
                  r->kind == DRONE ? S_DRONE_CHARGE : S_LASER_CHARGE;
         cue(g, r->pos, r->pos, 0, id);
      }
      return false;
   }
   if (seen && distance < attack->stop)
      return false;
   V before = r->pos;
   pursue(g, r, p->pos, attack->speed * (r->kind == WALK && sees_survivor(g, r) ? 2 : 1));
   V travel = sub(r->pos, before);
   if (!seen && len(flat(travel)) > .001f)
      r->yaw = atan2f(travel.x, -travel.z);
   return true;
}

void enemies(App *g)
{
   paths(g);
   for (int i = 0; i < ENEMIES; i++)
   {
      Robot *r = &g->sim->m.enemy[i];
      if (!r->hp)
         continue;
      if (!think(g, r) && r->kind != DRONE)
         fw_nav_record_motion(bot_agent(g, i), ZERO, ZERO);
   }
}
