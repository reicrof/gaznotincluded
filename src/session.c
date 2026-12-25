#include "grenville.h"

// Versioned big-endian records. Never serialize pointers, padding, or unoccupied slots.
typedef struct
{
   fw_net_buffer_t stream;
   bool reading;
} Wire;
static unsigned number(Wire *b, unsigned n, int bytes)
{
   if (b->reading)
      return fw_net_get(&b->stream, bytes);
   fw_net_put(&b->stream, n, bytes);
   return n;
}
static float scalar(Wire *b, float x)
{
   uint32_t u;
   memcpy(&u, &x, 4);
   u = number(b, u, 4);
   memcpy(&x, &u, 4);
   if (!isfinite(x) || fabsf(x) > 1e6)
      b->stream.bad = true;
   return x;
}
static V point(Wire *b, V a)
{
   a.x = scalar(b, a.x);
   a.y = scalar(b, a.y);
   a.z = scalar(b, a.z);
   return a;
}
#define I(x) x = number(b, x, 1)
#define S(x) x = number(b, x, 2)
#define F(x) x = scalar(b, x)
#define P(x) x = point(b, x)
#define VALID(x) \
   if (!(x))     \
   b->stream.bad = true
static void gear(Wire *b, Gear *w)
{
   I(w->type);
   VALID(w->type < ITEMS);
   if (w->type)
   {
      I(w->n);
      I(w->ammo);
      I(w->shells);
      for (int j = 0; j < 5; j++)
      {
         I(w->mag[j]);
      }
   }
}
static void command(Wire *b, Cmd *c)
{
   F(c->yaw);
   F(c->pitch);
   I(c->move);
   I(c->strafe);
   I(c->run);
   I(c->fire);
   I(c->ads);
   I(c->use);
   I(c->toss);
   I(c->slot);
   I(c->role);
   I(c->avatar);
   I(c->buy);
   if (c->buy)
   {
      S(c->wallet);
      S(c->revision);
      S(c->purchases);
   }
   S(c->actions);
   VALID(
       abs(c->move) <= 1 && abs(c->strafe) <= 1 && fabsf(c->pitch) <= 1.55 && (unsigned)c->role < 3 &&
       (unsigned)c->avatar < 10 && (unsigned)c->slot <= 5 && (unsigned)c->buy < ITEMS && (unsigned)c->run <= 1 &&
       (unsigned)c->fire <= 1 && (unsigned)c->ads <= 1 && (unsigned)c->use <= 1 && (unsigned)c->toss <= 1);
   c->actions &= USE | BASH | JUMP | RELOAD | DOWN | UP | DROP | READY | CANCEL | PUSH | DROP_WEAPON;
}

