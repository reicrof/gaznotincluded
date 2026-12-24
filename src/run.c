#include "grenville.h"

void lobby(App *g)
{
   release_world(g);
   Player old[MAXP];
   Match *m = &g->m;
   memcpy(old, m->player, sizeof old);
   unsigned id = m->run;
   *m = (Match){.waves = g->local.waves, .run = id, .debug = m->debug};
   for (int i = 0; i < MAXP; i++)
      if (!i || (old[i].in && !old[i].bot))
         m->player[i] = (Player){
             .in = 1,
             .joined = 1,
             .role = i ? old[i].role : g->local.role,
             .avatar = i ? old[i].avatar : g->local.avatar};
   if (g->net && !g->guest)
      fw_net_lock(g->net, false);
   build_lodge(g, 1);
}
void start(App *g)
{
   Match *m = &g->m;
   Player roster[MAXP];
   memcpy(roster, m->player, sizeof roster);
   int remaining = m->debug ? m->bots : 0;
   for (int i = 1; i < MAXP && remaining; i++)
      if (!roster[i].in && !g->peers[i])
      {
         roster[i] = (Player){.bot = 1, .in = 1, .joined = 1, .role = SUPPORT, .avatar = i};
         remaining--;
      }
   *m = (Match){
       .phase = PREP, .waves = m->waves, .debug = m->debug, .run = m->run + 1, .clock = 3600, .bike.pos = {0, .56, 21}};
   memset(g->round, 0, sizeof g->round);
   memset(g->fx, 0, sizeof g->fx);
   for (int i = 0; i < MAXP; i++)
      if (roster[i].in)
      {
         Player *p = &m->player[i];
         int j = m->count++;
         m->bots += roster[i].bot;
         *p = (Player){
             .in = 1,
             .joined = 1,
             .bot = roster[i].bot,
             .role = roster[i].role,
             .avatar = roster[i].avatar,
             .stamina = 1,
             .pos = {-1.8 + (j % 5) * .93, .93, 2 + 1.3 * (j / 5)}};
         p->hp = maxhp(p);
         give(p, equip(p->role == ASSAULT ? AXE : p->role == SUPPORT ? PISTOL : FIELD));
         if (p->role != SUPPORT)
            give(p, equip(FRAG));
         if (p->role != ASSAULT)
            give(p, equip(FIRE));
      }
   if (g->net)
      fw_net_lock(g->net, true);
   build_lodge(g, m->count);
   reset_world(g);
   if (m->debug)
      for (int i = 1; i <= APPLE; i++)
         drop_item(g, equip(i), v(-4 + (i - 1) % 6 * 1.25, 1.12, -4 - (i - 1) / 6 * 1.45), ZERO, -1, false);
   fw_game_reset_timing(g->game);
}
void begin_wave(App *g)
{
   Match *m = &g->m;
   if (m->phase != PREP && m->phase != BREAK)
      return;
   m->phase = WAVE;
   m->clock = 0;
   m->wave++;
   const char *types =
       ((const char *[]){"0", "0001", "001002", "00120103", "0012010304"})[m->wave > 5 ? 4 : m->wave - 1];
   int n = fminf(40, 2 * (m->count + m->wave - 1));
   for (int i = 0; i < n; i++)
   {
      float a = 2 * PI * i / n + .51f * (m->wave - 1);
      int k = types[i % strlen(types)] - '0';
      m->enemy[i] = (Robot){
          .kind = k,
          .hp = k == HEAVY  ? 12
                : k == BOMB ? 2
                            : 3,
          .pos = {36 * sinf(a), k == DRONE ? 1.65f : botHeight(k) * .5f, 36 * cosf(a)},
          .yaw = -a};
      fw_nav_set_goal(g->agent[i], ZERO);
   }
   cue(g, BUTTON, BUTTON, 0, 7);
}

