#include "grenville.h"
#include <fieldwork/paths.h>
#include <fieldwork/features.h>
#if FW_HAS_COLLABORATION
#include <fieldwork/collaboration.h>
#endif

enum { ROOM_FULL = 1, OPEN_SUPPLIES = 2 };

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
   c->actions &= USE | BASH | JUMP | RELOAD | DOWN | UP | DROP | READY | CANCEL | THROW | SHOVE | DROP_WEAPON;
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
   // Zero means inactive. Do not cancel a short action at the rounding boundary.
   unsigned ticks = seconds > 0 ? (unsigned)roundf(clamp(seconds * 50, 1, 255)) : 0;
   return number(b, ticks, 1) / 50.f;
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
   VALID(m->phase <= ENDED && m->count <= MAXP && m->waves >= 1 && m->waves <= 20 &&
         m->wave <= m->waves && m->power <= POWER_RESTORED);
   for (int i = 0; i < MAXP; i++)
   {
      Player *p = &m->player[i];
      I(p->joined);
      VALID((unsigned)p->joined <= 1);
      if (!p->joined)
         continue;
      I(p->in);
      VALID((unsigned)p->in <= 1);
      I(p->bot);
      I(p->role);
      I(p->avatar);
      I(p->ready);
      VALID((unsigned)p->role < 3 && (unsigned)p->avatar < 10);
      if (!m->phase)
         continue;
      S(p->generation);
      VALID(p->generation);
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
      if (b->stream.bad)
         return;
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
         VALID((unsigned)p->action < ACTION_COUNT);
         for (int j = 0; j < 5; j++)
            gear(b, p->gear + j);
      }
      else
      {
         Gear *w = held(p);
         // Replicate only visible reload cues, never the ammunition counts.
         _Static_assert(ITEMS <= 64, "Reserve the high two bits for reload appearance");
         unsigned appearance = w->type;
         if (p->load && is_gun(w->type))
         {
            bool more = is_shotgun(w->type) && w->ammo + 1 < item[w->type].cap && w->shells > 1;
            appearance |= (!!w->ammo << 6) | (more << 7);
         }
         appearance = number(b, appearance, 1);
         w->type = appearance & 63;
         w->ammo = (appearance >> 6) & 1;
         w->shells = (appearance >> 7) * 2;
         VALID(w->type < ITEMS);
         p->throwTime = timer(b, p->throwTime);
      }
   }
   if (!m->phase)
   {
      I(m->loadFailure);
      I(m->failedSlot);
      VALID(m->loadFailure <= FW_MATCH_LOAD_TIMEOUT && m->failedSlot < MAXP);
      return;
   }
   I(m->shotPages);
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
      VALID((unsigned)r->hp <= 12);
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

// Never attach an attack from a delayed page to a new occupant of a seat.
static int source_player(Wire *b, const Match *m, int owner)
{
   unsigned slot = number(b, owner < 0 ? 255 : (unsigned)owner, 1);
   if (slot == 255)
      return -1;
   if (slot >= MAXP)
   {
      b->stream.bad = true;
      return -1;
   }
   const Player *p = m->player + slot;
   unsigned generation = number(b, p->generation, 2);
   return p->joined && generation == p->generation ? (int)slot : -1;
}