// Each recipient gets a self-contained snapshot, including only their private
// inventory. The largest legal frame must fit even without compression.
static float fixed(Wire *b, float x, float scale)
{
   if (b->reading)
      return (int16_t)number(b, 0, 2) / scale;
   number(b, (uint16_t)(int16_t)roundf(clamp(x * scale, -32767, 32767)), 2);
   return x;
}
// Trigger edges carry floats, held fire uses compact movement samples. Give
// both the same representable angles before predicting a guest's aimed shot.
enum { ANGLE_SCALE = 10000 };
static void sight_angles(Cmd *c)
{
   // Rounding to 3.1416 would wrap to the opposite side on the next encode.
   float limit = floorf(PI * ANGLE_SCALE);
   c->yaw = clamp(roundf(remainderf(c->yaw, 2 * PI) * ANGLE_SCALE), -limit, limit) / ANGLE_SCALE;
   c->pitch = roundf(c->pitch * ANGLE_SCALE) / ANGLE_SCALE;
}
// Fieldwork includes recent inputs for loss recovery. Keep the repeated part
// to ten bytes including the run id. Actions travel only on the ordered stream.
static void motion(Wire *b, Cmd *c)
{
   c->yaw = fixed(b, remainderf(c->yaw, 2 * PI), ANGLE_SCALE);
   c->pitch = fixed(b, c->pitch, ANGLE_SCALE);
   unsigned axes = number(b, (c->move + 1) * 3 + c->strafe + 1, 1);
   unsigned buttons = number(b, c->run | (c->fire << 1) | (c->ads << 2) | (c->use << 3) | (c->toss << 4), 1);
   VALID(axes < 9 && buttons < 32 && fabsf(c->pitch) <= 1.55f);
   c->move = (int)(axes / 3) - 1;
   c->strafe = (int)(axes % 3) - 1;
   c->run = buttons & 1;
   c->fire = (buttons >> 1) & 1;
   c->ads = (buttons >> 2) & 1;
   c->use = (buttons >> 3) & 1;
   c->toss = (buttons >> 4) & 1;
}
static void location(Wire *b, V *v3)
{
   v3->x = fixed(b, v3->x, 100);
   v3->y = fixed(b, v3->y, 100);
   v3->z = fixed(b, v3->z, 100);
}
static float timer(Wire *b, float seconds)
{
   return number(b, (unsigned)roundf(clamp(seconds * 50, 0, 255)), 1) / 50.f;
}
static void state(Wire *b, Match *m, int me)
{
   m->run = number(b, m->run, 4);
   m->ticks = number(b, m->ticks, 4);
   I(m->phase);
   I(m->wave);
   I(m->waves);
   I(m->count);
   S(m->clock);
   I(m->power);
   m->powerTick = number(b, m->powerTick, 4);
   VALID(m->powerTick <= m->ticks);
   S(m->balance);
   S(m->deposits);
   S(m->purchases);
   I(m->lastBuyer);
   I(m->lastItem);
   VALID(m->lastBuyer < MAXP && m->lastItem < ITEMS);
   I(m->upgrades);
   I(m->debug);
   I(m->bots);
   I(m->invulnerable);
   I(m->freeze);
   VALID(m->phase <= LOSS && m->count <= MAXP && m->waves >= 1 && m->waves <= 20 && m->power <= 3);
   for (int i = 0; i < MAXP; i++)
   {
      Player *p = &m->player[i];
      I(p->joined);
      if (!p->joined)
         continue;
      I(p->in);
      I(p->bot);
      I(p->role);
      I(p->avatar);
      I(p->ready);
      VALID((unsigned)p->role < 3 && (unsigned)p->avatar < 10);
      if (!m->phase)
         continue;
      F(p->hp);
      location(b, &p->pos);
      p->yaw = fixed(b, remainderf(p->yaw, 2 * PI), 10000);
      p->pitch = fixed(b, p->pitch, 10000);
      p->kick = timer(b, p->kick);
      p->load = timer(b, p->load);
      p->charge = timer(b, p->charge);
      p->swipe = timer(b, p->swipe);
      S(p->kills);
      S(p->hits);
      S(p->shots);
      I(p->sel);
      I(p->hold);
      I(p->seat);
      I(p->aim);
      I(p->walk);
      VALID((unsigned)p->sel < 5 && (unsigned)p->seat <= 2 && (unsigned)p->hold <= PROPS);
      if (i == me)
      {
         S(p->revision);
         I(p->refused);
         F(p->stamina);
         F(p->rest);
         F(p->jump);
         F(p->cool);
         F(p->throwTime);
         F(p->flash);
         F(p->hitDir);
         I(p->tired);
         I(p->blocked);
         I(p->action);
         I(p->target);
         VALID((unsigned)p->action <= ACT_EXIT);
         for (int j = 0; j < 5; j++)
            gear(b, p->gear + j);
      }
      else
      {
         Gear *w = held(p);
         I(w->type);
         VALID(w->type < ITEMS);
      }
   }
   if (!m->phase)
      return;
   P(m->bike.pos);
   F(m->bike.yaw);
   F(m->bike.speed);
   unsigned motor = number(b, (m->bike.powering ? 128 : 0) + (unsigned)roundf(m->bike.slip * 127), 1);
   m->bike.powering = motor & 128;
   m->bike.slip = (motor & 127) / 127.f;
   m->bike.pitch = fixed(b, m->bike.pitch, 10000);
   m->bike.roll = fixed(b, m->bike.roll, 10000);
   for (int j = 0; j < 2; j++)
   {
      I(m->bike.seats[j]);
      VALID((unsigned)m->bike.seats[j] <= MAXP);
   }
   for (int j = 0; j < ENEMIES; j++)
   {
      Robot *r = &m->enemy[j];
      I(r->hp);
      if (!r->hp)
         continue;
      location(b, &r->pos);
      // One nibble each saves 40 bytes at the largest supported wave.
      _Static_assert(DRONE < 16 && MAXP <= 16, "robot kind and target fit a byte");
      unsigned pair = number(b, ((unsigned)r->kind << 4) | (uint8_t)r->target, 1);
      r->kind = pair >> 4;
      r->target = pair & 15;
      r->yaw = (int8_t)number(b, (uint8_t)(int8_t)roundf(remainderf(r->yaw, 2 * PI) * 40), 1) / 40.f;
      r->timer = timer(b, r->timer);
      r->rest = timer(b, r->rest);
      r->flash = timer(b, r->flash);
      VALID((unsigned)r->kind <= DRONE && (unsigned)r->target < MAXP);
   }
}

// Separate, independently replaceable pages keep a full loot pool from
// delaying player updates. Each page includes empty slots to repair lost removals.
static void objects(Wire *b, Match *m, int page)
{
   if (page == 0)
   {
      for (int j = 0; j < PROPS; j++)
      {
         Pose *p = &m->prop[j];
         location(b, &p->pos);
         for (int k = 0; k < 4; k++)
            p->q[k] = fixed(b, p->q[k], 32767);
      }
   }
   else if (page == 1)
   {
      for (int j = 0; j < FIELDS; j++)
      {
         Field *f = &m->area[j];
         I(f->type);
         if (f->type)
         {
            VALID(f->type == FIRE || f->type == SMOKE);
            f->born = number(b, f->born, 4);
            F(f->time);
            location(b, &f->pos);
         }
      }
   }
   else
   {
      _Static_assert(LOOT_PER_PAGE * LOOT_PAGES == DROPS, "All loot must be represented");
      for (int j = (page - 2) * LOOT_PER_PAGE; j < (page - 1) * LOOT_PER_PAGE; j++)
      {
         Drop *d = &m->loot[j];
         gear(b, &d->gear);
         if (d->gear.type)
         {
            d->born = number(b, d->born, 4);
            location(b, &d->pos);
            I(d->armed);
         }
      }
   }
}
static void visual(Wire *b, Effect *e)
{
   P(e->a);
   P(e->b);
   I(e->kind);
   e->sound = (int8_t)number(b, e->sound, 1);
   VALID(e->sound >= -1 && e->sound < SOUNDS && e->kind <= FX_SMOKE);
   VALID(e->kind < FX_BULLET || fabsf(dot(e->b, e->b) - 1) < .01f);
}
void close_net(App *g)
{
   guest_acoustics(g, false);
   if (g->net)
      fw_net_disconnect(g->net);
   g->net = NULL;
   g->guest = false;
   g->connected = false;
   g->sim->me = 0;
   memset(&g->mp, 0, sizeof g->mp);
   g->mp.lastRole = g->mp.lastAvatar = -1;
   memset(g->peers, 0, sizeof g->peers);
   memset(g->sim->cmd, 0, sizeof g->sim->cmd);
}
bool network(App *g)
{
   close_net(g);
   Launch *o = &g->opts;
   g->guest = o->connect || o->code;
   fw_net_config_t cfg = {
       .protocol = 0x474e490c,
       .capacity = MAXP - 1,
       .roots = o->roots ? o->roots : "assets/network/directory.pem",
       .directory = {"fieldwork.mynetgear.com", 42001, NULL},
       .route = o->relay && o->code ? FW_NET_ROUTE_RELAY : FW_NET_ROUTE_AUTO};
   if (o->directoryPort)
   {
      cfg.directory = (fw_net_endpoint_t){"127.0.0.1", o->directoryPort, "directory.test"};
      cfg.endpoint.host = "127.0.0.1";
   }
   if (o->connect || o->cert)
   {
      cfg.directory = (fw_net_endpoint_t){0};
      cfg.route = FW_NET_ROUTE_DIRECT;
      cfg.endpoint = (fw_net_endpoint_t){
          o->connect                     ? o->connect
          : (o->autoPlay || o->playtest) ? "127.0.0.1"
                                         : "0.0.0.0",
          o->port,
          NULL};
      cfg.cert = o->cert;
      cfg.key = o->key;
      cfg.roots = o->roots;
      g->net = o->connect ? fw_net_connect(&cfg) : fw_net_listen(&cfg);
   }
   else
      g->net = o->code ? fw_net_join(&cfg, o->code) : fw_net_host_room(&cfg);
   if (!g->net)
   {
      g->guest = false;
      message(g, "Could not open the session");
      return false;
   }
   return true;
}

