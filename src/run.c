#include "grenville.h"

static void name_player(App *g, int i)
{
   fw_players_t *r = &g->input.players;
   const fw_player_t *p = fw_player_at(&r->roster, i);
   if (!p || r->role == FW_PLAYERS_GUEST)
      return;
   bool bot = p->flags & FW_PLAYER_BOT;
   if (!bot && (i || g->opts.hostViewer))
      return;
   if (!bot && g->input.chosen.utf8[0])
   {
      r->roster.slots[i].name = g->input.chosen;
      return;
   }
   for (int n = i + 1; n <= i + 1 + MAXP; ++n)
   {
      char label[FW_PLAYER_NAME];
      int bytes = snprintf(label, sizeof label, "%02d %s", n, faces[g->sim->m.player[i].avatar]);
      fw_name_t value;
      if (bytes < 1 || (size_t)bytes >= sizeof label || !fw_name_set(&value, label, bytes))
         return;
      bool taken = false;
      for (unsigned j = 0; bot && j < r->capacity; ++j)
         if (j != (unsigned)i && r->roster.slots[j].id && fw_name_equal(&value, &r->roster.slots[j].name))
            taken = true;
      if (!taken)
      {
         r->roster.slots[i].name = value;
         return;
      }
   }
}

void lobby(App *g)
{
   fw_match_flow_reset(&g->input.flow);
   release_world(g);
   memset(g->sim->round, 0, sizeof g->sim->round);
   g->sim->lastSpawn = 0;
   fw_effects_clear(g->game->level);
   fw_particles_clear(g->game->level);
   fw_decals_clear(g->game->level);
   fw_players_clear_bots(&g->input.players);
   Player old[MAXP];
   Match *m = &g->sim->m;
   memcpy(old, m->player, sizeof old);
   unsigned id = m->run;
   // The viewer replays the recorded control seat, regardless of its own display.
   bool controlOnly = g->opts.hostViewer ? !old[0].joined : dedicated(g);
   *m = (Match){.waves = g->input.local.waves, .run = id, .debug = m->debug};
   for (int i = 0; i < MAXP; i++)
   {
      const fw_player_t *player = fw_player_at(&g->input.players.roster, i);
      if ((!i && controlOnly) || !player || (player->flags & FW_PLAYER_RESERVED))
         continue;
      bool local = player->id == g->input.players.local;
      m->player[i] = (Player){.in = 1, .joined = 1,
          .role = local ? g->input.local.role : old[i].role,
          .avatar = local ? g->input.local.avatar : old[i].avatar};
      name_player(g, i);
   }
   update_lock(g);
   grid_sync(g);
   build_lodge(g, 1);
}
static Player starter(int role, int avatar, int bot)
{
   Player p = {.in = 1, .joined = 1, .bot = bot, .role = role, .avatar = avatar, .stamina = 1};
   p.hp = maxhp(&p);
   give(&p, equip(role == ASSAULT ? AXE : role == SUPPORT ? PISTOL : FIELD));
   if (role != SUPPORT)
      give(&p, equip(FRAG));
   if (role != ASSAULT)
      give(&p, equip(FIRE));
   return p;
}
// Reuse the grounded hall spawns when the chassis is entirely surrounded.
// The authored floor below a spawn stays in place even if a prop covers it.
V arrival_point(App *g, int i)
{
   for (int j = 0; j < 100; j++)
   {
      V candidate = j < MAXP ? g->map->spawn[(i + j) % MAXP] : v((j % 9 - 4) * 1.2f, .93f, 1.2f * (j / 9 - 5));
      if (len(flat(sub(candidate, g->sim->m.bike.pos))) > 1.8f && standing_space(g, &candidate, i))
      {
         return candidate;
      }
   }
   return g->map->spawn[i];
}
// The original roster fixes the lodge and wave sizes for this run.
// Only an authenticated resume of this seat can reuse its inventory.
bool arrive(App *g, int i, bool returning)
{
   Match *m = &g->sim->m;
   Player *p = &m->player[i];
   // A lobby reservation can outlive an entire round. Only participants
   // may reclaim a pawn or a place on the finished scoreboard.
   if (m->phase >= WIN)
   {
      p->in = returning && p->joined;
      return true;
   }
   Player previous = *p;
   if (!returning || !p->joined)
   {
      uint16_t generation = p->generation + 1;
      *p = starter(SUPPORT, i, 0);
      p->generation = generation ? generation : 1;
   }
   p->in = 1;
   if (playing(g))
   {
      p->pos = arrival_point(g, i);
      p->hp = m->phase == WAVE ? 0 : maxhp(p);
      p->flash = p->jump = p->swipe = p->kick = p->cool = p->shield = p->gripTime = 0;
      p->blocked = p->aim = p->action = p->gripTarget = p->throwTarget = 0;
      if (!place_pawn(g, i))
      {
         *p = previous;
         return false;
      }
      g->sim->teleports |= 1u << i;
      gren_mark(g, MARK_SPAWN, CREW + i, p->generation, p->pos);
      memset(g->mp.pages, 0, sizeof g->mp.pages);
   }
   name_player(g, i);
   g->sim->cmd[i] = (Cmd){.role = p->role, .avatar = p->avatar};
   return true;
}
// This part can run on an unpublished level with no live transport, audio or UI.
bool build_round(App *g, fw_alloc_t *level)
{
   Match *m = &g->sim->m;
   Player roster[MAXP];
   memcpy(roster, m->player, sizeof roster);
   int remaining = m->debug ? m->bots : 0;
   while (remaining-- > 0)
   {
      const fw_player_t *bot = fw_players_add_bot(&g->input.players, NULL);
      if (!bot)
         break;
      roster[bot->slot] = (Player){.bot = 1, .in = 1, .joined = 1, .role = SUPPORT, .avatar = bot->slot};
   }
   *m = (Match){
       .phase = PREP, .waves = m->waves, .debug = m->debug, .run = m->run + 1, .clock = 3600, .bike.pos = {0, .56, 21}};
   g->sim->lastSpawn = 0;
   memset(g->input.host.continuous, 0, sizeof g->input.host.continuous);
   memset(g->sim->round, 0, sizeof g->sim->round);
   memset(g->sim->fx, 0, sizeof g->sim->fx);
   fw_effects_clear(level);
   fw_particles_clear(level);
   fw_decals_clear(level);
   for (int i = 0; i < MAXP; i++)
      if (roster[i].in)
      {
         Player *p = &m->player[i];
         int j = m->count++;
         m->bots += roster[i].bot;
         *p = starter(roster[i].role, roster[i].avatar, roster[i].bot);
         name_player(g, i);
         p->generation = 1;
         p->pos = g->map->spawn[j];
      }
   update_lock(g);
   grid_sync(g);
   build_lodge(g, m->count);
   return build_world(g, level);
}