// Independently stamped pages carry empty slots as well as births. Decode
// into scratch records and validate the entire page before touching live IDs.
static void objects(Wire *b, Match *m, int page, Round *shots)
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
            f->serial = number(b, f->serial, 4);
            VALID(f->serial && (f->type == FIRE || f->type == SMOKE));
            f->owner = source_player(b, m, f->owner);
            F(f->time);
            VALID(f->time > 0 && f->time <= 10);
            location(b, &f->pos);
         }
      }
   }
   else if (page < SHOT_PAGE)
   {
      _Static_assert(LOOT_PER_PAGE * LOOT_PAGES == DROPS, "All loot must be represented");
      for (int j = (page - 2) * LOOT_PER_PAGE; j < (page - 1) * LOOT_PER_PAGE; j++)
      {
         Drop *d = &m->loot[j];
         gear(b, &d->gear);
         if (d->gear.type)
         {
            d->serial = number(b, d->serial, 4);
            d->owner = source_player(b, m, d->owner);
            d->born = number(b, d->born, 4);
            location(b, &d->pos);
            I(d->armed);
            VALID(d->serial && d->armed <= 1);
         }
      }
   }
   else
   {
      _Static_assert(SHOTS_PER_PAGE == 32 && SHOT_PAGES <= 8 && SHOT_PAGES * 32 == BULLETS,
                     "One activity byte and a 32-bit slot mask per projectile page");
      uint32_t mask = 0;
      if (!b->reading)
         for (int i = 0; i < SHOTS_PER_PAGE; i++)
            if (shots[i].serial)
               mask |= 1u << i;
      mask = number(b, mask, 4);
      for (; mask; mask &= mask - 1)
      {
         Round *r = shots + __builtin_ctz(mask);
         r->serial = number(b, r->serial, 4);
         r->owner = source_player(b, m, r->owner);
         unsigned flags = number(b, r->gun | (r->centered ? 128 : 0), 1);
         r->gun = flags & 127;
         r->centered = flags & 128;
         location(b, &r->pos);
         r->dir.x = fixed(b, r->dir.x, 32767);
         r->dir.y = fixed(b, r->dir.y, 32767);
         r->dir.z = fixed(b, r->dir.z, 32767);
         F(r->left);
         VALID(r->serial && is_gun(r->gun) && item[r->gun].speed > 0 && r->left > 0 &&
               r->left <= item[r->gun].range && fabsf(dot(r->dir, r->dir) - 1) < .01f);
      }
   }
}
static void visual(Wire *b, Effect *e)
{
   P(e->a);
   P(e->b);
   I(e->kind);
   e->sound = (int8_t)number(b, e->sound, 1);
   VALID(e->sound >= -1 && e->sound < SOUNDS && (unsigned)e->kind < FX_COUNT);
   VALID(e->kind < FX_BULLET || e->kind > FX_SMOKE || fabsf(dot(e->b, e->b) - 1) < .01f);
}
void close_net(App *g)
{
   guest_acoustics(g, false);
   if (g->net)
      fw_net_disconnect(g->net);
   g->net = NULL;
   g->announcedRoom[0] = 0;
   g->guest = false;
   g->connected = false;
   fw_players_init(&g->input.players, MAXP, FW_PLAYERS_HOST);
   const fw_player_t *local = fw_player_local(&g->input.players);
   g->input.me = local ? local->slot : 0;
   memset(&g->mp, 0, sizeof g->mp);
   g->mp.lastRole = g->mp.lastAvatar = -1;
   g->input.host = (Authority){0};
   g->input.flow = (fw_match_flow_t){0};
   memset(g->sim->cmd, 0, sizeof g->sim->cmd);
}
bool network(App *g)
{
   close_net(g);
   Launch *o = &g->opts;
   g->guest = o->connect || o->code;
   char roots[4096];
   fw_net_config_t cfg = {
       .protocol = 0x474e4914,
       .require_names = true,
       .dedicated = dedicated(g),
       .local_name = g->input.chosen,
       .capacity = MAXP - 1,
       .roots = o->roots ? o->roots : fw_asset_file("assets/network/directory.pem", roots, sizeof roots),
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
          o->connect ? o->connect : (o->loopback || o->autoPlay || o->playtest) ? "127.0.0.1" : "0.0.0.0",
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
   if (g->guest)
      fw_players_init(&g->input.players, MAXP, FW_PLAYERS_GUEST);
   g->input.players.names_fixed = true;
   if (!g->guest && !dedicated(g))
      g->input.players.roster.slots[0].name = g->input.chosen;
   if (!o->shared && !fw_net_bind_game(g->game, g->net, match_version(g), gameplay_message))
      fprintf(stderr, "Could not bind session recording\n");
   return true;
}

enum
{
   EFFECT_PACKET = SCENE_PAGES,
   FALL_PACKET,
   IMPACT_PACKET,
   TRACK_PACKET,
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
   fw_players_broadcast_datagram(g->net, &g->input.players, except, data, w.stream.pos);
}

// Redundant datagrams allow for loss and reordering without putting any
// presentation work on the reliable gameplay channel.
static void fall_event(Wire *b, unsigned *index, RobotFall *f)
{
   VALID(number(b, 1, 1) == 1);
   I(*index);
   f->serial = number(b, f->serial, 4);
   f->tick = number(b, f->tick, 4);
   I(f->slot);
   I(f->kind);
   P(f->pos);
   P(f->hit);
   P(f->impulse);
   P(f->travel);
   F(f->yaw);
   F(f->timer);
   F(f->rest);
   F(f->flash);
   F(f->time);
   F(f->stride);
   F(f->weight);
   F(f->air);
   F(f->speed);
   VALID(*index < FALLS && valid_fall(f));
}

static void impact_event(Wire *b, unsigned *index, FallImpact *e)
{
   VALID(number(b, 1, 1) == 1);
   I(*index);
   e->serial = number(b, e->serial, 4);
   e->tick = number(b, e->tick, 4);
   I(e->kind);
   P(e->origin);
   P(e->delta);
   F(e->radius);
   VALID(*index < FALL_IMPACTS && (*index < FALL_BLASTS) == (e->kind == FALL_BLAST) && valid_impact(e));
}

// Send recent prints redundantly, then sweep older ranges for loss and
// late joins. Run identity is checked before touching a guest's replica.
enum { TRACK_PAGE = 24 };

static void track_mark(Wire *w, fw_surface_mark_t *m)
{
   m->tick = number(w, m->tick, 4);
   m->ax = (int16_t)number(w, (uint16_t)m->ax, 2);
   m->az = (int16_t)number(w, (uint16_t)m->az, 2);
   m->bx = (int16_t)number(w, (uint16_t)m->bx, 2);
   m->bz = (int16_t)number(w, (uint16_t)m->bz, 2);
   m->brush = number(w, m->brush, 1);
   m->yaw = number(w, m->yaw, 1);
   m->pressure = number(w, m->pressure, 1);
   m->phase = number(w, m->phase, 1);
}

// Diagnostics follows the live encoding path without sending or changing caches.
static bool output_datagram(App *g, Wire w, fw_game_network_sample_t *sample)
{
   if (w.stream.bad)
      return false;
   if (!sample)
      fw_players_broadcast_datagram(g->net, &g->input.players, -1, w.stream.data, w.stream.pos);
   else
   {
      size_t size = fw_net_measure_message(FW_NET_DATAGRAM, w.stream.pos);
      if (!size)
         return false;
      sample->bytes += size;
      ++sample->messages;
   }
   return true;
}

static bool send_tracks(App *g, fw_game_network_sample_t *sample)
{
   Simulation *s = g->sim;
   const fw_surface_history_t *h = &g->level->tracks.marks;
   if (!h->serial)
      return true;
   unsigned n = h->serial < FW_SURFACE_MARKS ? h->serial : FW_SURFACE_MARKS;
   unsigned step = s->now / SEND_INTERVAL;
   unsigned age = s->m.ticks - h->marks[(h->serial-1)%FW_SURFACE_MARKS].tick;
   unsigned lifetime = ground_layer(g->level).recovery_ticks;
   if (lifetime && age >= lifetime)
      return true;
   for (unsigned pass = 0; pass < 2; pass++)
   {
      // A stationary vehicle should not require 20 updates a second.
      if ((!pass && age > 12 && step%20) || (pass && n <= TRACK_PAGE))
         continue;
      unsigned offset = pass ? TRACK_PAGE * (1 + step % ((n - 1) / TRACK_PAGE)) : 0;
      unsigned end = h->serial - offset;
      if (lifetime && s->m.ticks - h->marks[(end-1)%FW_SURFACE_MARKS].tick >= lifetime)
         continue;
      uint8_t data[16 + TRACK_PAGE*16];
      Wire w = {{data, sizeof data, 0, false}, false};
      unsigned count = n-offset < TRACK_PAGE ? n-offset : TRACK_PAGE;
      number(&w, TRACK_PACKET, 1);
      number(&w, s->m.run, 4);
      number(&w, s->now, 4);
      number(&w, end, 4);
      number(&w, count, 1);
      for (unsigned i = end-count; i < end; i++)
      {
         fw_surface_mark_t mark = h->marks[i % FW_SURFACE_MARKS];
         track_mark(&w, &mark);
      }
      if (!output_datagram(g, w, sample) && sample)
         return false;
   }
   return true;
}

static bool send_objects(App *g, fw_game_network_sample_t *sample)
{
   if (!send_tracks(g, sample))
      return false;
   Match copy;
   if (sample)
      copy = g->sim->m;
   for (unsigned i = 0; i < FALLS + FALL_IMPACTS; i++)
   {
      Simulation *s = g->sim;
      bool release = i < FALLS;
      unsigned index = release ? i : i - FALLS;
      unsigned serial = release ? s->falls[index].serial : s->impacts[index].serial;
      unsigned tick = release ? s->falls[index].tick : s->impacts[index].tick;
      if (!serial)
         continue;
      // Refresh four ring slots per snapshot for late joins and lost releases.
      // Rotating through the full ring takes 1.6 seconds at 20 snapshots/s.
      bool refresh = release && s->now / SEND_INTERVAL % (FALLS / 4) == index / 4 &&
                     fall_visible(s, index, s->m.ticks);
      if (!refresh && s->m.ticks - tick >= 4 * SEND_INTERVAL)
         continue;
      uint8_t data[128];
      Wire w = {{data, sizeof data, 0, false}, false};
      number(&w, release ? FALL_PACKET : IMPACT_PACKET, 1);
      number(&w, s->m.run, 4);
      number(&w, s->now, 4);
      if (release)
      {
         RobotFall f = s->falls[index];
         fall_event(&w, &index, &f);
      }
      else
      {
         FallImpact e = s->impacts[index];
         impact_event(&w, &index, &e);
      }
      if (!output_datagram(g, w, sample) && sample)
         return false;
   }
   for (int page = 0; page < SCENE_PAGES; page++)
   {
      uint8_t data[FW_NET_PAYLOAD];
      Wire w = {{data, sizeof data, 0, false}, false};
      number(&w, page, 1);
      number(&w, g->sim->m.run, 4);
      number(&w, g->sim->now, 4);
      size_t header = w.stream.pos;
      // Empty projectile pages are cleared by the repeated snapshot
      // mask. Idle guns consume no extra datagrams.
      if (page >= SHOT_PAGE && !(g->sim->m.shotPages & (1u << (page - SHOT_PAGE))))
         continue;
      Round *shots = page >= SHOT_PAGE ? g->sim->round + (page - SHOT_PAGE) * SHOTS_PER_PAGE : NULL;
      Round shot_copy[SHOTS_PER_PAGE];
      if (sample && shots)
      {
         memcpy(shot_copy, shots, sizeof shot_copy);
         shots = shot_copy;
      }
      objects(&w, sample ? &copy : &g->sim->m, page, shots);
      if (sample)
      {
         if (!output_datagram(g, w, sample))
            return false;
         continue;
      }
      if (w.stream.bad)
         continue;
      ScenePage *prev = &g->mp.pages[page];
      size_t size = w.stream.pos - header;
      if (g->sim->now - prev->tick < 15 && size == prev->size && !memcmp(prev->data, data + header, size))
         continue;
      prev->tick = g->sim->now;
      prev->size = size;
      memcpy(prev->data, data + header, size);
      output_datagram(g, w, NULL);
   }
   return true;
}

static void receive_objects(App *g, fw_net_message_t *e)
{
   Wire w = {{e->data, e->size, 0, false}, true};
   int page = number(&w, 0, 1);
   unsigned run = number(&w, 0, 4), stamp = number(&w, 0, 4);
   if (w.stream.bad || !g->connected || !playing(g) || run != g->sim->m.run || stamp < g->mp.sceneSince)
      return;
   if (page == TRACK_PACKET)
   {
      unsigned end = number(&w, 0, 4), count = number(&w, 0, 1);
      if (w.stream.bad || count > TRACK_PAGE || end > (uint64_t)(g->sim->m.ticks + 31u)*256u)
         return;
      fw_surface_mark_t marks[TRACK_PAGE] = {0};
      for (unsigned i = 0; i < count; i++)
      {
         track_mark(&w, &marks[i]);
         if (marks[i].tick > g->sim->m.ticks + 30u)
            return;
      }
      if (fw_net_done(w.stream))
         fw_surface_merge(&g->level->tracks.marks, end, marks, count, PRINT_TYPES);
      return;
   }
   if (page == IMPACT_PACKET)
   {
      unsigned index = 0;
      FallImpact impact = {0};
      impact_event(&w, &index, &impact);
      if (fw_net_done(w.stream) && stamp + 30 >= g->mp.lastFrame &&
          impact.tick <= g->sim->m.ticks + 30 && impact.serial > g->sim->impacts[index].serial)
         g->sim->impacts[index] = impact;
      return;
   }
   if (page == FALL_PACKET)
   {
      unsigned index = 0;
      RobotFall f = {0};
      fall_event(&w, &index, &f);
      if (fw_net_done(w.stream) && stamp + 30 >= g->mp.lastFrame &&
          f.tick <= g->sim->m.ticks + 30 && f.serial > g->sim->falls[index].serial)
         g->sim->falls[index] = f;
      return;
   }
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
   Round shots[SHOTS_PER_PAGE] = {0};
   memcpy(next.player, g->sim->m.player, sizeof next.player);
   objects(&w, &next, page, shots);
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
      for (int i = 0; i < FIELDS; i++)
         if (next.area[i].serial || g->sim->pool.fields[i].value)
            set_area(g, i, next.area[i]);
   }
   else if (page >= SHOT_PAGE)
   {
      int offset = (page - SHOT_PAGE) * SHOTS_PER_PAGE;
      for (int i = 0; i < SHOTS_PER_PAGE; ++i)
         if (shots[i].serial || g->sim->pool.shots[offset + i].value)
            set_round(g, offset + i, shots[i]);
   }
   else
   {
      int offset = (page - 2) * LOOT_PER_PAGE;
      for (int i = offset; i < offset + LOOT_PER_PAGE; i++)
      {
         Drop old = g->sim->m.loot[i];
         g->mp.target.loot[i] = next.loot[i];
         set_drop(g, i, next.loot[i]);
         if (old.serial && old.serial == next.loot[i].serial && old.gear.type == next.loot[i].gear.type)
            g->sim->m.loot[i].pos = old.pos;
      }
      g->mp.lootBlend[page - 2] = SEND_INTERVAL;
   }
}