enum
{
   EFFECT_PACKET = SCENE_PAGES,
   SEND_INTERVAL = 3
};
void emit(App *g, Effect e, int except)
{
   if (!g->net || g->guest)
      return;
   uint8_t data[48];
   Wire w = {{data, sizeof data, 0, false}, false};
   number(&w, EFFECT_PACKET, 1);
   number(&w, g->sim->m.run, 4);
   number(&w, g->sim->now, 4);
   visual(&w, &e);
   for (int i = 1; i < MAXP; i++)
      if (g->peers[i] && i != except)
         fw_net_send_datagram(g->net, g->peers[i], data, w.stream.pos);
}

static void send_objects(App *g)
{
   for (int page = 0; page < SCENE_PAGES; page++)
   {
      uint8_t data[FW_NET_PAYLOAD];
      Wire w = {{data, sizeof data, 0, false}, false};
      number(&w, page, 1);
      number(&w, g->sim->m.run, 4);
      number(&w, g->sim->now, 4);
      size_t header = w.stream.pos;
      objects(&w, &g->sim->m, page);
      if (w.stream.bad)
         continue;
      ScenePage *prev = &g->mp.pages[page];
      size_t size = w.stream.pos - header;
      if (g->sim->now - prev->tick < 15 && size == prev->size && !memcmp(prev->data, data + header, size))
         continue;
      prev->tick = g->sim->now;
      prev->size = size;
      memcpy(prev->data, data + header, size);
      for (int i = 1; i < MAXP; i++)
         if (g->peers[i] && g->sim->m.player[i].in)
            fw_net_send_datagram(g->net, g->peers[i], data, w.stream.pos);
   }
}

static void receive_objects(App *g, fw_net_message_t *e)
{
   Wire w = {{e->data, e->size, 0, false}, true};
   int page = number(&w, 0, 1);
   unsigned run = number(&w, 0, 4), stamp = number(&w, 0, 4);
   if (w.stream.bad || !g->connected || !playing(g) || run != g->sim->m.run)
      return;
   if (page == EFFECT_PACKET)
   {
      Effect fx = {0};
      visual(&w, &fx);
      if (fw_net_done(w.stream) && stamp + 15 >= g->mp.lastFrame)
         effect(g, fx);
      return;
   }
   if (page >= SCENE_PAGES || stamp <= g->mp.pages[page].tick)
      return;
   Match next = {0};
   objects(&w, &next, page);
   if (!fw_net_done(w.stream))
      return;
   g->mp.pages[page].tick = stamp;
   if (!page)
   {
      memcpy(g->mp.target.prop, next.prop, sizeof next.prop);
      g->mp.propBlend = SEND_INTERVAL;
   }
   else if (page == 1)
   {
      for (int i = 0; i < FIELDS; ++i)
      {
         Field *old = &g->sim->m.area[i];
         if (old->type != next.area[i].type || old->born != next.area[i].born)
            lodge_retire(g, &g->sim->zoneId[i]);
      }
      if (g->reg && fw_entity_cleanup_pending(g->reg))
         fw_game_drain_entities(g->game);
      memcpy(g->sim->m.area, next.area, sizeof next.area);
   }
   else
   {
      int offset = (page - 2) * LOOT_PER_PAGE;
      for (int i = offset; i < offset + LOOT_PER_PAGE; i++)
      {
         Drop old = g->sim->m.loot[i];
         g->mp.target.loot[i] = next.loot[i];
         if (old.gear.type == next.loot[i].gear.type && old.born == next.loot[i].born)
            next.loot[i].pos = old.pos;
         else
            lodge_retire(g, &g->sim->dropId[i]);
      }
      if (g->reg && fw_entity_cleanup_pending(g->reg))
         fw_game_drain_entities(g->game);
      memcpy(g->sim->m.loot + offset, next.loot + offset, sizeof(*next.loot) * LOOT_PER_PAGE);
      g->mp.lootBlend[page - 2] = SEND_INTERVAL;
   }
}

