#include "grenville.h"
void damage_player(App *g, int i, int dmg, V from)
{
   Player *p = &g->m.player[i];
   if (!p->in || !p->hp || p->shield > 0 || g->m.invulnerable)
      return;
   p->hp = fmaxf(0, p->hp - dmg);
   p->shield = 1;
   p->flash = .65;
   V dir = sub(from, p->pos);
   p->hitDir = atan2f(dir.x, -dir.z);
   if (!p->hp)
   {
      p->hold = p->load = p->charge = 0;
      if (p->seat)
         g->m.bike.seats[p->seat - 1] = 0;
      p->seat = 0;
      fw_entity_teleport(g->reg, g->pawn[i], v(-48 + i, -5, 0), &ZERO);
   }
   cue(g, p->pos, p->pos, 3, 6);
}
void damage_bot(App *g, int i, int dmg, int owner)
{
   Robot *r = &g->m.enemy[i];
   if (r->hp <= 0)
      return;
   r->hp = fmaxf(0, r->hp - dmg);
   r->flash = .12;
   if (!r->hp)
   {
      if (owner >= 0)
         g->m.player[owner].kills++;
      drop_item(g, equip(CORE), r->pos, up(2.7), -1, false);
      cue(g, r->pos, r->pos, 4, 5);
   }
}
static Hit sample(App *g, V o, V d, float range, float width, int target, int ignore)
{
   V a = unit(cross(d, v(0, 1, 0))), b = cross(a, d);
   Hit best = cast(g, o, d, range, target, ignore);
   for (int j = 0; j < 8 && width > 0; j++)
   {
      float t = j * PI / 4;
      V p = add(o, mul(add(mul(a, cosf(t)), mul(b, sinf(t))), width));
      Hit h = cast(g, p, d, range, target, ignore);
      if (h.what && (!best.what || h.dist < best.dist))
         best = h;
   }
   return best;
}
static V spread(V d, float angle, unsigned seed)
{
   V x = unit(cross(d, v(0, 1, 0))), y = cross(x, d);
   float t = noise(seed) * 6.283f;
   return unit(add(d, mul(add(mul(x, cosf(t)), mul(y, sinf(t))), tanf(angle * PI / 180) * sqrtf(noise(seed + 172)))));
}
static bool impact(App *g, Hit h, int owner, int gun, int melee)
{
   if (!h.what)
      return false;
   if (h.what == PROP)
   {
      fw_body_t *b = body(g, g->furn[h.index].id);
      fw_body_push(b, mul(look(&g->m.player[owner]), fw_body_mass(b) * (melee ? 1.65f : .58f)), h.point);
   }
   if (h.what == BOT)
   {
      damage_bot(g, h.index, melee ? melee : h.part ? item[gun].head : item[gun].body, owner);
      cue(g, h.point, h.point, 2, 5);
   }
   else
      cue(g, h.point, h.point, 2, -1);
   return h.what == BOT;
}
bool drop_item(App *g, Gear gear, V pos, V vel, int owner, bool armed)
{
   int pick = -1, oldest = -1, active = 0;
   for (int i = 0; i < DROPS; i++)
   {
      Drop *d = &g->m.loot[i];
      if (!d->gear.type && pick < 0)
         pick = i;
      if (d->armed)
         active++;
      if (d->gear.type == CORE && (oldest < 0 || d->born < g->m.loot[oldest].born))
         oldest = i;
   }
   if (armed && active >= 64)
      return false;
   if (pick < 0 && gear.type == CORE && owner < 0)
      pick = oldest;
   if (pick >= 0)
   {
      g->m.loot[pick] = (Drop){
          .born = g->m.ticks,
          .pos = pos,
          .vel = vel,
          .gear = gear,
          .timer = gear.type == SMOKE ? 2 : 2.5,
          .armed = armed,
          .owner = owner < 0 ? 255 : owner,
          .thrown = owner >= 0};
      return true;
   }
   return false;
}
static void blast(App *g, Drop *d)
{
   int t = d->gear.type;
   V c = d->pos;
   if (t == FRAG)
   {
      for (int j = 0; j < ENEMIES; j++)
      {
         Robot *r = &g->m.enemy[j];
         if (r->hp && len(sub(c, r->pos)) < 4 && clear(g, c, r->pos))
            damage_bot(g, j, 3, d->owner);
      }
      for (int i = 0; i < PROPS; i++)
      {
         V delta = sub(g->m.prop[i].pos, c);
         if (len(delta) < 4 && cast(g, c, unit(delta), len(delta), 0, -1).what != MAP)
            fw_body_push(body(g, g->furn[i].id), mul(unit(delta), 9), g->m.prop[i].pos);
      }
   }
   else
      for (int i = 0; i < FIELDS; i++)
         if (!g->m.area[i].type)
         {
            g->m.area[i] = (Field){c, t == SMOKE ? 10 : 8, t, d->owner};
            break;
         }
   cue(g, c, c, 4, t == SMOKE ? 7 : 4);
   *d = (Drop){0};
}
void projectiles(App *g)
{
   for (int i = 0; i < BULLETS; i++)
   {
      Round *r = &g->round[i];
      if (r->left <= 0)
         continue;
      float ds = fminf(r->left, item[r->gun].speed * DT);
      Hit hit = sample(g, r->pos, r->dir, ds, .012f, BOT, -1);
      if (hit.what)
      {
         if (impact(g, hit, r->owner, r->gun, 0))
            g->m.player[r->owner].hits++;
         r->left = 0;
      }
      else
         r->left -= ds;
      r->pos = hit.point;
   }
   for (int i = 0; i < DROPS; i++)
   {
      Drop *d = &g->m.loot[i];
      if (!d->gear.type)
         continue;
      V c = d->pos;
      d->vel.y -= 9.81f * DT;
      V delta = mul(d->vel, DT);
      float ds = len(delta);
      Hit h = cast(g, c, unit(delta), ds + .085f, 0, -1);
      if (h.what)
      {
         if (d->armed && d->gear.type == FIRE)
         {
            blast(g, d);
            continue;
         }
         if (fabsf(d->vel.y) > 1.5)
            d->vel.y *= -.32f;
         else
            d->vel.y = 0;
         d->vel.x *= -.26;
         d->vel.z *= -.26;
      }
      else
         d->pos = add(c, delta);
      if (d->pos.y < -.2)
      {
         d->pos.y = .18;
         d->vel = ZERO;
      }
      if (d->gear.type == CORE && d->thrown && d->pos.x < STORE.x && len(sub(STORE, d->pos)) < 1.55f &&
          clear(g, d->pos, v(4.735, 1.3, -1)))
      {
         g->m.balance++;
         cue(g, STORE, STORE, 2, 11);
         *d = (Drop){0};
         continue;
      }
      if (d->armed && (d->timer -= DT) <= 0)
         blast(g, d);
   }
   bool burned[ENEMIES] = {0};
   for (int i = 0; i < FIELDS; i++)
   {
      Field *f = &g->m.area[i];
      if (!f->type)
         continue;
      if ((f->time -= DT) <= 0)
      {
         f->type = 0;
         continue;
      }
      if (f->type == FIRE && g->m.ticks % 60 == 0)
         for (int j = 0; j < ENEMIES; j++)
         {
            Robot *r = &g->m.enemy[j];
            if (!burned[j] && r->hp && len(sub(r->pos, f->pos)) <= 2.5f && clear(g, f->pos, r->pos))
            {
               damage_bot(g, j, 1, f->owner);
               burned[j] = true;
            }
         }
   }
}
void weapons(App *g, int i)
{
   Player *p = &g->m.player[i];
   Cmd *c = &g->cmd[i];
   Gear *w = held(p);
   int gun = w->type;
   const Spec *s = &item[gun];
   V o = eye(p), d = look(p);
   if (p->seat == 1)
   {
      p->aim = p->load = p->charge = 0;
      return;
   }
   if (p->load > 0 && (p->load -= DT) <= 0)
   {
      p->load = 0;
      if (gun == APPLE)
      {
         p->hp = fminf(maxhp(p), p->hp + maxhp(p) * .25f);
         *w = (Gear){0};
      }
      else
         reload_done(p, w);
   }
   if (!p->load && (c->actions & RELOAD) && reload_pocket(p, w) >= 0)
   {
      p->load = s->reload;
      cue(g, o, o, 0, 3);
   }
   p->aim = c->ads && gun > 0 && gun < AXE && !p->load;
   if (p->hold || p->cool > 0)
      return;
   if (p->blocked && !(c->actions & BASH))
      return;
   bool down = c->actions & DOWN, bash = c->actions & BASH;
   if (gun == AXE && !bash)
   {
      if (c->fire || down)
         p->charge += DT;
      if (!(c->actions & UP) || !p->charge)
         return;
   }
   if (!bash && gun != AXE && !(down || (c->fire && s->automatic)))
      return;
   if (bash || gun == AXE || !gun)
   {
      bool axe = gun == AXE && !bash, heavy = axe && p->charge >= .7f;
      p->swipe = .32;
      p->cool = heavy ? 1.2f : axe ? .85f : .55f;
      p->charge = p->load = p->aim = 0;
      Hit best = sample(g, o, d, axe ? 2.1 : 1.6, .22, BOT, -1);
      if (axe)
         for (int k = -3; k <= 3; k++)
         {
            V arc = unit(add(d, mul(heavy ? up(1) : right(p->yaw), k * .105)));
            Hit h = cast(g, o, arc, 2.1, BOT, -1);
            if (h.what && (!best.what || h.dist < best.dist))
               best = h;
         }
      impact(g, best, i, gun, axe ? heavy ? 3 : 2 : 1);
      cue(g, o, o, 0, 6);
      return;
   }
   if (gun == APPLE)
   {
      if (!p->load && p->hp < maxhp(p))
         p->load = 2;
      return;
   }
   if (gun >= FRAG && gun <= FIRE)
   {
      Gear one = equip(gun);
      if (clear(g, o, add(o, mul(d, .42))) && drop_item(g, one, add(o, mul(d, .35)), add(mul(d, 12), up(2)), i, true))
      {
         if (!--w->n)
            *w = (Gear){0};
         p->cool = .7;
      }
      return;
   }
   if (gun > FIELD || !w->ammo || (p->load > 0 && gun < BENELLI))
      return;
   p->load = 0;
   p->cool = s->delay;
   p->kick = .15;
   w->ammo--;
   p->shots++;
   V muzzle = add(add(o, mul(d, .42)), add(mul(right(p->yaw), p->aim ? 0 : .105f), up(-.1)));
   V reach = sub(muzzle, o);
   Hit close = sample(g, o, unit(reach), len(reach), .025f, BOT, -1);
   Effect flash = {muzzle, muzzle, 5, gun <= SNUB ? 0 : gun >= BENELLI ? 2 : 1, 0};
   effect(g, flash);
   emit(g, flash, i); // The firing guest plays this locally and reconciles the shot count.
   if (close.what)
   {
      if (impact(g, close, i, gun, 0))
         p->hits++;
      return;
   }
   Hit focus = cast(g, o, d, s->range, BOT, -1);
   V aim = unit(sub(focus.point, muzzle));
   Hit hits[9];
   bool scored = false;
   for (int j = 0; j < s->pellets; j++)
   {
      V dir = spread(aim, p->aim ? s->aim : s->spread, 1237 * g->m.ticks + i * 31 + j);
      Hit h = cast(g, muzzle, dir, s->range, BOT, -1);
      if (s->speed)
      {
         for (int k = 0; k < BULLETS; k++)
            if (g->round[k].left <= 0)
            {
               g->round[k] = (Round){muzzle, dir, s->range, gun, i};
               break;
            }
      }
      else
         hits[j] = sample(g, muzzle, dir, s->range, .016, BOT, -1);
      if (j == 0)
         cue(g, muzzle, h.point, 1, -1);
   }
   if (!s->speed)
      for (int j = 0; j < s->pellets; j++)
         scored |= impact(g, hits[j], i, gun, 0);
   p->hits += scored;
}
static bool smoke(App *g, V a, V b)
{
   V dir = unit(sub(b, a));
   for (int i = 0; i < FIELDS; i++)
   {
      Field *f = &g->m.area[i];
      if (f->type != SMOKE)
         continue;
      V gap = sub(f->pos, a);
      if (len(sub(gap, mul(dir, clamp(dot(dir, gap), 0, len(sub(b, a)))))) < 4)
         return true;
   }
   return false;
}
void enemies(App *g)
{
   paths(g);
   for (int j = 0; j < ENEMIES; j++)
   {
      Robot *r = &g->m.enemy[j];
      if (!r->hp)
         continue;
      int k = r->kind;
      float best = 1e6;
      int who = -1;
      for (int i = 0; i < MAXP; i++)
      {
         Player *p = &g->m.player[i];
         float dd = len(sub(p->pos, r->pos));
         if (p->in && p->hp && dd < best)
         {
            best = dd;
            who = i;
         }
      }
      if (who < 0)
         return;
      Player *p = &g->m.player[who];
      V a = r->pos, b = p->pos;
      V delta = sub(b, a), dir = unit(delta);
      bool visible = clear(g, a, b);
      bool seen = visible && !smoke(g, a, b);
      r->rest -= DT;
      r->flash -= DT;
      if (r->timer > 0 && k != BOMB && k != HEAVY && (!seen || who != r->target))
         r->timer = 0;
      if (k != HEAVY || r->timer <= 0)
         r->yaw = atan2f(delta.x, -delta.z);
      if (r->timer > 0)
      {
         if ((r->timer -= DT) > 0)
            continue;
         if (k == BOMB || k == HEAVY)
         {
            for (int i = 0; i < MAXP; i++)
            {
               V diff = sub(g->m.player[i].pos, a);
               if (len(diff) < (k == BOMB ? 3 : 2.2f) && clear(g, a, add(a, diff)) &&
                   (k == BOMB || dot(unit(flat(diff)), forward(r->yaw)) >= .5))
                  damage_player(g, i, 2, a);
            }
            if (k == BOMB)
            {
               damage_bot(g, j, 99, -1);
               cue(g, a, a, 4, 4);
            }
            else
               r->rest = 1.4;
         }
         else
         {
            int dealt[MAXP] = {0};
            for (int t = 0; t < (k == DRONE ? 9 : 1); t++)
            {
               Hit h = sample(
                   g,
                   a,
                   spread(dir, k == DRONE ? 10 : 0, j * 359 + g->m.ticks + t),
                   k == DRONE ? 10 : 16,
                   k == DRONE ? .012 : .08,
                   HUMAN,
                   -1);
               if (h.what == HUMAN)
                  dealt[h.index]++;
               cue(g, a, h.point, k == LASER ? 6 : 1, t ? -1 : k == LASER ? 1 : 2);
            }
            for (int i = 0; i < MAXP; i++)
               if (dealt[i])
                  damage_player(g, i, fminf(2, dealt[i]), a);
            if (k == DRONE)
            {
               Hit stop = cast(g, a, mul(dir, -1), 12.5, 0, -1);
               r->pos = sub(a, mul(dir, fmaxf(0, stop.dist - .4)));
               r->pos.y = clamp(r->pos.y, 1.65, 2.57);
            }
            r->rest = k == DRONE ? 1.5 : 1.2;
         }
         continue;
      }
      float reach = ((float[]){1.14, 16, 1.5, 2.2, 10})[k];
      if (best <= reach && (seen || (k == WALK && visible)) && r->rest <= 0)
      {
         if (k == WALK)
         {
            damage_player(g, who, 1, a);
            r->rest = .7;
         }
         else
         {
            r->timer = ((float[]){0, .3, .65, .8, .55})[k];
            r->target = who;
         }
         continue;
      }
      if (seen && best < ((float[]){.84, 10, 1, 1.6, 6})[k])
         continue;
      V next;
      if (k == DRONE)
      {
         next = v(b.x, 1.65, b.z);
         if (!clear(g, a, next) || r->waypoint.y)
            next = flight(g, r, b);
      }
      else
      {
         bool pass = seen && clear(g, add(flat(a), up(.39)), add(flat(b), up(.39)));
         next = pass ? b : way(g, r, b);
      }
      V wish = unit(k == DRONE ? sub(next, a) : flat(sub(next, a)));
      for (int i = 0; i < ENEMIES; i++)
         if (i != j && g->m.enemy[i].hp)
         {
            V diff = flat(sub(a, g->m.enemy[i].pos));
            if (len(diff) < .92)
               wish = add(wish, mul(unit(diff), .9f));
         }
      float speed = k == HEAVY ? 1 : k == BOMB ? 4.8 : k == DRONE ? 2.4 : k == LASER ? 1.6 : seen ? 3.2 : 1.6;
      float radius = k == HEAVY ? .65f : .34f;
      wish = unit(wish);
      Hit barrier = cast(g, a, wish, radius + speed * DT, 0, -1);
      if (k != DRONE && !barrier.what)
         barrier = cast(g, add(flat(a), up(.39)), wish, radius + speed * DT, 0, -1);
      if (barrier.what == PROP)
      {
         fw_body_t *ob = body(g, g->furn[barrier.index].id);
         fw_body_push(ob, mul(wish, fw_body_mass(ob) * .08f), barrier.point);
      }
      if (!barrier.what)
         r->pos = add(a, mul(wish, speed * DT));
      else if (k == DRONE)
      {
         r->waypoint = ZERO;
         if (a.y > 2.57f && !cast(g, a, up(-1), .38, 0, -1).what)
            r->pos.y -= DT;
      }
      else if (!seen)
      {
         V ortho = cross(up(1), wish);
         if (j & 1)
            ortho = mul(ortho, -1);
         if (!cast(g, a, ortho, radius + .1f, 0, -1).what)
            r->pos = add(a, mul(ortho, speed * DT));
      }
   }
}