// The publication clock outlives a run. On loss, the next complete snapshot
// supersedes this one without blocking on any reliable traffic.
enum { FRAME_GROUNDED = 1, FRAME_LOADING = 2 };
static size_t pack_frame(Match *m, int seat, float vy, bool grounded, const fw_match_load_t *load,
                         uint8_t data[FW_NET_PAYLOAD])
{
   Wire w = {{data, FW_NET_PAYLOAD, 0, false}, false};
   scalar(&w, vy);
   number(&w, load ? FRAME_LOADING : grounded, 1);
   if (load)
      fw_match_load_write(&w.stream, *load);
   Match copy = *m;
   state(&w, &copy, seat);
   return w.stream.bad ? 0 : w.stream.pos;
}
// The offline authority sends a full update to one hypothetical peer with the
// local player's inventory. Motion values have fixed widths. Scene pages use
// no delta baseline; periodic tracks/releases retain their live cadence. Future
// input, one-shot effects and transport retries cannot be predicted offline.
bool gren_network_sample(const fw_game_t *game, fw_game_network_sample_t *out)
{
   App *g = game->state;
   *out = (fw_game_network_sample_t){0};
   if (!g || !g->sim || !g->level || g->input.me < 0 || g->input.me >= MAXP)
      return false;
   uint8_t data[FW_NET_PAYLOAD];
   const fw_match_load_t *load = loading(g) ? &g->input.flow.load : NULL;
   size_t payload = pack_frame(&g->sim->m, g->input.me, 0, false, load, data);
   size_t size = fw_net_measure_message(FW_NET_SNAPSHOT, payload);
   if (!size)
      return false;
   *out = (fw_game_network_sample_t){.bytes = size, .messages = 1,
                                   .updates_per_second = FW_TICK_RATE / (double)SEND_INTERVAL};
   return !playing(g) || send_objects(g, out);
}

// A reserved guest who missed this round can still watch its results.
static bool receives_frame(const Match *m, int seat)
{
   const Player *p = m->player + seat;
   return p->in || (m->phase >= WIN && !p->joined);
}
void transmit(App *g)
{
   if (!g->net || g->guest || g->sim->now % SEND_INTERVAL)
      return;
   bool sent = false;
   for (int i = 1; i < MAXP; i++)
   {
      if (!fw_player_connected(&g->input.players, i) || !receives_frame(&g->sim->m, i))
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
      const fw_match_load_t *load = loading(g) ? &g->input.flow.load : NULL;
      size_t n = pack_frame(&g->sim->m, i, vy, grounded, load, data);
      if (n && fw_player_publish(g->net, &g->input.players, i, g->sim->now, g->input.host.input[i], data, n))
         sent = true;
      else
         g->mp.rejected++;
   }
   if (sent && playing(g))
      send_objects(g, NULL);
}

static void detach_attacks(App *g, int i);

static void reset_guest_motion(Multiplayer *mp)
{
   mp->prediction = (Prediction){0};
   mp->previous.valid = false;
   memset(mp->actions, 0, sizeof mp->actions);
   memset(mp->robots, 0, sizeof mp->robots);
}

// The reliable channel handles packet loss. Repeat only if a later baseline
// still needs this seat (e.g. maintenance drained an event while F12 was open).
static void reply_load(App *g, fw_match_load_t load, bool success)
{
   if (!g->net || (g->mp.loadReplyTick && g->sim->now - g->mp.loadReplyTick < FW_TICK_RATE))
      return;
   uint8_t bytes[FW_MATCH_REPLY_BYTES];
   fw_net_buffer_t stream = {.data = bytes, .size = sizeof bytes};
   fw_match_reply_write(&stream, (fw_match_reply_t){.map = load.map, .run = load.run, .success = success});
   if (fw_net_done(stream) && fw_players_send_host(g->net, &g->input.players, bytes, sizeof bytes))
      g->mp.loadReplyTick = g->sim->now;
}