// The publication clock outlives a run. On loss, the next complete snapshot
// supersedes this one without blocking on any reliable traffic.
static size_t pack_frame(Match *m, int seat, float vy, bool grounded, uint8_t data[FW_NET_PAYLOAD])
{
   Wire w = {{data, FW_NET_PAYLOAD, 0, false}, false};
   number(&w, seat, 1);
   scalar(&w, vy);
   number(&w, grounded, 1);
   Match copy = *m;
   state(&w, &copy, seat);
   return w.stream.bad ? 0 : w.stream.pos;
}
void transmit(App *g)
{
   if (!g->net || g->guest || g->sim->now % SEND_INTERVAL)
      return;
   bool sent = false;
   for (int i = 1; i < MAXP; i++)
   {
      if (!g->peers[i] || !g->sim->m.player[i].in)
         continue;
      float vy = 0;
      bool grounded = false;
      if (playing(g) && g->sim->m.player[i].hp && !g->sim->m.player[i].seat)
      {
         vy = fw_entity_velocity(g->reg, g->sim->pawn[i]).y;
         fw_solid_contacts_t touches = fw_body_solid_contacts(body(g, g->sim->pawn[i]));
         for (unsigned j = 0; j < touches.count; j++)
            grounded |= touches.items[j].normal.y > .62f;
      }
      uint8_t data[FW_NET_PAYLOAD];
      size_t n = pack_frame(&g->sim->m, i, vy, grounded, data);
      if (n && fw_net_publish(g->net, g->peers[i], g->sim->now, g->mp.input[i], data, n))
         sent = true;
      else
         g->mp.rejected++;
   }
   if (sent && playing(g))
      send_objects(g);
}

static void snapshot(App *g, fw_net_message_t *e)
{
   Multiplayer *mp = &g->mp;
   if (e->tick <= mp->lastFrame)
      return;
   Wire w = {{e->data, e->size, 0, false}, true};
   int seat = number(&w, 0, 1);
   float vertical = scalar(&w, 0);
   bool grounded = number(&w, 0, 1);
   Match next = {0};
   state(&w, &next, seat);
   if (!fw_net_done(w.stream) || seat < 1 || seat >= MAXP || !next.player[seat].in)
      return;
   bool change =
       !g->connected || seat != g->sim->me || next.run != g->sim->m.run || (next.phase == LOBBY) != (g->sim->m.phase == LOBBY);
   if (change)
   {
      if (!g->connected && g->sim->me > 0)
      {
         message(g, next.phase == WAVE ? "Reconnected. A teammate can revive you." : "Reconnected");
         if (next.phase >= PREP && next.phase < WIN)
            go(g, GAME);
      }
      release_world(g);
      g->sim->m.debug = next.debug;
      build_lodge(g, next.count);
      guest_acoustics(g, next.phase != LOBBY);
      memset(g->sim->fx, 0, sizeof g->sim->fx);
      if (g->game)
         fw_decals_clear(g->game->level);
      memset(&mp->prediction, 0, sizeof mp->prediction);
      memset(mp->pages, 0, sizeof mp->pages);
      mp->requests[0] = (Requests){0};
      mp->lastAvatar = mp->lastRole = -1;
      mp->propBlend = 0;
      memset(mp->lootBlend, 0, sizeof mp->lootBlend);
      g->sim->local.actions = g->sim->local.buy = g->sim->local.slot = 0;
   }
   memcpy(next.prop, change ? g->sim->m.prop : mp->target.prop, sizeof next.prop);
   if (!change)
   {
      memcpy(next.area, g->sim->m.area, sizeof next.area);
      memcpy(next.loot, mp->target.loot, sizeof next.loot);
      unsigned gap = g->sim->now - mp->arrived;
      if (gap > mp->maxGap)
         mp->maxGap = gap;
   }
   mp->arrived = g->sim->now;
   mp->lastFrame = e->tick;
   mp->target = next;
   if (!change && playing(g) && next.phase < WIN)
   {
      // Smooth only transforms. Apply ownership, inventory and damage immediately.
      for (int i = 0; i < MAXP; i++)
      {
         Player *a = &g->sim->m.player[i], *b = &next.player[i];
         if (a->in && b->in && a->seat == b->seat && !!a->hp == !!b->hp)
         {
            b->pos = a->pos;
            b->yaw = a->yaw;
            b->pitch = a->pitch;
         }
      }
      if (g->sim->m.wave == next.wave)
         for (int i = 0; i < ENEMIES; i++)
         {
            Robot *a = &g->sim->m.enemy[i], *b = &next.enemy[i];
            if (a->hp && b->hp && a->kind == b->kind)
            {
               b->pos = a->pos;
               b->yaw = a->yaw;
            }
         }
      memcpy(next.prop, g->sim->m.prop, sizeof next.prop);
      memcpy(next.loot, g->sim->m.loot, sizeof next.loot);
      next.bike.pos = g->sim->m.bike.pos;
      next.bike.yaw = g->sim->m.bike.yaw;
      next.bike.pitch = g->sim->m.bike.pitch;
      next.bike.roll = g->sim->m.bike.roll;
   }
   bool resetPose = change || !playing(g) || next.phase >= WIN || !next.player[seat].hp || !g->sim->m.player[seat].hp ||
                    g->sim->m.player[seat].seat != next.player[seat].seat;
   if (!change && next.wave != g->sim->m.wave)
      for (int i = 0; i < ENEMIES; ++i)
         lodge_retire(g, &g->sim->botId[i]);
   if (g->reg && fw_entity_cleanup_pending(g->reg))
      fw_game_drain_entities(g->game);
   g->sim->m = next;
   g->sim->me = seat;
   g->connected = true;
   mp->blend = SEND_INTERVAL;
   mp->prediction.vertical = vertical;
   mp->prediction.grounded = grounded;
   reconcile(g, e->acknowledged, resetPose);
}

