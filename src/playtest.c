#include "grenville.h"

// This driver may read the replicated game and submit inputs. It must never
// edit the roster, clock, inventory, AI, economy, or any other match state.
static void look_at(App *g, V destination)
{
   V d = unit(sub(destination, eye(self(g))));
   g->sim->yaw = atan2f(d.x, -d.z);
   g->sim->pitch = asinf(clamp(d.y, -.997f, .997f));
}
static bool walk_to(App *g, V destination)
{
   V d = flat(sub(destination, self(g)->pos));
   bool moving = len(d) >= .12f;
   fw_game_set_button(g->game, MOVE_AHEAD, moving);
   if (!moving)
      return true;
   g->sim->yaw = atan2f(d.x, -d.z);
   g->sim->pitch = 0;
   return false;
}

static void restore(App *g)
{
   const V route[] = {
       {0, 0, -1},
       {0, 0, -12.9},
       {1.8, 0, -12.9},
       {0, 0, -12.9},
       {0, 0, -19},
       {3, 0, -21.2},
       {0, 0, -19},
       {0, 0, -1},
       {-1.8, 0, 2}};
   int i = g->trial.step;
   if (i >= COUNT(route) || !walk_to(g, route[i]))
      return;
   if (i == 2 || i == 5)
   {
      int level = i == 2 ? 1 : 2;
      if (g->sim->m.power <= level)
      {
         look_at(g, g->map->controls[i == 2 ? CONTROL_BREAKER : CONTROL_GENERATOR]);
         if (g->sim->m.power == level)
            fw_game_tap(g->game, INTERACT);
         return;
      }
   }
   g->trial.step++;
}

static void resupply(App *g)
{
   Player *p = self(g);
   const Match *m = &g->sim->m;
   unsigned elapsed = m->ticks - g->trial.since;
   // Try one reachable core in the central hall. Leave time to return
   // to the counter even if the way out is obstructed.
   if (g->trial.step == 0)
   {
      const Drop *pick = NULL;
      float best = 22;
      for (int i = 0; i < DROPS; i++)
      {
         const Drop *d = &m->loot[i];
         if (d->gear.type != CORE || d->pos.y > .4f || fabsf(d->pos.x) > 2.5f)
            continue;
         float dist = len(sub(d->pos, p->pos));
         if (dist < best && clear(g, eye(p), d->pos))
         {
            best = dist;
            pick = d;
         }
      }
      if (elapsed < 900 && pick && held(p)->type != CORE)
      {
         if (len(flat(sub(pick->pos, p->pos))) > .85f)
            walk_to(g, pick->pos);
         else
         {
            fw_game_release(g->game, MOVE_AHEAD);
            look_at(g, pick->pos);
            fw_game_tap(g->game, INTERACT);
         }
         return;
      }
      g->trial.step++;
   }
   if (g->trial.step == 1 && walk_to(g, v(0, 0, -1)))
      g->trial.step++;
   if (g->trial.step == 2 && walk_to(g, v(3.45, 0, -1)))
      g->trial.step++;
   if (g->trial.step == 3)
   {
      look_at(g, g->map->controls[CONTROL_STORE]);
      if (held(p)->type == CORE && elapsed < 1600)
      {
         fw_game_set_button(g->game, TOSS, p->throwTime < .4f);
         return;
      }
      fw_game_release(g->game, TOSS);
      if (p->sel)
         fw_game_tap(g->game, SLOT_ONE);
      if (p->action != ACT_SHOP && elapsed < 1800)
         return;
      if (m->balance >= item[AMMO].price && reserve(p, &p->gear[0]) <= 14 && p->action == ACT_SHOP)
         g->input.local.buy = AMMO;
      g->trial.step++;
      return;
   }
   if (g->trial.step == 4 && walk_to(g, v(-1.8, 0, 2)))
      g->trial.step++;
   if (g->trial.step >= 5 && !p->load && reload_pocket(p, held(p)) >= 0)
      fw_game_tap(g->game, RELOAD_GUN);
}

