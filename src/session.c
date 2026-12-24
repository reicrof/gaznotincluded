#include "grenville.h"
#include <zlib.h>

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
   S(c->actions);
   VALID(
       abs(c->move) <= 1 && abs(c->strafe) <= 1 && fabsf(c->pitch) <= 1.55 && (unsigned)c->role < 3 &&
       (unsigned)c->avatar < 10);
   c->actions &= USE | BASH | JUMP | RELOAD | DOWN | UP | DROP | READY | CANCEL;
}
static void state(Wire *b, Match *m)
{
   m->run = number(b, m->run, 4);
   m->ticks = number(b, m->ticks, 4);
   I(m->phase);
   I(m->wave);
   I(m->waves);
   I(m->count);
   S(m->clock);
   I(m->power);
   S(m->balance);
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
      P(p->pos);
      F(p->yaw);
      F(p->pitch);
      F(p->stamina);
      F(p->kick);
      F(p->load);
      F(p->charge);
      F(p->throwTime);
      F(p->flash);
      F(p->hitDir);
      F(p->swipe);
      S(p->kills);
      S(p->hits);
      S(p->shots);
      I(p->sel);
      I(p->hold);
      I(p->seat);
      I(p->aim);
      I(p->action);
      I(p->target);
      I(p->walk);
      VALID((unsigned)p->sel < 5 && (unsigned)p->action <= ACT_EXIT);
      for (int j = 0; j < 5; j++)
         gear(b, p->gear + j);
   }
   if (!m->phase)
      return;
   P(m->bike.pos);
   F(m->bike.yaw);
   F(m->bike.speed);
   for (int j = 0; j < 2; j++)
   {
      I(m->bike.seats[j]);
   }
   for (int j = 0; j < PROPS; j++)
   {
      Pose *p = &m->prop[j];
      P(p->pos);
      for (int k = 0; k < 4; k++)
      {
         F(p->q[k]);
      }
   }
   for (int j = 0; j < ENEMIES; j++)
   {
      Robot *r = &m->enemy[j];
      I(r->hp);
      if (!r->hp)
         continue;
      P(r->pos);
      I(r->kind);
      F(r->yaw);
      F(r->timer);
      F(r->flash);
      I(r->target);
      VALID((unsigned)r->kind <= DRONE && (unsigned)r->target < MAXP);
   }
   for (int j = 0; j < DROPS; j++)
   {
      Drop *d = &m->loot[j];
      gear(b, &d->gear);
      if (d->gear.type)
      {
         P(d->pos);
         I(d->armed);
      }
   }
   for (int j = 0; j < FIELDS; j++)
   {
      Field *f = &m->area[j];
      I(f->type);
      if (f->type)
      {
         F(f->time);
         P(f->pos);
      }
   }
}
static void visual(Wire *b, Effect *e)
{
   P(e->a);
   P(e->b);
   I(e->kind);
   e->sound = (int8_t)number(b, e->sound, 1);
   VALID(e->sound < 12 && e->kind <= 6);
}
void close_net(App *g)
{
   if (g->net)
      fw_net_disconnect(g->net);
   g->net = NULL;
   g->guest = false;
   g->connected = false;
   g->me = g->filled = 0;
   memset(g->peers, 0, sizeof g->peers);
   memset(g->cmd, 0, sizeof g->cmd);
}
bool network(App *g)
{
   close_net(g);
   Launch *o = &g->opts;
   fw_net_config_t cfg = {
       .protocol = 0x474e4905,
       .capacity = MAXP - 1,
       .roots = o->roots ? o->roots : "assets/network/directory.pem",
       .directory = {"fieldwork.mynetgear.com", 42001, NULL},
       .route = o->relay && g->guest ? FW_NET_ROUTE_RELAY : FW_NET_ROUTE_AUTO};
   g->guest = o->connect || o->code;
   if (o->connect || o->cert)
   {
      cfg.directory = (fw_net_endpoint_t){0};
      cfg.route = FW_NET_ROUTE_DIRECT;
      cfg.endpoint = (fw_net_endpoint_t){
          o->connect    ? o->connect
          : o->autoPlay ? "127.0.0.1"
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
void emit(App *g, Effect e)
{
   if (!g->net || g->guest)
      return;
   uint8_t data[48];
   Wire w = {{data, sizeof data, 0, false}, false};
   visual(&w, &e);
   for (int i = 1; i < MAXP; i++)
      if (g->peers[i])
         fw_net_send_datagram(g->net, g->peers[i], data, w.stream.pos);
}
void transmit(App *g)
{
   if (!g->net || g->guest || g->now % 3)
      return;
   bool any = false;
   for (int i = 1; i < MAXP; i++)
      any |= g->peers[i] != 0;
   if (!any)
      return;
   Match copy = g->m;
   unsigned char raw[24576], zip[26000], chunk[1024];
   Wire b = {{raw, sizeof raw, 0, false}, false};
   state(&b, &copy);
   uLongf size = sizeof zip;
   if (b.stream.bad || compress2(zip, &size, raw, b.stream.pos, 1) != Z_OK)
      return;
   for (int i = 1; i < MAXP; i++)
      if (g->peers[i])
      {
         for (unsigned off = 0; off < size; off += 1022)
         {
            int n = fminf(1022, size - off);
            chunk[0] = i;
            chunk[1] = (off == 0 ? 1 : 0) | (off + n == size ? 2 : 0);
            memcpy(chunk + 2, zip + off, n);
            if (!fw_net_send_event(g->net, g->peers[i], chunk, n + 2))
               break;
         }
      }
}
static void snapshot(App *g, fw_net_message_t *e)
{
   if (e->size < 3 || e->data[0] >= MAXP || !e->data[0])
      return;
   if (e->data[1] & 1)
      g->filled = 0;
   if (g->filled + e->size - 2 > sizeof g->packet)
      return;
   memcpy(g->packet + g->filled, e->data + 2, e->size - 2);
   g->filled += e->size - 2;
   if (!(e->data[1] & 2))
      return;
   unsigned char raw[24576];
   uLongf size = sizeof raw;
   if (uncompress(raw, &size, g->packet, g->filled) != Z_OK)
      return;
   Wire b = {{raw, size, 0, false}, true};
   Match next = {0};
   state(&b, &next);
   if (!fw_net_done(b.stream))
      return;
   if (next.run != g->m.run || next.phase != g->m.phase)
   {
      if (!next.phase || !g->m.phase || next.run != g->m.run)
      {
         g->m.debug = next.debug;
         build_lodge(g, next.count);
         memset(g->fx, 0, sizeof g->fx);
      }
   }
   if (!next.phase)
      memcpy(next.prop, g->m.prop, sizeof next.prop);
   g->m = next;
   g->me = e->data[0];
   g->connected = true;
}
void receive(App *g)
{
   if (!g->net)
      return;
   fw_net_update(g->net);
   fw_net_message_t e;
   while (fw_net_poll(g->net, &e))
   {
      Wire w = {{e.data, e.size, 0, false}, true};
      if (g->guest)
      {
         if (e.kind == FW_NET_JOIN || e.kind == FW_NET_RESUMED)
            g->peers[0] = e.peer;
         if (e.kind == FW_NET_EVENT)
            snapshot(g, &e);
         if (e.kind == FW_NET_DATAGRAM)
         {
            Effect fx = {0};
            visual(&w, &fx);
            if (fw_net_done(w.stream))
               effect(g, fx);
         }
         if (e.kind == FW_NET_LOST)
            g->connected = false;
         continue;
      }
      int i = 1;
      while (i < MAXP && g->peers[i] != e.peer)
         i++;
      if (i == MAXP && e.kind == FW_NET_JOIN && g->m.phase == LOBBY)
      {
         for (i = 1; i < MAXP && g->peers[i]; i++)
         {
         }
         if (i < MAXP)
         {
            g->peers[i] = e.peer;
            g->cmd[i] = (Cmd){0};
            g->m.player[i] = (Player){.in = 1, .joined = 1};
         }
      }
      if (i >= MAXP)
         continue;
      Player *p = g->m.player + i;
      if (e.kind == FW_NET_RESUMED && p->joined)
         p->in = 1;
      if (e.kind == FW_NET_LEFT || e.kind == FW_NET_LOST)
      {
         g->cmd[i] = (Cmd){0};
         p->ready = p->hold = 0;
         p->load = p->charge = p->throwTime = 0;
         if (e.kind == FW_NET_LEFT)
            g->peers[i] = 0;
         p->in = 0;
         if (p->seat)
         {
            g->m.bike.seats[p->seat - 1] = 0;
            p->seat = 0;
         }
         if (playing(g))
         {
            p->hp = 0;
            fw_entity_teleport(g->reg, g->pawn[i], v(-48, -6, i), &ZERO);
         }
         if (e.kind == FW_NET_LEFT)
         {
            if (!g->m.phase)
               *p = (Player){0};
         }
      }
      if (e.kind == FW_NET_EVENT)
      {
         Cmd c = {0};
         command(&w, &c);
         if (!fw_net_done(w.stream))
            continue;
         c.actions |= g->cmd[i].actions;
         if (!c.slot)
            c.slot = g->cmd[i].slot;
         if (!c.buy)
            c.buy = g->cmd[i].buy;
         g->cmd[i] = c;
      }
   }
   fw_net_stats_t stats = fw_net_stats(g->net, 0);
   if (stats.state == FW_NET_FAILED)
   {
      fprintf(stderr, "Session failed: %s\n", stats.reason);
      message(g, stats.reason);
      close_net(g);
      g->m = (Match){0};
      lobby(g);
      go(g, HOME);
      if (g->opts.headless)
         fw_game_exit(g->game, 2);
   }
}
void send_cmd(App *g, Cmd c)
{
   if (!g->guest)
   {
      g->cmd[0] = c;
      return;
   }
   if (!g->connected || (!(c.actions || c.slot || c.buy) && g->now % 2))
      return;
   uint8_t data[64];
   Wire w = {{data, sizeof data, 0, false}, false};
   command(&w, &c);
   if (!fw_net_send_event(g->net, g->peers[0], data, w.stream.pos))
      message(g, "Waiting for host");
}