// Discrete actions use a separate ordered stream. Only one request is consumed
// per simulation step, so coalesced network reads cannot overwrite a purchase.
static void request(Wire *w, Request *r)
{
   r->run = number(w, r->run, 4);
   r->id = number(w, r->id, 4);
   r->lobby = number(w, r->lobby, 1);
   command(w, &r->cmd);
}
static bool enqueue(Requests *q, Request r)
{
   if (q->count == REQUESTS || !r.id || r.id <= q->last)
      return false;
   q->last = r.id;
   q->items[(q->head + q->count++) % REQUESTS] = r;
   return true;
}
static Request pop_request(Requests *q)
{
   Request r = q->items[q->head];
   q->head = (q->head + 1) % REQUESTS;
   q->count--;
   return r;
}
static bool current(App *g, Request r)
{
   return r.run == g->sim->m.run && (r.lobby ? g->sim->m.phase == LOBBY : playing(g));
}
static void host_command(App *g, int i, fw_net_message_t *e)
{
   Multiplayer *mp = &g->mp;
   Wire w = {{e->data, e->size, 0, false}, true};
   if (e->kind == FW_NET_INPUT)
   {
      unsigned run = number(&w, 0, 4);
      Cmd c = {0};
      motion(&w, &c);
      if (!fw_net_done(w.stream) || run != g->sim->m.run || !playing(g) || e->tick <= mp->input[i])
         return;
      mp->input[i] = e->tick;
      mp->continuous[i] = c;
      mp->heard[i] = g->sim->now;
   }
   else if (e->kind == FW_NET_EVENT)
   {
      Request r = {0};
      request(&w, &r);
      if (fw_net_done(w.stream) && current(g, r) && !enqueue(&mp->requests[i], r))
         mp->rejected++;
   }
}
static void apply_command(App *g, int i)
{
   Multiplayer *mp = &g->mp;
   Cmd *c = &g->sim->cmd[i];
   if (playing(g))
   {
      if (g->sim->now - mp->heard[i] > 15)
         mp->continuous[i] = (Cmd){.yaw = c->yaw, .pitch = c->pitch};
      *c = mp->continuous[i];
      c->role = g->sim->m.player[i].role;
      c->avatar = g->sim->m.player[i].avatar;
   }
   Requests *q = &mp->requests[i];
   while (q->count)
   {
      Request r = pop_request(q);
      if (!current(g, r))
         continue;
      if (r.lobby)
         *c = (Cmd){.role = r.cmd.role, .avatar = r.cmd.avatar, .actions = r.cmd.actions & READY};
      else
      {
         c->actions = r.cmd.actions & ~READY;
         c->slot = r.cmd.slot;
         c->buy = r.cmd.buy;
         c->wallet = r.cmd.wallet;
         c->revision = r.cmd.revision;
         c->purchases = r.cmd.purchases;
         c->yaw = r.cmd.yaw;
         c->pitch = r.cmd.pitch;
         c->ads = r.cmd.ads;
      }
      break;
   }
}

static int free_slot(App *g)
{
   int recycled = MAXP;
   for (int i = 1; i < MAXP; i++)
   {
      Player *p = g->sim->m.player + i;
      if (g->peers[i] || p->in)
         continue;
      if (!p->joined)
         return i;
      recycled = i;
   }
   return recycled;
}
void update_lock(App *g)
{
   if (g->net && !g->guest)
      fw_net_lock(g->net, g->sim->m.phase >= WIN || free_slot(g) == MAXP);
}
// A seat can be assigned again after the transport releases its reservation.
// Never award the new occupant credit for an earlier player's projectiles.
static void detach_attacks(App *g, int i)
{
   for (int j = 0; j < BULLETS; j++)
      if (g->sim->round[j].owner == i)
         g->sim->round[j].left = 0;
   for (int j = 0; j < DROPS; j++)
      if (g->sim->m.loot[j].owner == i)
         g->sim->m.loot[j].owner = 255;
   for (int j = 0; j < FIELDS; j++)
      if (g->sim->m.area[j].owner == i)
         g->sim->m.area[j].owner = -1;
}
static void drop_peer(App *g, int i, bool left)
{
   Player *p = g->sim->m.player + i;
   g->sim->cmd[i] = (Cmd){0};
   g->mp.requests[i] = (Requests){0};
   g->mp.continuous[i] = (Cmd){0};
   g->mp.path[i] = FW_NET_PATH_NONE;
   if (left)
   {
      g->peers[i] = 0;
      g->mp.input[i] = 0;
   }
   p->in = p->ready = p->hold = 0;
   p->load = p->charge = p->throwTime = 0;
   if (p->seat)
   {
      g->sim->m.bike.seats[p->seat - 1] = 0;
      p->seat = 0;
   }
   if (g->sim->world && playing(g) && g->sim->pawn[i].value)
   {
      p->hp = 0;
      fw_entity_teleport(g->reg, g->sim->pawn[i], v(-48, -6, i), &ZERO);
   }
   if (left)
   {
      lodge_retire(g, &g->sim->pawn[i]);
      fw_game_drain_entities(g->game);
      if (g->sim->m.phase == LOBBY)
         *p = (Player){0};
      update_lock(g);
   }
}