static void snapshot(App *g, fw_net_message_t *e, int seat)
{
   Multiplayer *mp = &g->mp;
   if (e->tick <= mp->lastFrame)
      return;
   Wire w = {{e->data, e->size, 0, false}, true};
   float vertical = scalar(&w, 0);
   unsigned flags = number(&w, 0, 1);
   bool grounded = flags == FRAME_GROUNDED;
   bool preparing = flags == FRAME_LOADING;
   fw_match_load_t load = {0};
   if (flags > FRAME_LOADING || (preparing && !fw_match_load_read(&w.stream, &load)))
      return;
   Match next = {0};
   state(&w, &next, seat);
   if (!fw_net_done(w.stream) || seat < 1 || seat >= MAXP || !receives_frame(&next, seat))
      return;
   // Frames still in flight when F12 closed belong to the retired round.
   if (g->opts.shared && next.run < g->sim->m.run)
      return;
   if (preparing && (load.run != next.run || next.phase != PREP || next.ticks ||
                     load.required >> MAXP || !(load.required & (1u << seat))))
      return;
   if (preparing && load.map != g->mapRevision)
   {
      reply_load(g, load, false);
      message(g, "Map differs from the host. Check the installed map.");
      return;
   }
   bool rebuild = next.run != g->sim->m.run || (next.phase == LOBBY) != (g->sim->m.phase == LOBBY);
   bool change = rebuild || !g->connected || seat != g->input.me;
   if (change)
   {
      mp->loadReplyTick = 0;
      if (!preparing && !g->connected && g->input.me > 0)
      {
         message(g, next.phase == WAVE ? "Reconnected. A teammate can revive you." : "Reconnected");
         if (next.phase >= PREP && next.phase < WIN)
            go(g, GAME);
      }
      if (rebuild || !next.phase)
      {
         release_world(g);
         memset(g->sim->round, 0, sizeof g->sim->round);
         g->sim->m.debug = next.debug;
         build_lodge(g, next.count);
         mp->spraySerial = 0;
         guest_acoustics(g, next.phase != LOBBY);
      }
      mp->sceneSince = e->tick;
      memset(g->sim->fx, 0, sizeof g->sim->fx);
      if (g->game)
      {
         fw_particles_clear(g->game->level);
         fw_decals_clear(g->game->level);
      }
      reset_guest_motion(mp);
      memset(mp->pages, 0, sizeof mp->pages);
      mp->outgoing = (Requests){0};
      mp->lastAvatar = mp->lastRole = -1;
      mp->propBlend = 0;
      memset(mp->lootBlend, 0, sizeof mp->lootBlend);
      g->input.local.actions = g->input.local.buy = g->input.local.slot = 0;
   }
   if (g->sim->group.value)
      for (int i = 0; i < MAXP; i++)
         if (g->sim->pawn[i].value && (!next.player[i].joined ||
             next.player[i].generation != g->sim->m.player[i].generation))
         {
            detach_attacks(g, i);
            retire_player(g, i);
         }
   memcpy(next.prop, change ? g->sim->m.prop : mp->target.prop, sizeof next.prop);
   if (!rebuild)
   {
      memcpy(next.area, g->sim->m.area, sizeof next.area);
      memcpy(next.loot, mp->target.loot, sizeof next.loot);
   }
   if (!change)
   {
      unsigned gap = g->sim->now - mp->arrived;
      if (gap > mp->maxGap)
         mp->maxGap = gap;
   }
   mp->arrived = g->sim->now;
   mp->lastFrame = e->tick;
   mp->target = next;
   // Carry poses only across a continuous identity. Reset gait as well as
   // position, or a replacement at the same spawn inherits the old stride.
   bool continuous = !change && playing(g) && next.phase < WIN;
   bool resetPose = true;
   for (int i = 0; i < MAXP; i++)
   {
      const Player *a = &g->sim->m.player[i];
      Player *b = &next.player[i];
      if (continuous && a->in && b->in && a->generation == b->generation &&
          a->seat == b->seat && !!a->hp == !!b->hp)
      {
         b->pos = a->pos;
         b->yaw = a->yaw;
         b->pitch = a->pitch;
         if (i == seat && b->hp)
            resetPose = false;
      }
      else
      {
         g->sim->gait[i] = (Gait){.last = b->pos, .health = b->hp};
         mp->actions[i] = (GuestActions){0};
      }
   }
   if (resetPose)
      g->sim->cameras[seat].view = (ViewMotion){0};
   for (int i = 0; i < ENEMIES; i++)
   {
      const Robot *a = &g->sim->m.enemy[i];
      Robot *b = &next.enemy[i];
      if (continuous && g->sim->m.wave == next.wave && a->hp && b->hp && a->kind == b->kind)
      {
         b->pos = a->pos;
         b->yaw = a->yaw;
      }
      else
      {
         g->sim->gait[MAXP + i] = (Gait){.last = b->pos};
         mp->robots[i] = (GuestRobotActions){0};
      }
   }
   if (continuous)
   {
      memcpy(next.prop, g->sim->m.prop, sizeof next.prop);
      memcpy(next.loot, g->sim->m.loot, sizeof next.loot);
      next.bike.pos = g->sim->m.bike.pos;
      next.bike.yaw = g->sim->m.bike.yaw;
      next.bike.pitch = g->sim->m.bike.pitch;
      next.bike.roll = g->sim->m.bike.roll;
   }
   g->sim->m = next;
   g->input.flow.stage = preparing ? FW_MATCH_STAGE_LOADING :
                        !next.phase ? FW_MATCH_STAGE_LOBBY :
                        next.phase >= WIN ? FW_MATCH_STAGE_RESULTS : FW_MATCH_STAGE_PLAYING;
   g->input.flow.load = load;
   if (change && next.loadFailure)
      report_load_failure(g);
   if (next.phase)
   {
      if (!guest_entities(g))
      {
         if (preparing)
            reply_load(g, load, false);
         // Discard an incomplete scene. Retry from a clean snapshot.
         release_world(g);
         guest_acoustics(g, false);
         g->sim->m = (Match){0};
         g->connected = false;
         return;
      }
      // A newer page can precede this snapshot. Never undo it with an
      // older empty bit. A cleared bit also fences out delayed births.
      for (int i = 0; i < SHOT_PAGES; ++i)
      {
         ScenePage *page = &mp->pages[SHOT_PAGE + i];
         if ((next.shotPages & (1u << i)) || page->tick > e->tick)
            continue;
         page->tick = e->tick;
         uint32_t mask = g->sim->pool.live[i / 2] >> ((i % 2) * 32);
         for (; mask; mask &= mask - 1)
            set_round(g, i * SHOTS_PER_PAGE + __builtin_ctz(mask), (Round){0});
      }
   }
   grid_sync(g);
   g->input.me = seat;
   g->connected = true;
   if (preparing)
   {
      if (!(load.loaded & (1u << seat)) && (g->opts.headless || g->charactersReady == CHARACTER_COUNT))
         reply_load(g, load, true);
      return;
   }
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
   r->context = number(w, r->context, 1);
   command(w, &r->cmd);
}

// Admission and private replay must agree on the exact payload, including
// optional purchase fields. The host consumes the validated values directly.
typedef enum { INVALID_MESSAGE, MOVEMENT, LOAD_REPLY, ACTION_REQUEST } MessageKind;
typedef union
{
   Request action;  // Movement uses only run and cmd.
   fw_match_reply_t reply;
} GuestMessage;

static MessageKind read_guest_message(const fw_net_message_t *event, GuestMessage *out)
{
   if (event->size > sizeof event->data || (event->kind != FW_NET_INPUT && event->kind != FW_NET_EVENT))
      return INVALID_MESSAGE;
   Wire w = {{(uint8_t *)event->data, event->size, 0, false}, true};
   if (event->kind == FW_NET_EVENT && event->size == FW_MATCH_REPLY_BYTES)
      return fw_match_reply_read(&w.stream, &out->reply) && fw_net_done(w.stream) ? LOAD_REPLY : INVALID_MESSAGE;

   Request *r = &out->action;
   *r = (Request){0};
   if (event->kind == FW_NET_INPUT)
   {
      r->run = number(&w, 0, 4);
      motion(&w, &r->cmd);
      return fw_net_done(w.stream) ? MOVEMENT : INVALID_MESSAGE;
   }
   request(&w, r);
   if (!fw_net_done(w.stream) || !r->id || r->context > REQUEST_RESULTS ||
       (r->context == REQUEST_RESULTS && r->cmd.actions != READY))
      return INVALID_MESSAGE;
   return ACTION_REQUEST;
}