static void defend(App *g)
{
   Player *p = self(g);
   if (p->sel)
   {
      fw_game_tap(g->game, SLOT_ONE);
      return;
   }
   if (!held(p)->ammo && !p->load && reserve(p, held(p)))
   {
      fw_game_tap(g->game, RELOAD_GUN);
      return;
   }
   if (p->load || p->cool > 0)
      return;
   float best = 26;
   V target = ZERO;
   for (int i = 0; i < ENEMIES; i++)
   {
      const Robot *r = g->sim->m.enemy + i;
      if (!r->hp)
         continue;
      V head = add(r->pos, up(botHeight(r->kind) * .35f));
      float distance = len(sub(head, eye(p)));
      if (distance >= best || !sightline(g, eye(p), head))
         continue;
      best = distance;
      target = head;
   }
   fw_game_set_button(g->game, AIM_GUN, best < 26);
   if (best < 26)
   {
      look_at(g, target);
      if (held(p)->ammo && g->sim->now % 6 == 0)
         fw_game_tap(g->game, FIRE_GUN);
      else if (!held(p)->ammo && best < 1.55f)
         fw_game_tap(g->game, STRIKE);
   }
}

void playtest(App *g)
{
   const Match *m = &g->sim->m;
   Player *p = self(g);
   if (g->sim->now > 54000 || (m->phase == WAVE && m->ticks - g->trial.since > 9000) || m->debug || m->bots ||
       m->invulnerable)
   {
      fprintf(stderr, "Playtest stalled or assisted on wave %d at tick %u\n", m->wave, m->ticks);
      for (int i = 0; i < ENEMIES; i++)
         if (m->enemy[i].hp)
         {
            const Robot *r = m->enemy + i;
            fprintf(stderr, "Remaining %d at %.2f %.2f %.2f\n", r->kind, r->pos.x, r->pos.y, r->pos.z);
         }
      fw_game_exit(g->game, 8);
      return;
   }
   if (m->phase == LOBBY)
   {
      if (g->guest)
      {
         if (g->connected && !p->ready && !g->readyRun)
         {
            g->input.local.actions |= READY;
            g->readyRun = 1;
         }
      }
      else
      {
         int ready = 0;
         for (int i = 1; i < MAXP; i++)
            ready += m->player[i].in && m->player[i].ready;
         if (!g->net || ready == g->opts.clients)
            g->input.local.actions |= GO;
      }
      return;
   }
   if (g->trial.phase != m->phase)
   {
      fw_game_release(g->game, MOVE_AHEAD);
      fw_game_release(g->game, AIM_GUN);
      fw_game_release(g->game, TOSS);
      unsigned duration = m->ticks - g->trial.since;
      if (!g->guest)
      {
         if (g->trial.phase == BREAK || g->trial.phase == PREP)
         {
            printf("%s complete after %u ticks\n", g->trial.phase == PREP ? "Preparation" : "Intermission", duration);
            if (duration != 3600)
            {
               fw_game_exit(g->game, 7);
               return;
            }
         }
         printf(
             "%s wave %d at %.1fs, HP %.1f, ammo %d+%d, power %d, cores %d, deposited %d, refills bought %d\n",
             ((const char *[]){"Lobby", "Preparing", "Defending", "After", "Won", "Lost", "Ended"})[m->phase],
             m->wave,
             m->ticks * DT,
             p->hp,
             p->gear[0].ammo,
             reserve(p, &p->gear[0]),
             m->power,
             m->balance,
             m->deposits,
             m->purchases);
      }
      g->trial.phase = m->phase;
      g->trial.since = m->ticks;
      g->trial.step = 0;
   }
   if (m->phase >= WIN)
   {
      if (!g->testStart)
      {
         int shots = 0, hits = 0, kills = 0;
         for (int i = 0; i < MAXP; i++)
         {
            shots += m->player[i].shots;
            hits += m->player[i].hits;
            kills += m->player[i].kills;
         }
         printf(
             "Result %s wave=%d players=%d kills=%d hits=%d shots=%d balance=%d\n",
             m->phase == WIN ? "victory" : "defeat",
             m->wave,
             m->count,
             kills,
             hits,
             shots,
             m->balance);
         g->testStart = g->sim->now;
      }
      if (g->guest || !g->net || g->sim->now - g->testStart >= 90)
         fw_game_exit(g->game, m->phase == WIN && m->wave == 5 ? 0 : 1);
      return;
   }
   if (!p->hp)
      return;
   if (m->phase == WAVE)
      defend(g);
   else if (!g->guest && m->phase == PREP)
      restore(g);
   else if (!g->guest)
      resupply(g);
   else if (!p->load && reload_pocket(p, held(p)) >= 0)
      fw_game_tap(g->game, RELOAD_GUN);
}