static void observe(App *g, int i)
{
   Multiplayer *mp = &g->mp;
   fw_net_stats_t s = fw_net_stats(g->net, g->peers[i]);
   if (s.queued > mp->maxQueue)
      mp->maxQueue = s.queued;
   if (s.path != mp->path[i])
   {
      mp->path[i] = s.path;
      const char *path = s.path == FW_NET_PATH_RELAY    ? "relay"
                         : s.path == FW_NET_PATH_PUNCH  ? "punch"
                         : s.path == FW_NET_PATH_DIRECT ? "direct"
                                                        : "pending";
      printf("Peer %d path=%s\n", i, path);
   }
   if (g->opts.netStats && (g->sim->now % 180 == 0 || g->sim->m.phase >= WIN))
   {
      printf(
          "Net peer=%d rtt=%.1fms jitter=%.1fms queued=%u peak=%u rejected=%u sent=%llu received=%llu",
          i,
          s.rtt_ms,
          s.jitter_ms,
          s.queued,
          mp->maxQueue,
          mp->rejected,
          (unsigned long long)s.bytes_sent,
          (unsigned long long)s.bytes_received);
      if (g->guest)
         printf(
             " ack=%.1fms age=%u ticks maxGap=%u ticks maxCorrection=%.3fm snaps=%u",
             mp->ackSamples ? mp->ackMs / mp->ackSamples : 0,
             g->sim->now - mp->arrived,
             mp->maxGap,
             mp->maxCorrection,
             mp->snaps);
      puts("");
   }
}
void receive(App *g)
{
   if (!g->net)
      return;
   Multiplayer *mp = &g->mp;
   if (!g->guest && mp->lastRun != g->sim->m.run)
   {
      mp->lastRun = g->sim->m.run;
      memset(mp->continuous, 0, sizeof mp->continuous);
      memset(mp->pages, 0, sizeof mp->pages);
   }
   fw_net_update(g->net);
   fw_net_message_t e;
   while (fw_net_poll(g->net, &e))
   {
      if (g->guest)
      {
         switch (e.kind)
         {
            case FW_NET_JOIN:
            case FW_NET_RESUMED:
               g->peers[0] = e.peer;
               break;
            case FW_NET_SNAPSHOT:
               snapshot(g, &e);
               break;
            case FW_NET_DATAGRAM:
               receive_objects(g, &e);
               break;
            case FW_NET_EVENT:
               if (e.size == 1 && e.data[0] == 1)
               {
                  message(g, "Room is full or the game has ended");
                  g->sim->leave = true;
               }
               break;
            case FW_NET_LOST:
            case FW_NET_LEFT:
               g->connected = false;
               mp->prediction = (Prediction){0};
               mp->requests[0] = (Requests){0};
               g->sim->local.actions = g->sim->local.buy = g->sim->local.slot = 0;
               memset(g->sim->mouse, 0, sizeof g->sim->mouse);
               memset(g->sim->keys, 0, sizeof g->sim->keys);
               message(g, "Connection interrupted. Reconnecting...");
               break;
            default:
               break;
         }
         continue;
      }
      int i = 1;
      while (i < MAXP && g->peers[i] != e.peer)
         i++;
      if (i == MAXP && e.kind == FW_NET_JOIN)
      {
         i = free_slot(g);
         if (i == MAXP || g->sim->m.phase >= WIN)
         {
            // A join may already be in flight when the host locks the room.
            fw_net_send_event(g->net, e.peer, (uint8_t[]){1}, 1);
            continue;
         }
         g->peers[i] = e.peer;
         if (g->sim->m.player[i].joined)
            detach_attacks(g, i);
         arrive(g, i, false);
         update_lock(g);
      }
      if (i >= MAXP)
         continue;
      Player *p = g->sim->m.player + i;
      if (e.kind == FW_NET_RESUMED && !p->in)
         arrive(g, i, true);
      if (e.kind == FW_NET_LEFT || e.kind == FW_NET_LOST)
         drop_peer(g, i, e.kind == FW_NET_LEFT);
      else if (p->in)
         host_command(g, i, &e);
   }
   if (!g->guest)
      for (int i = 1; i < MAXP; i++)
         if (g->peers[i] && g->sim->m.player[i].in)
            apply_command(g, i);
   for (int i = 0; i < MAXP; i++)
      if (g->peers[i] && (mp->path[i] == FW_NET_PATH_NONE || g->sim->now % 30 == 0))
         observe(g, i);
   fw_net_stats_t stats = fw_net_stats(g->net, 0);
   if (stats.state == FW_NET_FAILED)
   {
      fprintf(stderr, "Session failed: %s\n", stats.reason);
      message(g, stats.reason);
      close_net(g);
      g->sim->m = (Match){0};
      lobby(g);
      go(g, HOME);
      if (g->opts.headless)
         fw_game_exit(g->game, 2);
   }
}