bool gameplay_message(const fw_net_message_t *event)
{
   GuestMessage message;
   return read_guest_message(event, &message) != INVALID_MESSAGE;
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
   if (r.run != g->sim->m.run)
      return false;
   if (r.context == REQUEST_RESULTS)
      return g->sim->m.phase >= WIN && ready_votes(g);
   return r.context == REQUEST_LOBBY ? g->sim->m.phase == LOBBY : playing(g);
}
static void host_command(App *g, int i, const fw_net_message_t *e)
{
   GuestMessage message;
   Authority *host = &g->input.host;
   switch (read_guest_message(e, &message))
   {
      case MOVEMENT:
         if (message.action.run != g->sim->m.run || !playing(g) || e->tick <= host->input[i])
            return;
         host->input[i] = e->tick;
         host->continuous[i] = message.action.cmd;
         host->heard[i] = g->sim->now;
         return;
      case LOAD_REPLY:
      {
         const fw_player_t *sender = fw_player_at(&g->input.players.roster, i);
         if (sender)
            fw_match_flow_reply(&g->input.flow, sender->id, message.reply);
         return;
      }
      case ACTION_REQUEST:
         if (current(g, message.action) && !enqueue(&host->requests[i], message.action))
            g->mp.rejected++;
         return;
      case INVALID_MESSAGE:
         return;
   }
}
static void apply_command(App *g, int i)
{
   Authority *host = &g->input.host;
   Cmd *c = &g->sim->cmd[i];
   if (playing(g))
   {
      if (g->sim->now - host->heard[i] > 15)
         host->continuous[i] = (Cmd){.yaw = c->yaw, .pitch = c->pitch};
      *c = host->continuous[i];
      c->role = g->sim->m.player[i].role;
      c->avatar = g->sim->m.player[i].avatar;
   }
   Requests *q = &host->requests[i];
   while (q->count)
   {
      Request r = pop_request(q);
      if (!current(g, r))
         continue;
      if (r.context == REQUEST_RESULTS)
         c->actions = READY;
      else if (r.context == REQUEST_LOBBY)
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

void update_lock(App *g)
{
   if (g->net && !g->guest)
      fw_players_lock(g->net, &g->input.players, loading(g) || g->sim->m.phase >= WIN);
}
// A seat can be assigned again after the transport releases its reservation.
// Never award the new occupant credit for an earlier player's projectiles.
static void detach_attacks(App *g, int i)
{
   for (int j = 0; j < BULLETS; j++)
      if (g->sim->round[j].serial && g->sim->round[j].owner == i)
         set_round(g, j, (Round){0});
   for (int j = 0; j < DROPS; j++)
      if (g->sim->m.loot[j].serial && g->sim->m.loot[j].owner == i)
      {
         Drop drop = g->sim->m.loot[j];
         drop.owner = 255;
         if (g->guest)
            g->mp.target.loot[j].owner = 255;
         set_drop(g, j, drop);
      }
   for (int j = 0; j < FIELDS; j++)
      if (g->sim->m.area[j].serial && g->sim->m.area[j].owner == i)
      {
         Field area = g->sim->m.area[j];
         area.owner = -1;
         set_area(g, j, area);
      }
}
static void drop_player(App *g, int i, bool left)
{
   // The registry has already removed the player on LEFT.
   fw_match_flow_lost(&g->input.flow, g->input.flow.participants[i]);
   Player *p = g->sim->m.player + i;
   g->sim->cmd[i] = (Cmd){0};
   g->input.host.requests[i] = (Requests){0};
   g->input.host.continuous[i] = (Cmd){0};
   g->mp.path[i] = FW_NET_PATH_NONE;
   if (left)
      g->input.host.input[i] = 0;
   p->in = p->ready = p->hold = 0;
   p->load = p->charge = p->throwTime = 0;
   if (p->seat)
   {
      g->sim->m.bike.seats[p->seat - 1] = 0;
      p->seat = 0;
   }
   if (playing(g) && g->sim->pawn[i].value)
   {
      p->hp = 0;
      fw_entity_teleport(g->reg, g->sim->pawn[i], v(-48, -6, i), &ZERO);
   }
   // Fieldwork already released the slot on LEFT. A finished round keeps
   // its final player records and entities together until lobby teardown.
   if (left && g->sim->m.phase < WIN)
   {
      detach_attacks(g, i);
      retire_player(g, i);
      g->sim->cameras[i] = (CameraMotion){0};
      g->sim->gait[i] = (Gait){0};
      *p = (Player){.generation = p->generation};
      update_lock(g);
   }
}

static void observe(App *g, int i)
{
   Multiplayer *mp = &g->mp;
   fw_net_stats_t s = fw_player_telemetry(g->net, &g->input.players, i);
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
static void poll_session(App *g, bool editing)
{
   if (!g->net)
      return;
   Multiplayer *mp = &g->mp;
   if (!g->guest && g->input.host.lastRun != g->sim->m.run)
   {
      g->input.host.lastRun = g->sim->m.run;
      memset(g->input.host.continuous, 0, sizeof g->input.host.continuous);
      memset(mp->pages, 0, sizeof mp->pages);
   }
   fw_net_update(g->net);
   fw_net_message_t e;
   int i;
   while (fw_players_poll(g->net, &g->input.players, &e, &i))
   {
#if FW_HAS_COLLABORATION
      if (e.kind == FW_NET_EDITOR || e.kind == FW_NET_LOST || e.kind == FW_NET_LEFT)
      {
         bool attached = fw_game_editor_message(g->game, g->net, &e);
         if (g->guest && e.kind == FW_NET_EDITOR && !attached)
         {
            // A client with an already-open private workspace cannot vote
            // on this draft. Release its seat instead of stalling the room.
            fprintf(stderr, "Could not join shared F12. Close any private editor and rejoin the room.\n");
            fw_game_exit(g->game, g->opts.headless ? 2 : OPEN_HOME);
            return;
         }
         if (attached && g->guest && !g->opts.shared)
         {
            g->opts.shared = g->joiningEditor = true;
            g->connected = false;
            stop_scene_sound(g);
            guest_acoustics(g, false);
            release_world(g);
         }
         if (e.kind == FW_NET_EDITOR)
            continue;
      }
#endif
      // Consume stale traffic while the simulation is frozen. Roster events
      // still use the normal join, leave and reservation paths.
      if ((editing || g->joiningEditor) &&
          (e.kind == FW_NET_SNAPSHOT || e.kind == FW_NET_INPUT || e.kind == FW_NET_DATAGRAM || e.kind == FW_NET_EVENT))
         continue;
      if (g->guest)
      {
         switch (e.kind)
         {
            case FW_NET_SNAPSHOT:
            {
               const fw_player_t *local = fw_player_local(&g->input.players);
               if (local && local->slot < MAXP)
                  snapshot(g, &e, local->slot);
               break;
            }
            case FW_NET_DATAGRAM:
               receive_objects(g, &e);
               break;
            case FW_NET_EVENT:
               if (e.size == 1 && e.data[0] == ROOM_FULL)
               {
                  message(g, "Room is full or the game has ended");
                  g->input.leave = true;
               }
               else if (e.size == 5 && e.data[0] == OPEN_SUPPLIES && g->connected && playing(g) &&
                        g->input.menu == GAME && self(g)->hp)
               {
                  fw_net_buffer_t b = {e.data, e.size, 1};
                  if (fw_net_get(&b, 4) == g->sim->m.run)
                     go(g, SHOP);
               }
               break;
            case FW_NET_LOST:
            case FW_NET_LEFT:
               g->connected = false;
               reset_guest_motion(mp);
               mp->outgoing = (Requests){0};
               g->input.local.actions = g->input.local.buy = g->input.local.slot = 0;
               clear_controls(g, false);
               message(g, "Connection interrupted. Reconnecting...");
               break;
            default:
               break;
         }
         continue;
      }
      if (i < 0)
      {
         // A join may already be in flight when the host locks the room.
         fw_players_refuse(g->net, &e, (uint8_t[]){ROOM_FULL}, 1);
         continue;
      }
      if (e.kind == FW_NET_JOIN || e.kind == FW_NET_RESUMED)
      {
         // A previously reserved lobby seat can resume while new joins are
         // locked. Defer its late arrival until the frozen roster starts.
         if (!loading(g) && !g->sim->m.player[i].in && !arrive(g, i, e.kind == FW_NET_RESUMED))
            fw_players_refuse(g->net, &e, (uint8_t[]){ROOM_FULL}, 1);
#if FW_HAS_COLLABORATION
         else if (g->opts.editor)
            fw_game_editor_message(g->game, g->net, &e);
#endif
         if (!editing || !g->opts.editor)
            update_lock(g);
      }
      else if (e.kind == FW_NET_LEFT || e.kind == FW_NET_LOST)
         drop_player(g, i, e.kind == FW_NET_LEFT);
      else if (g->sim->m.player[i].in)
         host_command(g, i, &e);
   }
   for (i = 0; i < MAXP; i++)
      if (fw_player_connected(&g->input.players, i))
      {
         if (!editing && !g->guest && g->sim->m.player[i].in)
            apply_command(g, i);
         if (mp->path[i] == FW_NET_PATH_NONE || g->sim->now % 30 == 0)
            observe(g, i);
      }
   // At results the simulation normally unlocks an empty room on the next
   // tick. A frozen editor has no such tick until a new controller joins.
   if (editing && g->opts.editor && g->input.players.closed && fw_net_server_idle(g->net))
      fw_players_lock(g->net, &g->input.players, false);
   fw_net_stats_t stats = fw_net_session_stats(g->net);
#if FW_HAS_COLLABORATION
   if (g->guest && g->opts.shared && !g->editorHost && fw_game_editor_status(g->game).host)
   {
      g->editorHost = true;
      message(g, "You control F12 and map saves");
      fprintf(stderr, "F12 host control granted\n");
   }
#endif
   if (!g->nameSaved && !g->opts.hostViewer && !dedicated(g) &&
       (g->guest ? g->connected && fw_player_local(&g->input.players) != NULL :
                   stats.state == FW_NET_ONLINE && (g->opts.cert || stats.listing == FW_NET_LISTED)))
      save_player_name(g);
   if (dedicated(g) && stats.listing == FW_NET_LISTED)
   {
      const char *code = fw_net_room_name(g->net);
      if (*code && strcmp(code, g->announcedRoom))
      {
         snprintf(g->announcedRoom, sizeof g->announcedRoom, "%s", code);
         printf("Room code: %s\n  ./grenville --join %s\n", code, code);
      }
   }
   if (stats.state == FW_NET_FAILED)
   {
      fprintf(stderr, "Session failed: %s\n", stats.reason);
      if (g->guest && stats.name_rejected && !g->opts.headless)
      {
         close_net(g);
         g->sim->m = (Match){0};
         lobby(g);
         name_entry(g, true);
         return;
      }
      message(g, stats.reason);
      if (g->opts.shared)
      {
         fw_game_exit(g->game, g->opts.headless ? 2 : OPEN_HOME);
         return;
      }
      close_net(g);
      g->sim->m = (Match){0};
      lobby(g);
      go(g, HOME);
      if (g->opts.headless)
         fw_game_exit(g->game, 2);
   }
}

void receive(App *g)
{
   poll_session(g, false);
}

void maintain_session(fw_game_t *game, bool restarted)
{
   App *g = game->state;
   if (!restarted)
   {
      poll_session(g, true);
      return;
   }
   if (g->net && !g->guest)
   {
      update_lock(g);
      // Publish immediately on a fresh, monotonic snapshot tick.
      g->sim->now += SEND_INTERVAL - g->sim->now % SEND_INTERVAL;
      transmit(g);
   }
}

// Resolve USE once, with the aim on the ordered request. Only its owner opens the menu.
void open_supplies(App *g, int i)
{
   const fw_player_t *local = fw_player_local(&g->input.players);
   if (local && i == (int)local->slot)
   {
      if (g->input.menu == GAME)
         go(g, SHOP);
      return;
   }
   if (!g->net || !fw_player_connected(&g->input.players, i))
      return;
   uint8_t data[5];
   fw_net_buffer_t b = {data, sizeof data};
   fw_net_put(&b, OPEN_SUPPLIES, 1);
   fw_net_put(&b, g->sim->m.run, 4);
   if (!fw_player_send_event(g->net, &g->input.players, i, data, b.pos))
      g->mp.rejected++;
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
   if (!g->connected || loading(g))
      return;
   if (c.ads)
      sight_angles(&c);
   Multiplayer *mp = &g->mp;
   Requests *q = &mp->outgoing;
   bool lobby = g->sim->m.phase == LOBBY;
   bool results = g->sim->m.phase >= WIN;
   if (results)
      c = (Cmd){.actions = c.actions & READY};
   bool changed = lobby && (c.role != mp->lastRole || c.avatar != mp->lastAvatar);
   if (changed || c.actions || c.slot || c.buy)
   {
      uint8_t context = lobby ? REQUEST_LOBBY : results ? REQUEST_RESULTS : REQUEST_PLAY;
      Request r = {g->sim->m.run, ++mp->requestId, context, c};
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
         if (w.stream.bad || !fw_players_send_host(g->net, &g->input.players, data, w.stream.pos))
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

static bool check_offline_sample(App *g, fw_alloc_t *frame)
{
   fw_alloc_tmp_t scratch = fw_alloc_tmp_begin(frame);
   App *before = fw_alloc_push_uninit_struct(frame, App);
   Level *level = fw_alloc_push_uninit_struct(frame, Level);
   if (!before || !level)
   {
      fw_alloc_tmp_end(&scratch);
      return false;
   }
   memcpy(before, g, sizeof *before);
   memcpy(level, g->level, sizeof *level);
   fw_game_t game = {.state = g};
   fw_game_network_sample_t full, again, tracks, idle, invalid;
   bool ok = gren_network_sample(&game, &full) && gren_network_sample(&game, &again) &&
             full.messages == 1 + SCENE_PAGES && full.bytes > FW_NET_PAYLOAD &&
             full.bytes == again.bytes && full.messages == again.messages &&
             full.updates_per_second == FW_TICK_RATE / (double)SEND_INTERVAL &&
             full.updates_per_second == 20 && again.updates_per_second == full.updates_per_second &&
             !memcmp(before, g, sizeof *before) && !memcmp(level, g->level, sizeof *level);
   // One footprint is a 14-byte game header, 16-byte record and datagram tag.
   g->level->tracks.marks.serial = 1;
   g->level->tracks.marks.marks[0] = (fw_surface_mark_t){.tick = g->sim->m.ticks, .pressure = 200};
   ok = ok && gren_network_sample(&game, &tracks) && tracks.bytes == full.bytes + 31 &&
        tracks.messages == full.messages + 1;
   g->level->tracks.marks.serial = 0;
   g->sim->m.shotPages = 0;
   ok = ok && gren_network_sample(&game, &idle) && idle.bytes < full.bytes &&
        idle.messages == full.messages - SHOT_PAGES;
   g->sim->m.powerTick = g->sim->m.ticks + 1;
   ok = ok && !gren_network_sample(&game, &invalid);
   memcpy(g->level, level, sizeof *level);
   memcpy(g, before, sizeof *before);
   fw_alloc_tmp_end(&scratch);
   if (!ok)
      fprintf(stderr, "Offline network size/purity check failed\n");
   else
      printf("Offline full update: %llu bytes in %llu messages, including scene data. PASS\n",
             (unsigned long long)full.bytes, (unsigned long long)full.messages);
   return ok;
}

// Exercise the wire format with all slots occupied. Run from the headless
// test before a network is opened so corruption and ordering are deterministic.
static bool check_wire(App *g, fw_alloc_t *frame)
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
   Match m = {.run = 7, .phase = PREP, .waves = 5, .count = MAXP};
   for (int i = 0; i < MAXP; i++)
   {
      Player *p = &m.player[i];
      *p = (Player){
          .in = 1,
          .joined = 1,
          .generation = 1,
          .avatar = i,
          .role = SUPPORT,
          .hp = 6,
          .stamina = 1,
          .pos = {i * 3.f, .91f, 2},
          .kills = i, .hits = i + 1, .shots = 17};
      for (int k = 0; k < 5; k++)
         p->gear[k] = equip(k + 1);
   }
   // Loading carries the wider participant masks before any enemies spawn.
   fw_match_load_t load = {.map = g->mapRevision, .run = m.run,
                           .required = (1u << MAXP) - 1, .loaded = 1, .remaining_ticks = FW_TICK_RATE};
   fw_net_message_t msg = {.tick = 100};
   size_t base = pack_frame(&m, 1, 0, false, NULL, msg.data);
   VERIFY(base && pack_frame(&m, 1, 0, false, &load, msg.data) == base + FW_MATCH_LOAD_BYTES);
   m.phase = WAVE;
   m.ticks = 91;
   m.wave = 5;
   for (int i = 0; i < ENEMIES; i++)
      m.enemy[i] = (Robot){.hp = 3, .kind = DRONE, .rest = 1.32f, .target = MAXP - 1, .pos = {36, .9, -36}};
   for (int i = 0; i < PROPS; i++)
      m.prop[i] = (Pose){{i, .5, -i}, {0, 0, 0, 1}};
   for (int i = 0; i < DROPS; i++)
      m.loot[i] = (Drop){.serial = i + 1, .pos = {i * .25f, .4, 0}, .gear = equip(SAW)};
   for (int i = 0; i < FIELDS; i++)
      m.area[i] = (Field){.serial = i + 1, .type = FIRE, .time = 3};
   m.bike = (Quad){.pitch = .234f, .roll = -.147f, .slip = .75f, .powering = true};
   m.upgrades |= EYE_CAPTURED;
   m.loot[0].gear = equip(EAGLE);
   m.deposits = 371;
   m.purchases = 12;
   m.lastBuyer = 8;
   m.lastItem = HEAL;
   m.player[1].revision = 700;
   m.player[2].load = .8f;
   m.player[2].gear[0].ammo = 5;
   m.player[3].throwTime = .36f;
   m.player[4].gear[0] = (Gear){.type = BENELLI, .ammo = 2, .shells = 7};
   m.player[4].load = .007f;
   // Late join during an outage. The host supplies the original edge tick.
   m.shotPages = 255;
   m.power = POWER_BREAKER;
   m.powerTick = m.ticks + 1;
   VERIFY(!pack_frame(&m, 1, 0, true, NULL, msg.data));
   m.powerTick = 64;
   msg.size = pack_frame(&m, 1, 0, true, NULL, msg.data);
   VERIFY(msg.size > 0 && msg.size <= FW_NET_PAYLOAD);
   printf("Full multiplayer snapshot: %zu/%d bytes\n", msg.size, FW_NET_PAYLOAD);
   msg.size--;
   snapshot(g, &msg, 1);
   VERIFY(!g->connected);
   msg.size++;
   snapshot(g, &msg, 1);
   VERIFY(g->connected && g->input.me == 1 && g->sim->m.player[9].avatar == 9);
   VERIFY(!g->sim->grid.powered && g->sim->m.powerTick == 64);
   VERIFY(g->sim->m.upgrades & EYE_CAPTURED);
   VERIFY(g->sim->m.enemy[39].kind == DRONE && g->sim->m.enemy[39].target == MAXP - 1);
   VERIFY(
       g->sim->m.bike.powering && fabsf(g->sim->m.bike.slip - .75f) < .01f && g->sim->m.bike.pitch == .234f &&
       g->sim->m.bike.roll == -.147f);
   VERIFY(
       g->sim->m.lastBuyer == 8 && g->sim->m.lastItem == HEAL && g->sim->m.purchases == 12 && g->sim->m.deposits == 371 &&
       self(g)->revision == 700);
   VERIFY(g->sim->m.enemy[39].rest == 1.32f && g->sim->m.enemy[39].pos.z == -36 && self(g)->gear[4].type == AK);
   VERIFY(!g->sim->m.player[2].gear[4].type && held(g->sim->m.player + 2)->type == PISTOL);
   VERIFY(held(&g->sim->m.player[2])->ammo == 1 && m.player[2].gear[0].ammo == 5);
   VERIFY(g->sim->m.player[3].throwTime == .36f && !held(&g->sim->m.player[3])->ammo);
   VERIFY(g->sim->m.player[4].load > 0 && held(&g->sim->m.player[4])->shells == 2);
   // A truncated datagram cannot advance the ring. Filling a hole
   // out of order must preserve the more recent contact.
   fw_surface_history_t *tracks = &g->level->tracks.marks;
   // Repeat after wrap. Repair the oldest live slot, then send the
   // preceding (stale) slot which must not replace the newest contact.
   const unsigned ends[] = {2, 2, 1, FW_SURFACE_MARKS + 2, 3, 2};
   for (unsigned i = 0; i < COUNT(ends); ++i)
   {
      Wire w = {{msg.data, sizeof msg.data, 0, false}, false};
      number(&w, TRACK_PACKET, 1);
      number(&w, m.run, 4);
      number(&w, 101, 4);
      number(&w, ends[i], 4);
      number(&w, 1, 1);
      fw_surface_mark_t mark = {.tick = m.ticks, .ax = -17, .bx = -17, .pressure = 200,
                                .brush = i == 2 || i > 3 ? SOLE : TREAD};
      track_mark(&w, &mark);
      msg.size = w.stream.pos - (i == 0);
      receive_objects(g, &msg);
      VERIFY(tracks->serial == (i >= 3 ? ends[3] : i ? 2u : 0u));
      if (i == 2)
         VERIFY(tracks->marks[0].ax == -17 && tracks->marks[0].pressure && tracks->marks[1].brush == TREAD);
   }
   VERIFY(!tracks->marks[0].pressure && tracks->marks[1].brush == TREAD && tracks->marks[2].pressure);
   tracks->serial = 0;
   Round rounds[SHOTS_PER_PAGE];
   for (int j = 0; j < SHOTS_PER_PAGE; ++j)
      rounds[j] = (Round){.serial = j + 1, .dir = {0, 0, -1}, .left = 50, .gun = PISTOL, .owner = 1};
   for (int i = 0; i < SCENE_PAGES; i++)
   {
      Wire w = {{msg.data, sizeof msg.data, 0, false}, false};
      number(&w, i, 1);
      number(&w, m.run, 4);
      number(&w, 101, 4);
      objects(&w, &m, i, rounds);
      VERIFY(!w.stream.bad);
      msg.size = w.stream.pos;
      receive_objects(g, &msg);
      VERIFY(g->mp.pages[i].tick == 101);
   }
   VERIFY(g->mp.target.prop[43].pos.z == -43 && g->sim->m.area[23].type == FIRE && g->sim->m.loot[127].gear.type == SAW);
   VERIFY(g->sim->m.loot[0].gear.type == EAGLE);
   VERIFY(check_offline_sample(g, frame));
   // The authority owns control bodies and physical survivor limbs.
   unsigned spare = LODGE_NODES - g->level->lodge.fixedCount + CONTROL_COUNT + LIMB_CAPACITY;
   VERIFY(fw_entity_registry_available(g->reg) == spare);
   for (unsigned j = 0; j < 4; j++)
   {
      unsigned slot = FALLS - 1;
      RobotFall f = {.tick = m.ticks, .serial = j == 2 ? 6 : 7, .slot = 9, .kind = HEAVY,
                     .pos = {1, 1, 1}, .hit = {1, 2, 1}, .impulse = {0, 0, 32}, .yaw = (float)j};
      Wire w = {{msg.data, sizeof msg.data, 0, false}, false};
      number(&w, FALL_PACKET, 1);
      number(&w, m.run, 4);
      number(&w, 101, 4);
      fall_event(&w, &slot, &f);
      VERIFY(!w.stream.bad);
      msg.size = w.stream.pos - (j == 3);
      receive_objects(g, &msg);
      VERIFY(g->sim->falls[slot].serial == 7 && !g->sim->falls[slot].yaw &&
             g->sim->falls[slot].impulse.z == 32);
   }
   // Repeated and older impulses must not wake a body a second time.
   for (unsigned j = 0; j < 4; ++j)
   {
      unsigned slot = FALL_IMPACTS - 1;
      FallImpact e = {.serial = j == 2 ? 6 : j == 3 ? 8 : 7, .tick = m.ticks, .kind = FALL_SHOT,
                      .origin = {1, 2, 3}, .delta = {j, 0, 4}};
      Wire w = {{msg.data, sizeof msg.data, 0, false}, false};
      number(&w, IMPACT_PACKET, 1);
      number(&w, m.run, 4);
      number(&w, 101, 4);
      impact_event(&w, &slot, &e);
      VERIFY(!w.stream.bad);
      msg.size = w.stream.pos - (j == 3);
      receive_objects(g, &msg);
      VERIFY(g->sim->impacts[slot].serial == 7 && !g->sim->impacts[slot].delta.x);
   }
   VERIFY(attack_owner(g, g->sim->pool.shots[255], ENTITY_SHOT) == 1);
   VERIFY(!fw_entity_lookup(g->reg, g->sim->botId[0]).navigation);
   VERIFY(!fw_entity_lookup(g->reg, g->sim->pawn[0]).body);
   Id stable = g->sim->pool.drops[0], retired = g->sim->pool.drops[DROPS - 1];
   // Same slot, same item, same birth tick. Reject damaged, reordered and
   // wrong-run updates before replacing the old generation.
   m.loot[DROPS - 1].serial++;
   m.loot[DROPS - 1].pos.z = 2;
   Wire page = {{msg.data, sizeof msg.data, 0, false}, false};
   number(&page, SHOT_PAGE - 1, 1);
   number(&page, m.run, 4);
   number(&page, 102, 4);
   objects(&page, &m, SHOT_PAGE - 1, NULL);
   VERIFY(!page.stream.bad);
   msg.size = page.stream.pos - 1;
   receive_objects(g, &msg);
   VERIFY(g->sim->pool.drops[DROPS - 1].value == retired.value);
   msg.size++;
   msg.data[8] = 100;
   receive_objects(g, &msg);
   VERIFY(g->sim->pool.drops[DROPS - 1].value == retired.value);
   msg.data[8] = 102;
   msg.data[4] = 6;
   receive_objects(g, &msg);
   VERIFY(g->sim->pool.drops[DROPS - 1].value == retired.value);
   msg.data[4] = 7;
   receive_objects(g, &msg);
   VERIFY(!fw_entity_lookup(g->reg, retired).object && g->sim->m.loot[DROPS - 1].pos.z == 2);
   VERIFY(g->sim->pool.drops[0].value == stable.value);
   Id oldShot = g->sim->pool.shots[0];
   m.shotPages = 0;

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
   for (int i = 0; i < MAXP; i++)
   {
      const Player *p = g->sim->m.player + i;
      VERIFY(p->kills == i && p->hits == i + 1 && p->shots == 17);
   }
   m.player[1].pos = self(g)->pos;
   m.player[1].shots++;
   held(&m.player[1])->ammo--;
   msg.tick++;
   msg.acknowledged = 1;
   m.power = POWER_GENERATOR;
   msg.size = pack_frame(&m, 1, 0, true, NULL, msg.data);
   snapshot(g, &msg, 1);
   VERIFY(!g->sim->grid.powered && g->sim->m.power == POWER_GENERATOR && g->sim->m.powerTick == 64);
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
   VERIFY(input.size == 10 && gameplay_message(&input));
   input.size--;
   VERIFY(!gameplay_message(&input));
   host_command(g, 1, &input);
   VERIFY(!g->input.host.input[1]);
   input.size++;
   host_command(g, 1, &input);
   apply_command(g, 1);
   VERIFY(g->sim->cmd[1].move == -1 && g->sim->cmd[1].strafe == 1 && g->sim->cmd[1].fire);
   VERIFY(!g->sim->cmd[1].buy && !g->sim->cmd[1].actions);
   g->sim->now += 16;
   host_command(g, 1, &input);
   apply_command(g, 1);
   VERIFY(!g->sim->cmd[1].move && !g->sim->cmd[1].fire);
   Request push = {.run = m.run, .id = 123, .cmd = {.actions = SHOVE | DROP_WEAPON | FREE, .toss = 1}};
   data = (Wire){{input.data, sizeof input.data, 0, false}, false};
   request(&data, &push);
   input.kind = FW_NET_EVENT;
   input.size = data.stream.pos;
   VERIFY(gameplay_message(&input));
   input.size++;
   VERIFY(!gameplay_message(&input));
   host_command(g, 1, &input);
   VERIFY(!g->input.host.requests[1].count);
   input.size--;
   GuestMessage received_action;
   VERIFY(read_guest_message(&input, &received_action) == ACTION_REQUEST);
   VERIFY(received_action.action.cmd.actions == (SHOVE | DROP_WEAPON) && received_action.action.cmd.toss);
   Effect mark = {v(-2, 1.3f, -14.84f), v(0, 0, 1), FX_MOLOTOV, S_MOLOTOV}, received = {0};
   data = (Wire){{input.data, sizeof input.data, 0, false}, false};
   visual(&data, &mark);
   Wire reader = {{input.data, data.stream.pos, 0, false}, true};
   visual(&reader, &received);
   VERIFY(fw_net_done(reader.stream) && received.kind == FX_MOLOTOV && received.sound == S_MOLOTOV);
   VERIFY(received.a.z == mark.a.z && received.b.z == 1);
   Requests *q = &g->input.host.requests[1];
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
   m.power = POWER_RESTORED;
   m.powerTick = m.ticks;
   msg.size = pack_frame(&m, 1, 0, true, NULL, msg.data);
   snapshot(g, &msg, 1);  // Repeated stamp must not change the active grid.
   VERIFY(!g->sim->grid.powered);
   msg.tick++;
   snapshot(g, &msg, 1);
   VERIFY(g->sim->grid.powered && g->sim->m.powerTick == m.ticks);
   drain_removals(g);
   VERIFY(!fw_entity_lookup(g->reg, oldShot).object && !g->sim->pool.live[0]);
   Id seat = g->sim->pawn[9], bike = g->sim->atv;
   m.player[9].in = 0;
   msg.tick++;
   msg.size = pack_frame(&m, 1, 0, true, NULL, msg.data);
   snapshot(g, &msg, 1);
   const PlayerLinks *links = player_links(g, 9);
   VERIFY(g->sim->pawn[9].value == seat.value && links && !links->active);
   m.player[9].in = 1;
   m.player[9].generation++;
   g->sim->gait[9].speed = 4;
   g->mp.actions[9].reload.active = true;
   msg.tick++;
   msg.size = pack_frame(&m, 1, 0, true, NULL, msg.data);
   snapshot(g, &msg, 1);
   links = player_links(g, 9);
   VERIFY(!fw_entity_lookup(g->reg, seat).object && links && links->active);
   VERIFY(!g->sim->gait[9].speed && !g->mp.actions[9].reload.active);
   VERIFY(!len(sub(g->sim->gait[9].last, g->sim->m.player[9].pos)));
   VERIFY(g->sim->atv.value == bike.value);
   m.run++;
   m.power = POWER_MAINS;
   m.powerTick = 0;
   m.player[1].kills = m.player[1].hits = m.player[1].shots = 0;
   msg.tick++;
   msg.size = pack_frame(&m, 1, 0, true, NULL, msg.data);
   snapshot(g, &msg, 1);
   VERIFY(g->sim->grid.powered && !g->sim->m.powerTick);
   VERIFY(!self(g)->kills && !self(g)->hits && !self(g)->shots);
   VERIFY(!g->mp.prediction.feedbackCount && !g->mp.pages[0].tick && !g->sim->m.loot[1].gear.type);
   VERIFY(!fw_entity_lookup(g->reg, stable).object && !fw_entity_lookup(g->reg, bike).object);
   VERIFY(fw_entity_registry_available(g->reg) == BULLETS + DROPS + FIELDS + spare);

   // A reservation from the lobby is not a participant in a finished
   // round. Its guest can see results without getting a synthetic pawn.
   m.phase = ENDED;
   m.player[1] = (Player){0};
   m.count--;
   msg.tick++;
   msg.size = pack_frame(&m, 1, 0, true, NULL, msg.data);
   snapshot(g, &msg, 1);
   VERIFY(g->connected && g->sim->m.phase == ENDED && !g->sim->pawn[1].value);
   VERIFY(arrive(g, 1, true) && !self(g)->joined && !self(g)->in);
   VERIFY(receives_frame(&g->sim->m, 1));
   seat = g->sim->pawn[9];
   drop_player(g, 9, false);
   VERIFY(arrive(g, 9, true) && g->sim->m.player[9].in);
   VERIFY(g->sim->pawn[9].value == seat.value && g->sim->m.player[9].kills == m.player[9].kills);
   drop_player(g, 9, true);
   VERIFY(g->sim->m.player[9].joined && g->sim->pawn[9].value == seat.value);

   // Missing components and repeated retirement are harmless, even
   // when an earlier request has already queued the same generation.
   VERIFY(fw_entity_request_destroy(g->reg, seat));
   VERIFY(fw_entity_request_destroy(g->reg, g->sim->atv));
   VERIFY(fw_entity_request_destroy(g->reg, g->sim->botId[0]));
   VERIFY(!player_links(g, 9));
   sync_actors(g);
   retire_player(g, 9);
   retire_player(g, 9);
   VERIFY(!g->sim->pawn[9].value && !fw_entity_lookup(g->reg, seat).object);

   // A delayed results vote must neither start the next game nor apply
   // the previous game's queued actions. No human means no automatic start.
   g->guest = false;
   g->opts.shared = g->opts.host = g->opts.headless = true;
   VERIFY(fw_players_init(&g->input.players, MAXP, FW_PLAYERS_HOST));
   Match *room = &g->sim->m;
   room->player[0] = (Player){0};
   VERIFY(!crew_lobby(g, true).start);
   g->input.players.roster.slots[2] = (fw_player_t){.id = 3, .slot = 2};
   g->input.players.roster.slots[3] = (fw_player_t){.id = 4, .slot = 3};
   Request vote = {.run = room->run, .id = 1, .context = REQUEST_RESULTS, .cmd.actions = READY};
   data = (Wire){{input.data, sizeof input.data, 0, false}, false};
   request(&data, &vote);
   input.size = data.stream.pos;
   VERIFY(gameplay_message(&input));
   host_command(g, 2, &input);
   apply_command(g, 2);
   VERIFY(g->sim->cmd[2].actions == READY);
   g->sim->oldphase = room->phase;
   simulate(g);
   VERIFY(room->player[2].ready && room->phase == ENDED && !crew_lobby(g, false).start);
   g->input.players.roster.slots[3].flags = FW_PLAYER_RESERVED;
   VERIFY(crew_lobby(g, false).start);
   room->phase = LOBBY;
   VERIFY(!current(g, vote));
   vote.context = REQUEST_LOBBY;
   VERIFY(current(g, vote));
   room->phase = PREP;
   VERIFY(!current(g, vote));

   // The same decoder admits private replay events and live replies. A
   // sender cannot acknowledge a different slot or a retired load.
   fw_match_flow_t *flow = &g->input.flow;
   fw_match_flow_reset(flow);
   fw_lobby_t lobby = {0};
   lobby.spectators[0] = g->input.players.local;
   VERIFY(fw_match_flow_begin(flow, &g->input.players, &lobby, room->run, g->mapRevision, 20));
   VERIFY(flow->load.required == (1u << 2) && !playing(g));
   fw_match_reply_t reply = {.map = g->mapRevision, .run = room->run - 1, .success = true};
   input = (fw_net_message_t){.kind = FW_NET_EVENT, .size = FW_MATCH_REPLY_BYTES};
   fw_net_buffer_t stream = {.data = input.data, .size = input.size};
   fw_match_reply_write(&stream, reply);
   VERIFY(fw_net_done(stream) && gameplay_message(&input));
   host_command(g, 2, &input);
   VERIFY(!flow->load.loaded);
   stream.pos = 0;
   reply.run++;
   fw_match_reply_write(&stream, reply);
   input.size--;
   VERIFY(!gameplay_message(&input));
   input.size++;
   input.data[input.size - 1] = 2;
   VERIFY(!gameplay_message(&input));
   input.data[input.size - 1] = 1;
   host_command(g, 3, &input);
   VERIFY(!flow->load.loaded && !fw_match_flow_tick(flow, &g->input.players));
   host_command(g, 2, &input);
   VERIFY(fw_match_flow_tick(flow, &g->input.players) && playing(g));
   VERIFY(!fw_match_flow_tick(flow, &g->input.players));
#undef VERIFY
   return true;
}
bool network_checks(const App *host)
{
   App *g = test_app(host->game->frame);
   if (!g)
      return false;
   g->map = host->map;
   g->lighting = host->lighting;
   g->guest = true;
   g->reg = fw_entity_registry_create_with_groups(host->game->frame, ENTITY_CAPACITY, 1);
   bool ok = g->reg && grid_bind(g) && check_wire(g, host->game->frame);
   if (g->reg)
      fw_entity_registry_close(g->reg);
   return ok;
}