static void offer(App *g, Player *p, V pt, float radius, int action, int target, float *best)
{
   V d = sub(pt, eye(p));
   float along = dot(d, look(p));
   float err = len(sub(d, mul(look(p), along)));
   float reach = action == ACT_RIDE ? 2.85f : action == ACT_GEN ? 2.63f : action == ACT_SHOP ? 2.23f : 2.01f;
   if (along <= 0 || len(d) > reach || err > radius || err / radius >= *best)
      return;
   if (cast(g, eye(p), unit(d), len(d) - radius, 0, -1).what)
      return;
   *best = err / radius;
   p->action = action;
   p->target = target;
}
static V twist(V a, float *q)
{
   V axis = v(q[0], q[1], q[2]), t = mul(cross(axis, a), 2);
   return add(a, add(mul(t, q[3]), cross(axis, t)));
}
static void carry(App *g, int i, Hit h)
{
   Player *p = &g->m.player[i];
   Cmd *c = &g->cmd[i];
   if (!c->use)
   {
      p->hold = 0;
      p->gripTime = 0;
      return;
   }
   if (!p->hold && p->action == ACT_PROP && (p->gripTime += DT) >= .18f)
   {
      for (int j = 0; j < MAXP; j++)
         if (g->m.player[j].hold == h.index + 1)
            return;
      p->hold = h.index + 1;
      Pose a = g->m.prop[h.index];
      a.q[3] *= -1;
      g->grip[i] = twist(sub(h.point, a.pos), a.q);
   }
   if (!p->hold)
      return;
   int j = p->hold - 1;
   Pose pose = g->m.prop[j];
   Furniture *f = &g->furn[j];
   fw_body_t *b = body(g, f->id);
   V grip = add(pose.pos, twist(g->grip[i], pose.q));
   V delta = sub(add(eye(p), mul(look(p), 1.68)), grip);
   bool large = f->kind == TABLE || f->kind == COUCH || f->kind == SHELF || f->kind == CANOE || f->kind == WOODPILE;
   if (len(delta) > 2.45)
   {
      p->hold = 0;
      return;
   }
   V desired = mul(delta, 7);
   if (!large)
      desired.y += 1;
   if (len(desired) > 6)
      desired = mul(unit(desired), 6);
   V push = mul(sub(desired, fw_body_velocity_at(b, grip)), large ? .075 : .19);
   if (large)
      push.y = 0;
   float strength = p->role == ASSAULT ? 2 : 1;
   push = mul(push, strength);
   if (c->actions & DROP)
   {
      if (!large && p->throwTime >= .39)
      {
         V velocity = fw_entity_velocity(g->reg, f->id);
         V next = add(velocity, mul(look(p), 6 * strength));
         float cap = f->kind == CHAIR || f->kind == LOG ? 8 : 6;
         push = sub(mul(unit(next), fminf(cap, len(next))), velocity);
      }
      p->hold = 0;
      p->throwTime = 0;
   }
   fw_body_push(b, mul(push, fw_body_mass(b)), grip);
}
void interact(App *g, int i)
{
   Match *m = &g->m;
   Player *p = &m->player[i];
   Cmd *c = &g->cmd[i];
   Quad *q = &m->bike;
   float best = 2;
   V o = eye(p), d = look(p);
   p->action = 0;
   if (p->seat)
   {
      p->action = ACT_EXIT;
      if ((c->actions & USE) && fabsf(q->speed) < 3 && q->grounded)
         for (int s = -1; s <= 1; s += 2)
         {
            V pos = add(q->pos, add(up(.5), mul(right(q->yaw), 1.64 * s)));
            if (clear(g, q->pos, pos))
            {
               q->seats[p->seat - 1] = 0;
               p->seat = 0;
               p->pos = pos;
               fw_entity_teleport(g->reg, g->pawn[i], pos, &ZERO);
               break;
            }
         }
      return;
   }
   Hit h = cast(g, o, d, 2, 0, -1);
   if (h.what == PROP)
   {
      p->action = ACT_PROP;
      p->target = h.index;
      best = 1;
   }
   if (m->phase != WAVE)
      offer(g, p, BUTTON, .37, ACT_START, 0, &best);
   if (m->power == 1)
      offer(g, p, BREAKER, .55, ACT_POWER, 0, &best);
   if (m->power == 2)
      offer(g, p, GENERATOR, .94, ACT_GEN, 0, &best);
   offer(g, p, STORE, .72, ACT_SHOP, 0, &best);
   offer(g, p, q->pos, 1, ACT_RIDE, 0, &best);
   for (int j = 0; j < MAXP; j++)
      if (m->player[j].in && !m->player[j].hp)
         offer(g, p, add(m->player[j].pos, up(-.49)), .53, ACT_REVIVE, j, &best);
   for (int j = 0; j < DROPS; j++)
      if (m->loot[j].gear.type && !m->loot[j].armed)
         offer(g, p, m->loot[j].pos, .33, ACT_GET, j, &best);
   if (c->toss && !p->load && !c->fire && !(c->actions & (BASH | RELOAD | USE)))
      p->throwTime += DT;
   carry(g, i, h);
   if (p->hold)
      return;
   Gear *w = held(p);
   if (c->actions & DROP)
   {
      if (p->action == ACT_RIDE)
         q->speed += dot(d, forward(q->yaw)) * 4;
      else if (p->throwTime >= .39 && w->type && clear(g, o, add(o, mul(d, .55))))
      {
         Gear one = *w;
         one.n = 1;
         if (drop_item(g, one, add(o, mul(d, .4)), add(mul(d, w->type == CORE ? 24 : 4), up(1)), i, false) && !--w->n)
            *w = (Gear){0};
      }
      p->throwTime = 0;
   }
   if (c->buy)
      buy(g, p, c->buy);
   if (!(c->actions & USE))
      return;
   int j = p->target;
   switch (p->action)
   {
      case ACT_START:
         begin_wave(g);
         break;
      case ACT_POWER:
         m->power = 2;
         break;
      case ACT_GEN:
         m->power = 3;
         m->balance += 2;
         break;

      case ACT_GET:
      {
         Drop *b = &m->loot[j];
         if (!give(p, b->gear))
            return;
         for (int k = 0; k < slots(p); k++)
            if (p->gear[k].type == b->gear.type)
            {
               p->sel = k;
               break;
            }
         p->load = p->charge = 0;
         *b = (Drop){0};
         break;
      }
      case ACT_REVIVE:
      {
         Player *r = &m->player[j];
         if (!clear(g, add(r->pos, up(-.54)), add(r->pos, up(.78))))
            return;
         r->hp = (maxhp(r) + 1) / 2;
         r->shield = 2;
         fw_entity_teleport(g->reg, g->pawn[j], r->pos, &ZERO);
         break;
      }
      case ACT_RIDE:
         if (fabsf(q->speed) > 3)
            return;
         for (int k = 0; k < 2; k++)
            if (!q->seats[k])
            {
               q->seats[k] = i + 1;
               p->seat = k + 1;
               fw_entity_teleport(g->reg, g->pawn[i], v(48, i + 10, 0), &ZERO);
               break;
            }
         break;
      default:
         return;
   }
   cue(g, o, o, 0, 11);
}
static void quad(App *g)
{
   Quad *q = &g->m.bike;
   if (q->seats[0])
   {
      Cmd *c = &g->cmd[q->seats[0] - 1];
      q->speed += c->move * DT * 12 * (g->m.upgrades & 1 ? 1.3 : 1);
      if (c->actions & JUMP)
         q->speed = 0;
      q->yaw += c->strafe * DT * 1.85f * clamp(q->speed, -1, 1);
   }
   float speed = g->m.upgrades & 1 ? 15.6 : 12;
   q->speed = clamp(q->speed * .992, -7, speed);
   V a = q->pos, d = mul(forward(q->yaw), q->speed < 0 ? -1 : 1);
   if (cast(g, add(a, up(.27)), d, 1.18 + fabsf(q->speed) * DT, 0, -1).what)
      q->speed *= -.26;
   q->pos = add(a, mul(forward(q->yaw), q->speed * DT));
   q->vy -= DT * 9.81f;
   q->pos.y += q->vy * DT;
   Hit h = cast(g, add(q->pos, up(.27)), up(-1), 1.45, 0, -1);
   bool grounded = h.what && q->pos.y <= h.point.y + .621;
   if (grounded)
   {
      q->pos.y = h.point.y + .62;
      q->vy = clamp((q->pos.y - a.y) / DT, 0, 6);
   }
   else if (q->grounded && q->vy > 0 && (g->m.upgrades & 1))
      q->vy *= sqrtf(1.3f);
   q->grounded = grounded;
   for (int k = 0; k < 2; k++)
      if (q->seats[k])
         g->m.player[q->seats[k] - 1].pos = add(q->pos, add(up(.84), mul(forward(q->yaw), k ? -.55 : .12)));
   if (fabsf(q->speed) > 4)
      for (int i = 0; i < ENEMIES; i++)
         if (g->m.enemy[i].hp && len(sub(g->m.enemy[i].pos, q->pos)) < 1.56)
         {
            damage_bot(g, i, 3, q->seats[0] - 1);
            q->speed *= .6;
         }
}
V walk_velocity(Player *p, const Cmd *c)
{
   V move = unit(add(mul(forward(c->yaw), c->move), mul(right(c->yaw), c->strafe)));
   p->walk = c->move || c->strafe;
   if (!c->run)
      p->tired = false;
   p->rest = fmaxf(0, p->rest - DT);
   bool sprint = c->run && p->walk && p->stamina > 0 && !p->tired && !p->rest && !p->hold;
   p->stamina = clamp(p->stamina + DT * (sprint ? -.2 : p->rest ? 0 : .2), 0, 1);
   if (sprint && p->stamina < .0001)
   {
      p->tired = true;
      p->rest = 3;
      p->stamina = 0;
   }
   return mul(move, sprint ? 6.72 : p->hold ? 2.5 : 4.2);
}
static void player_tick(App *g, int i)
{
   Player *p = &g->m.player[i];
   Cmd *c = &g->cmd[i];
   p->yaw = c->yaw;
   p->pitch = c->pitch;
   if (p->seat)
   {
      float heading = g->m.bike.yaw + (p->seat == 2 ? PI : 0);
      p->yaw = heading + clamp(remainderf(c->yaw - heading, PI * 2), -1.4835, 1.4835);
   }
   p->kick = fmaxf(0, p->kick - DT);
   p->swipe = fmaxf(0, p->swipe - DT);
   p->flash = fmaxf(0, p->flash - DT);
   p->shield = fmaxf(0, p->shield - DT);
   p->cool = fmaxf(0, p->cool - DT);
   p->jump = fmaxf(0, p->jump - DT);
   if (c->slot > 0 && c->slot <= slots(p) && c->slot - 1 != p->sel)
   {
      p->sel = c->slot - 1;
      p->load = p->charge = p->throwTime = 0;
      cue(g, p->pos, p->pos, 0, 7);
   }
   if (!c->fire)
      p->blocked = 0;
   if ((c->actions & (BASH | RELOAD | USE | CANCEL)) || c->slot)
   {
      p->blocked = c->fire;
      p->charge = 0;
   }
   if (c->actions & (DOWN | BASH | RELOAD | USE | CANCEL))
      p->throwTime = 0;
   if (c->actions & CANCEL)
   {
      p->charge = 0;
      if (held(p)->type == APPLE)
         p->load = 0;
   }
   interact(g, i);
   weapons(g, i);
   if (p->seat)
      return;
   V speed = walk_velocity(p, c);
   speed.y = fw_entity_velocity(g->reg, g->pawn[i]).y;
   fw_solid_contacts_t contacts = fw_body_solid_contacts(body(g, g->pawn[i]));
   for (unsigned j = 0; j < contacts.count; j++)
      if (contacts.items[j].normal.y > .62f && !p->jump && (c->actions & JUMP))
      {
         speed.y = sqrtf(-2 * fw_physics_gravity(g->world).y);
         p->jump = .25;
      }
   fw_entity_set_velocity(g->reg, g->pawn[i], speed);
}
// Helpers use the ordinary player commands and can be downed and revived.
static void companion(App *g, int i)
{
   Player *p = g->m.player + i;
   Cmd *c = g->cmd + i;
   *c = (Cmd){.role = SUPPORT};
   if (!p->hp)
      return;
   V target = p->pos;
   float best = 1e5;
   bool assist = false;
   for (int j = 0; j < MAXP; j++)
   {
      Player *friend = g->m.player + j;
      if (!friend->in || friend->hp)
         continue;
      V down = add(friend->pos, up(-.49));
      float d = len(sub(down, p->pos));
      if (d < best && clear(g, eye(p), down))
      {
         target = down;
         best = d;
         assist = true;
      }
   }
   if (!assist)
      for (int j = 0; j < ENEMIES; j++)
      {
         Robot *r = &g->m.enemy[j];
         if (!r->hp)
            continue;
         V head = add(r->pos, up(.33 * botHeight(r->kind)));
         float d = len(sub(head, eye(p)));
         if (d < best && clear(g, eye(p), head))
         {
            target = head;
            best = d;
         }
      }
   Gear *gun = held(p);
   if (!reserve(p, gun) && !gun->ammo)
      refill(p, false);
   if (!gun->ammo)
      c->actions |= RELOAD;
   if (best < 1e5)
   {
      V d = unit(sub(target, eye(p)));
      c->yaw = atan2f(d.x, -d.z);
      c->pitch = asinf(clamp(d.y, -1, 1));
      if (assist)
      {
         if (best > 1.24)
            c->move = 1;
         else
            c->actions = USE;
      }
      else if (best < 28)
      {
         c->ads = 1;
         if ((g->m.ticks + i) % 22 == 0)
            c->actions |= DOWN;
      }
      else
         c->move = 1;
   }
   else
   {
      V home = v(-2.8 + i % 5 * 1.15, 0, 2 + 1.25 * (i / 5));
      V d = flat(sub(home, p->pos));
      if (len(d) > 1.4)
      {
         c->yaw = atan2f(d.x, -d.z);
         c->move = 1;
      }
   }
}
static void debug_command(App *g)
{
   Match *m = &g->m;
   int action = g->debugCmd;
   g->debugCmd = 0;
   if (!m->debug || !playing(g))
      return;
   switch (action)
   {
      case 1:
         m->invulnerable = !m->invulnerable;
         break;
      case 2:
         m->freeze = !m->freeze;
         break;
      case 3:
         begin_wave(g);
         break;
      case 4:
         m->balance = fminf(60000, m->balance + 20);
         break;
      case 5:
         for (int i = 0; i < MAXP; i++)
            if (m->player[i].hp)
               m->player[i].hp = maxhp(m->player + i);
         break;
   }
}
void simulate(App *g)
{
   Match *m = &g->m;
   Cmd *h = g->cmd;
   if (m->phase == LOBBY)
   {
      bool ready = true;
      for (int i = 0; i < MAXP; i++)
         if (m->player[i].in)
         {
            Cmd *c = &g->cmd[i];
            Player *p = &m->player[i];
            if (p->role != c->role || p->avatar != c->avatar)
               p->ready = 0;
            p->role = c->role;
            p->avatar = c->avatar;
            if (c->actions & READY)
               p->ready = !p->ready;
            if (i && !p->ready)
               ready = false;
         }
      m->waves = clamp(h->waves, 1, 20);
      int room = 0;
      for (int i = 1; i < MAXP; i++)
         room += !m->player[i].in && !g->peers[i];
      if (h->actions & FREE)
         m->debug = !m->debug;
      int bots = m->debug ? clamp(m->bots + !!(h->actions & TOOL), 0, room) : 0;
      if ((h->actions & TOOL) && m->bots == room)
         bots = 0;
      if ((h->actions & FREE) || bots != m->bots)
      {
         m->bots = bots;
         for (int i = 1; i < MAXP; i++)
            m->player[i].ready = 0;
         ready = true;
         for (int i = 1; i < MAXP; i++)
            if (m->player[i].in)
               ready = false;
      }
      if (ready && (h->actions & GO))
         start(g);
   }
   else if (playing(g))
   {
      debug_command(g);
      for (int i = 1; i < MAXP; i++)
         if (m->player[i].bot)
            companion(g, i);
      m->ticks++;
      if (!m->power && m->ticks >= 300)
         m->power = 1;
      for (int i = 0; i < MAXP; i++)
         if (m->player[i].in && m->player[i].hp)
            player_tick(g, i);
      quad(g);
      projectiles(g);
      if (m->phase != WAVE && !m->freeze && --m->clock <= 0)
         begin_wave(g);
      if (m->phase == WAVE)
         enemies(g);
      int alive = 0;
      for (int i = 0; i < MAXP; i++)
         alive += m->player[i].in && m->player[i].hp > 0;
      if (!alive)
         m->phase = LOSS;
      else if (m->phase == WAVE && !left(g))
      {
         m->phase = m->wave == m->waves ? WIN : BREAK;
         m->clock = 3600;
         for (int i = 0; i < MAXP; i++)
         {
            Player *p = m->player + i;
            if (!p->hp)
               continue;
            if (m->upgrades & 2)
               refill(p, true);
            if (m->upgrades & 4)
               p->hp = fminf(maxhp(p), p->hp + maxhp(p) * .2f);
         }
      }
      if (!playing(g))
         for (int i = 0; i < MAXP; i++)
            m->player[i].load = m->player[i].charge = m->player[i].hold = 0;
   }
   else if (h->actions & STOP)
      lobby(g);
   for (int i = 0; i < MAXP; i++)
      g->cmd[i].actions = g->cmd[i].slot = g->cmd[i].buy = 0;
}