void send_cmd(App *g, Cmd c)
{
   if (c.buy)
   {
      c.wallet = g->sim->m.balance;
      c.revision = self(g)->revision;
      c.purchases = g->sim->m.purchases;
   }
   if (!g->guest)
   {
      g->sim->cmd[0] = c;
      return;
   }
   if (!g->connected)
      return;
   if (c.ads)
      sight_angles(&c);
   Multiplayer *mp = &g->mp;
   Requests *q = &mp->requests[0];
   bool lobby = g->sim->m.phase == LOBBY;
   bool changed = lobby && (c.role != mp->lastRole || c.avatar != mp->lastAvatar);
   if (changed || c.actions || c.slot || c.buy)
   {
      Request r = {g->sim->m.run, ++mp->requestId, lobby, c};
      if (enqueue(q, r))
      {
         mp->lastRole = c.role;
         mp->lastAvatar = c.avatar;
      }
      else
      {
         message(g, "Action queue full");
         mp->rejected++;
      }
   }
   while (q->count)
   {
      Request r = q->items[q->head];
      if (current(g, r))
      {
         uint8_t data[64];
         Wire w = {{data, sizeof data, 0, false}, false};
         request(&w, &r);
         if (w.stream.bad || !fw_net_send_event(g->net, g->peers[0], data, w.stream.pos))
         {
            message(g, "Waiting for host");
            mp->rejected++;
            break;
         }
      }
      pop_request(q);
   }
   if (!playing(g))
      return;
   uint8_t data[FW_NET_INPUT_BYTES];
   Wire w = {{data, sizeof data, 0, false}, false};
   number(&w, g->sim->m.run, 4);
   motion(&w, &c);
   uint64_t seq = ++mp->seq;
   if (!fw_net_send_input(g->net, seq, data, w.stream.pos))
      mp->rejected++;
   mp->prediction.history[seq % INPUT_HISTORY] = (Sample){seq, g->sim->now, c};
   client_tick(g, c);
}