static void publish_round(App *g)
{
   Match *m = &g->sim->m;
   memset(g->sim->cameras, 0, sizeof g->sim->cameras);
   fw_game_match_begin(g->game, match_version(g));
   mark_objective(g);
   for (int i = 0; i < MAXP; ++i)
      if (m->player[i].in)
         gren_mark(g, MARK_SPAWN, CREW + i, m->player[i].generation, m->player[i].pos);
   if (m->debug)
      for (int i = 1; i <= APPLE; i++)
         drop_item(g, equip(i), v(-4 + (i - 1) % 6 * 1.25, 1.12, -4 - (i - 1) / 6 * 1.45), ZERO, -1, false);
   fw_game_reset_timing(g->game);
}
void start(App *g)
{
   if (!build_round(g, g->game->level))
   {
      lobby(g);
      message(g, "Could not create the match");
      return;
   }
   load_round(g);
}

bool can_start_wave(const Match *m)
{
   return m->phase == PREP || m->phase == BREAK;
}

bool begin_wave(App *g)
{
   Match *m = &g->sim->m;
   if (!can_start_wave(m))
      return false;
   m->phase = WAVE;
   m->clock = 0;
   m->wave++;
   mark_objective(g);
   memset(m->bike.contact, 0, sizeof m->bike.contact);
   memset(m->bike.cooldown, 0, sizeof m->bike.cooldown);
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
      gren_mark(g, MARK_SPAWN, ROBOTS + i, m->wave + 1, m->enemy[i].pos);
   }
   return true;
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
   Player *p = &g->sim->m.player[i];
   Cmd *c = &g->sim->cmd[i];
   p->yaw = c->yaw;
   p->pitch = c->pitch;
   if (p->seat)
   {
      float heading = g->sim->m.bike.yaw + (p->seat == 2 ? PI : 0);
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
      cue(g, p->pos, p->pos, 0, is_weapon(held(p)->type) ? S_DRAW : S_LOWER);
   }
   if (!c->fire)
      p->blocked = 0;
   if ((c->actions & (BASH | RELOAD | USE | CANCEL)) || c->slot)
   {
      p->blocked = c->fire;
      p->charge = 0;
   }
   if (c->actions & CANCEL)
   {
      p->charge = 0;
      if (held(p)->type == APPLE)
         p->load = 0;
   }
   interact(g, i);
   if (!(c->actions & DROP_WEAPON))
      weapons(g, i);
   if (p->seat)
      return;
   V speed = mul(walk_velocity(p, c), ground_speed(g->level, p->pos));
   speed.y = fw_entity_velocity(g->reg, g->sim->pawn[i]).y;
   fw_solid_contacts_t contacts = fw_body_solid_contacts(body(g, g->sim->pawn[i]));
   for (unsigned j = 0; j < contacts.count; j++)
      if (contacts.items[j].normal.y > .62f && !p->jump && (c->actions & JUMP))
      {
         cue(g, p->pos, p->pos, 0, S_JUMP);
         speed.y = sqrtf(-2 * fw_physics_gravity(g->level->world).y);
         p->jump = .25;
      }
   fw_entity_set_velocity(g->reg, g->sim->pawn[i], speed);
}
// Helpers use the ordinary player commands and can be downed and revived.
static void companion(App *g, int i)
{
   Player *p = g->sim->m.player + i;
   Cmd *c = g->sim->cmd + i;
   *c = (Cmd){.role = SUPPORT};
   if (!p->hp)
      return;
   V target = p->pos;
   float best = 1e5;
   bool assist = false;
   for (int j = 0; j < MAXP; j++)
   {
      Player *friend = g->sim->m.player + j;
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
         Robot *r = &g->sim->m.enemy[j];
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
         if ((g->sim->m.ticks + i) % 22 == 0)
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
   Match *m = &g->sim->m;
   int action = g->input.debugCmd;
   g->input.debugCmd = 0;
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
// Match already stores the replicated votes and phase. Project them onto
// Fieldwork identities without a second copy in checkpoints or on the wire.
static fw_lobby_t crew_room(const App *g)
{
   const Simulation *s = g->sim;
   fw_lobby_t room = {0};
   for (int i = 0; i < MAXP; ++i)
   {
      const fw_player_t *player = fw_player_at(&g->input.players.roster, i);
      if (!player)
         continue;
      const Player *p = &s->m.player[i];
      // Exclude the headless control seat and nonparticipants watching results.
      if (!p->in)
         room.spectators[i] = player->id;
      else if (p->ready)
         room.ready[i] = player->id;
   }
   return room;
}

fw_lobby_status_t crew_lobby(const App *g, bool start_requested)
{
   fw_lobby_t room = crew_room(g);
   return fw_lobby_evaluate(&room, &g->input.players, start_requested);
}

// The world is built, but no physics, input, match recording or wave clocks
// run until every participating client has built the same scene.
void load_round(App *g)
{
   Simulation *s = g->sim;
   fw_lobby_t room = crew_room(g);
   if (!fw_match_flow_begin(&g->input.flow, &g->input.players, &room, s->m.run, g->mapRevision, 30 * FW_TICK_RATE))
   {
      lobby(g);
      message(g, "Could not start the round");
      return;
   }
   if (s->m.player[0].in)
      fw_match_flow_reply(&g->input.flow, g->input.players.local,
                          (fw_match_reply_t){.run = s->m.run, .map = g->mapRevision, .success = true});
   update_lock(g);
   advance_loading(g);
}

void report_load_failure(App *g)
{
   const Match *m = &g->sim->m;
   const char *why = m->loadFailure == FW_MATCH_LOAD_TIMEOUT ? "Loading timed out" :
                     m->loadFailure == FW_MATCH_PLAYER_LOST ? "Player disconnected" : "Map load failed";
   char notice[96];
   snprintf(notice, sizeof notice, "%s (player %02d). Back to the lobby.", why, m->failedSlot + 1);
   fprintf(stderr, "Round %u: %s\n", m->run, notice);
   message(g, notice);
}

void advance_loading(App *g)
{
   Simulation *s = g->sim;
   if (fw_match_flow_tick(&g->input.flow, &g->input.players))
   {
      // Resumed nonparticipants follow the normal late join rules. Only now
      // can arrive() place a pawn in the active physics world.
      for (int i = 1; i < MAXP; ++i)
         if (!s->m.player[i].in && fw_player_connected(&g->input.players, i) && !arrive(g, i, true))
         {
            lobby(g);
            message(g, "Could not place a returning player");
            return;
         }
      update_lock(g);
      publish_round(g);
   }
   else if (g->input.flow.stage == FW_MATCH_STAGE_CANCELLED)
   {
      fw_match_failure_t failure = g->input.flow.failure;
      int slot = 0;
      for (int i = 0; i < MAXP; ++i)
         if (g->input.flow.participants[i] == g->input.flow.blocked_by)
            slot = i;
      lobby(g);
      s->m.loadFailure = failure;
      s->m.failedSlot = slot;
      go(g, ROOM);
      report_load_failure(g);
   }
}

static bool crew_ready(App *g, bool results)
{
   for (int i = 1; i < MAXP; ++i)
   {
      Player *p = &g->sim->m.player[i];
      if (p->in && !p->bot && (g->sim->cmd[i].actions & READY))
         p->ready = !p->ready;
   }
   fw_lobby_status_t room = crew_lobby(g, g->sim->cmd[0].actions & GO);
   // An empty dedicated room can leave results, but never start a match.
   return room.start || (results && !room.players);
}

void simulate(App *g)
{
   Match *m = &g->sim->m;
   Cmd *h = g->sim->cmd;
   if (m->phase == LOBBY)
   {
      for (int i = 0; i < MAXP; i++)
         if (m->player[i].in)
         {
            Cmd *c = &g->sim->cmd[i];
            Player *p = &m->player[i];
            if (p->role != c->role || p->avatar != c->avatar)
               p->ready = 0;
            p->role = c->role;
            if (p->avatar != c->avatar)
            {
               p->avatar = c->avatar;
               name_player(g, i);
            }
         }
      m->waves = clamp(h->waves, 1, 20);
      int room = fw_players_available(&g->input.players);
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
      }
      if (crew_ready(g, false))
         start(g);
   }
   else if (playing(g) && (h->actions & STOP))
      m->phase = ENDED;
   else if (playing(g))
   {
      debug_command(g);
      for (int i = 1; i < MAXP; i++)
         if (m->player[i].bot)
            companion(g, i);
      m->ticks++;
      fall_props(g);
      if (g->map->timers)
         fw_game_interaction_timers(g->game);
      if (m->power == POWER_MAINS && m->ticks >= OUTAGE_TICK)
         grid_set_stage(g, POWER_BREAKER);
      for (int i = 0; i < MAXP; i++)
         if (m->player[i].in && m->player[i].hp)
         {
            Player *p = &m->player[i];
            Gear before[5];
            memcpy(before, p->gear, sizeof before);
            player_tick(g, i);
            if (memcmp(before, p->gear, sizeof before))
               p->revision++;
         }
      drive(g);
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
         if (m->phase == BREAK)
            mark_objective(g);
         m->clock = 3600;
         for (int i = 0; i < MAXP; i++)
         {
            Player *p = m->player + i;
            if (!p->in || !p->hp)
               continue;
            if ((m->upgrades & 2) && refill(p, true))
               p->revision++;
            if (m->upgrades & 4)
               p->hp = fminf(maxhp(p), p->hp + maxhp(p) * .2f);
         }
      }
   }
   else if ((h->actions & STOP) || (ready_votes(g) && crew_ready(g, true)))
   {
      fw_game_match_end_review(g->game);
      lobby(g);
   }
   if (m->phase >= WIN && fw_match_flow_finish(&g->input.flow))
   {
      update_lock(g);
      for (int i = 0; i < MAXP; i++)
      {
         Player *p = m->player + i;
         p->ready = 0;
         p->throwTime = p->load = p->charge = p->hold = 0;
      }
      mark_objective(g);
      fw_game_match_finish(g->game);
   }
   for (int i = 0; i < MAXP; i++)
      g->sim->cmd[i].actions = g->sim->cmd[i].slot = g->sim->cmd[i].buy = 0;
}