// Exercise the wire format with all slots occupied. Run from the headless
// test before a network is opened so corruption and ordering are deterministic.
static bool check_wire(App *g)
{
#define VERIFY(condition)                                                           \
   do                                                                               \
   {                                                                                \
      if (!(condition))                                                             \
      {                                                                             \
         fprintf(stderr, "Network check failed at %d: %s\n", __LINE__, #condition); \
         return false;                                                              \
      }                                                                             \
   } while (0)
   Match m = {.run = 7, .ticks = 91, .power = 3, .powerTick = 75, .phase = WAVE, .wave = 5, .waves = 5, .count = MAXP};
   for (int i = 0; i < MAXP; i++)
   {
      Player *p = &m.player[i];
      *p = (Player){
          .in = 1,
          .joined = 1,
          .avatar = i,
          .role = SUPPORT,
          .hp = 6,
          .stamina = 1,
          .pos = {i * 3.f, .91f, 2},
          .shots = 17};
      for (int k = 0; k < 5; k++)
         p->gear[k] = equip(k + 1);
   }
   for (int i = 0; i < ENEMIES; i++)
      m.enemy[i] = (Robot){.hp = 3, .kind = DRONE, .rest = 1.32f, .target = MAXP - 1, .pos = {36, .9, -36}};
   for (int i = 0; i < PROPS; i++)
      m.prop[i] = (Pose){{i, .5, -i}, {0, 0, 0, 1}};
   for (int i = 0; i < DROPS; i++)
      m.loot[i] = (Drop){.pos = {i * .25f, .4, 0}, .gear = equip(SAW)};
   for (int i = 0; i < FIELDS; i++)
      m.area[i] = (Field){.type = FIRE, .time = 3, .born = i + 1};
   m.bike = (Quad){.pitch = .234f, .roll = -.147f, .slip = .75f, .powering = true};
   m.deposits = 371;
   m.purchases = 12;
   m.lastBuyer = 8;
   m.lastItem = HEAL;
   m.player[1].revision = 700;
   fw_net_message_t msg = {.tick = 100};
   msg.size = pack_frame(&m, 1, 0, true, msg.data);
   VERIFY(msg.size > 0 && msg.size <= FW_NET_PAYLOAD);
   printf("Full multiplayer snapshot: %zu/%d bytes\n", msg.size, FW_NET_PAYLOAD);
   msg.size--;
   snapshot(g, &msg);
   VERIFY(!g->connected);
   msg.size++;
   snapshot(g, &msg);
   VERIFY(g->connected && g->sim->me == 1 && g->sim->m.player[9].avatar == 9);
   VERIFY(g->sim->m.power == 3 && g->sim->m.powerTick == 75);
   VERIFY(g->sim->m.enemy[39].kind == DRONE && g->sim->m.enemy[39].target == MAXP - 1);
   VERIFY(
       g->sim->m.bike.powering && fabsf(g->sim->m.bike.slip - .75f) < .01f && g->sim->m.bike.pitch == .234f &&
       g->sim->m.bike.roll == -.147f);
   VERIFY(
       g->sim->m.lastBuyer == 8 && g->sim->m.lastItem == HEAL && g->sim->m.purchases == 12 && g->sim->m.deposits == 371 &&
       self(g)->revision == 700);
   VERIFY(g->sim->m.enemy[39].rest == 1.32f && g->sim->m.enemy[39].pos.z == -36 && self(g)->gear[4].type == AK);
   VERIFY(!g->sim->m.player[2].gear[4].type && held(g->sim->m.player + 2)->type == PISTOL);
   for (int i = 0; i < SCENE_PAGES; i++)
   {
      Wire w = {{msg.data, sizeof msg.data, 0, false}, false};
      number(&w, i, 1);
      number(&w, m.run, 4);
      number(&w, 101, 4);
      objects(&w, &m, i);
      VERIFY(!w.stream.bad);
      msg.size = w.stream.pos;
      receive_objects(g, &msg);
      VERIFY(g->mp.pages[i].tick == 101);
   }
   VERIFY(g->mp.target.prop[43].pos.z == -43 && g->sim->m.area[23].born == 24 &&
          g->sim->m.area[23].type == FIRE && g->sim->m.loot[127].gear.type == SAW);
   msg.data[8] = 100;  // older page
   g->sim->m.loot[127].gear.type = EMPTY;
   receive_objects(g, &msg);
   VERIFY(!g->sim->m.loot[127].gear.type);
   msg.data[8] = 102;
   msg.data[4] = 6;  // earlier run
   receive_objects(g, &msg);
   VERIFY(!g->sim->m.loot[127].gear.type);

   // Guest motion and feedback lead the host. An acknowledgment must neither
   // replay an already consumed stride nor kick the pistol twice.
   V prev = self(g)->pos;
   Cmd step = {.move = 1, .actions = DOWN};
   g->mp.seq = 1;
   g->mp.prediction.history[1] = (Sample){1, 10, step};
   g->sim->now = 10;
   client_tick(g, step);
   VERIFY(self(g)->pos.z < prev.z && self(g)->kick > 0 && g->mp.prediction.feedbackCount == 1);
   VERIFY(held(self(g))->ammo == 7 && self(g)->shots == 17 && g->mp.target.player[1].pos.z == prev.z);
   m.player[1].pos = self(g)->pos;
   m.player[1].shots++;
   held(&m.player[1])->ammo--;
   msg.tick++;
   msg.acknowledged = 1;
   msg.size = pack_frame(&m, 1, 0, true, msg.data);
   snapshot(g, &msg);
   client_tick(g, (Cmd){0});
   VERIFY(fabsf(self(g)->pos.z - m.player[1].pos.z) < .005 && g->mp.prediction.feedbackCount == 1);
   VERIFY(held(self(g))->ammo == 6 && self(g)->shots == 18);
   for (int i = -8; i <= 8; i++)
   {
      Cmd aimed = {.yaw = i * PI / 8, .pitch = i * .186513f, .ads = 1, .fire = 1};
      sight_angles(&aimed);
      Cmd decoded = {0};
      Wire sample = {{msg.data, sizeof msg.data, 0, false}, false};
      motion(&sample, &aimed);
      sample.reading = true;
      sample.stream.pos = 0;
      motion(&sample, &decoded);
      VERIFY(!sample.stream.bad && decoded.yaw == aimed.yaw && decoded.pitch == aimed.pitch);
   }
   *held(self(g)) = equip(BENELLI);
   self(g)->load = .28f;
   g->mp.prediction.cooldown = 0;
   client_tick(g, (Cmd){.actions = DOWN, .ads = 1});
   VERIFY(self(g)->aim && self(g)->kick > 0 && self(g)->load == .28f);
   // Fold redundant movement into one sample. Delayed movement must never
   // carry a purchase, repeat a trigger edge or re-arm an expired input.
   fw_net_message_t input = {.kind = FW_NET_INPUT, .tick = 4};
   Wire data = {{input.data, sizeof input.data, 0, false}, false};
   Cmd drive = {.yaw = -.4f, .move = -1, .strafe = 1, .fire = 1, .buy = FRAG, .actions = DOWN};
   number(&data, m.run, 4);
   motion(&data, &drive);
   input.size = data.stream.pos;
   VERIFY(input.size == 10);
   host_command(g, 1, &input);
   apply_command(g, 1);
   VERIFY(g->sim->cmd[1].move == -1 && g->sim->cmd[1].strafe == 1 && g->sim->cmd[1].fire);
   VERIFY(!g->sim->cmd[1].buy && !g->sim->cmd[1].actions);
   g->sim->now += 16;
   host_command(g, 1, &input);
   apply_command(g, 1);
   VERIFY(!g->sim->cmd[1].move && !g->sim->cmd[1].fire);
   Request push = {.run = m.run, .id = 123, .cmd = {.actions = PUSH | DROP_WEAPON | FREE, .toss = 1}};
   data = (Wire){{input.data, sizeof input.data, 0, false}, false};
   request(&data, &push);
   Wire reader = {{input.data, data.stream.pos, 0, false}, true};
   Request decoded = {0};
   request(&reader, &decoded);
   VERIFY(fw_net_done(reader.stream) && decoded.cmd.actions == (PUSH | DROP_WEAPON) && decoded.cmd.toss);
   Effect mark = {v(-2, 1.3f, -14.84f), v(0, 0, 1), FX_MOLOTOV, 4, 0}, received = {0};
   data = (Wire){{input.data, sizeof input.data, 0, false}, false};
   visual(&data, &mark);
   reader = (Wire){{input.data, data.stream.pos, 0, false}, true};
   visual(&reader, &received);
   VERIFY(fw_net_done(reader.stream) && received.kind == FX_MOLOTOV && received.sound == 4);
   VERIFY(received.a.z == mark.a.z && received.b.z == 1);
   Requests *q = &g->mp.requests[1];
   Request r = {.id = 1, .run = 7, .cmd = {.buy = FRAG}};
   VERIFY(enqueue(q, r) && !enqueue(q, r));
   r.id++;
   r.cmd.buy = SMOKE;
   VERIFY(enqueue(q, r));
   apply_command(g, 1);
   VERIFY(g->sim->cmd[1].buy == FRAG);
   apply_command(g, 1);
   VERIFY(g->sim->cmd[1].buy == SMOKE && !q->count);
   r.id++;
   VERIFY(enqueue(q, r));
   g->sim->m.run++;
   apply_command(g, 1);
   VERIFY(!g->sim->cmd[1].buy && !q->count);
   g->sim->m.run--;
   m.run++;
   m.player[1].shots = 0;
   msg.tick++;
   msg.size = pack_frame(&m, 1, 0, true, msg.data);
   snapshot(g, &msg);
   VERIFY(!g->mp.prediction.feedbackCount && !g->mp.pages[0].tick && !g->sim->m.loot[1].gear.type);
#undef VERIFY
   return true;
}
bool network_checks(const LodgeMap *map)
{
   App *g = test_app();
   if (!g)
      return false;
   g->map = map;
   bool ok = check_wire(g);
   free(g);
   return ok;
}
