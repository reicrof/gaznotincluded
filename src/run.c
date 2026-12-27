#include "grenville.h"

static void name_player(App *g, int i)
{
   char name[FW_PLAYER_NAME];
   snprintf(name, sizeof name, "%02d %s", i + 1, faces[g->sim->m.player[i].avatar]);
   fw_player_set_name(&g->input.players, i, name);
}

void lobby(App *g)
{
   release_world(g);
   memset(g->sim->round, 0, sizeof g->sim->round);
   g->sim->lastSpawn = 0;
   fw_decals_clear(g->game->level);
   fw_players_clear_bots(&g->input.players);
   Player old[MAXP];
   Match *m = &g->sim->m;
   memcpy(old, m->player, sizeof old);
   unsigned id = m->run;
   *m = (Match){.waves = g->input.local.waves, .run = id, .debug = m->debug};
   for (int i = 0; i < MAXP; i++)
   {
      const fw_player_t *player = fw_player_at(&g->input.players.roster, i);
      if (!player || (player->flags & FW_PLAYER_RESERVED))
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
void start(App *g)
{
   reset_cues(g);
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
   memset(g->sim->round, 0, sizeof g->sim->round);
   memset(g->sim->fx, 0, sizeof g->sim->fx);
   fw_decals_clear(g->game->level);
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
   if (!reset_world(g))
   {
      lobby(g);
      message(g, "Could not create the match");
      return;
   }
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
void begin_wave(App *g)
{
   Match *m = &g->sim->m;
   if (m->phase != PREP && m->phase != BREAK)
      return;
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
}

static bool visible_target(void *context, V origin, V direction, float distance)
{
   return !cast(context, origin, direction, distance, 0, -1).what;
}

static V twist(V a, float *q)
{
   V axis = v(q[0], q[1], q[2]), t = mul(cross(axis, a), 2);
   return add(a, add(mul(t, q[3]), cross(axis, t)));
}
static void carry(App *g, int i, Hit h, bool launch)
{
   Player *p = &g->sim->m.player[i];
   Cmd *c = &g->sim->cmd[i];
   PlayerLinks *links = c->use ? player_links(g, i) : NULL;
   if (!links || (c->actions & CANCEL))
   {
      if (p->hold)
         p->throwTime = 0;
      p->gripTarget = 0;
      p->hold = 0;
      p->gripTime = 0;
      return;
   }
   if (!p->hold)
   {
      // Keeping Use down on a different prop starts a new hold from zero.
      unsigned target = p->action == ACT_PROP ? h.index + 1 : 0;
      fw_interaction_button_t grip = {.action = ACT_PROP, .target = p->gripTarget, .elapsed = p->gripTime};
      fw_interaction_pick_t pick = {
          .action = target ? ACT_PROP : 0, .target = target, .trigger = FW_INTERACT_HOLD, .seconds = .18f};
      fw_interaction_input_t input = {.pressed = grip.target != target, .held = true};
      bool grabbed = fw_interaction_step(&grip, pick, input, DT);
      p->gripTime = grip.elapsed;
      p->gripTarget = grip.target;
      if (!grabbed)
         return;
      for (int j = 0; j < MAXP; j++)
         if (g->sim->m.player[j].hold == h.index + 1)
            return;
      p->hold = h.index + 1;
      cue(g, h.point, h.point, 0, S_GRAB);
      p->throwTime = 0;
      Pose a = g->sim->m.prop[h.index];
      a.q[3] *= -1;
      links->grip = twist(sub(h.point, a.pos), a.q);
   }
   int j = p->hold - 1;
   Pose pose = g->sim->m.prop[j];
   Furniture *f = &g->level->furn[j];
   fw_body_t *b = body(g, f->id);
   V grip = add(pose.pos, twist(links->grip, pose.q));
   V delta = sub(add(eye(p), mul(look(p), 1.68)), grip);
   bool large = f->kind == TABLE || f->kind == COUCH || f->kind == SHELF || f->kind == CANOE || f->kind == WOODPILE;
   V reach = sub(grip, eye(p));
   Hit cover = cast(g, eye(p), unit(reach), len(reach) - .05f, 0, -1);
   if (len(delta) > 2.45 || (cover.what && !(cover.what == PROP && cover.index == j)))
   {
      p->throwTime = p->gripTime = p->hold = 0;
      return;
   }
   if (large)
      delta.y = 0;
   V desired = mul(delta, 7);
   if (!large)
      desired.y += 1;
   if (len(desired) > 6)
      desired = mul(unit(desired), 6);
   V velocityAtGrip = fw_body_velocity_at(b, grip);
   if (large && g->sim->m.ticks % 30 == 0 && len(flat(velocityAtGrip)) > .35f)
      cue(g, grip, grip, 0, S_DRAG);
   V push = mul(sub(desired, velocityAtGrip), large ? .075 : .19);
   if (large)
      push.y = 0;
   float strength = p->role == ASSAULT ? 2 : 1;
   push = mul(push, strength);
   // Bound the spring at the contact point, even when an off-centre
   // grip changes direction abruptly on a freely rotating body.
   if (len(push) > 2.3f)
      push = mul(unit(push), 2.3f);
   if (c->actions & DROP)
   {
      push = ZERO;
      if (!large && launch)
      {
         V velocity = fw_entity_velocity(g->reg, f->id);
         // Limit release speed at the next publication, including the
         // gravity step that follows this queued impulse.
         V freeFall = add(velocity, mul(fw_physics_gravity(g->level->world), DT));
         V next = add(freeFall, mul(look(p), 6 * strength));
         float cap = f->kind == CHAIR || f->kind == LOG ? 8 : 6;
         push = sub(mul(unit(next), fminf(cap, len(next))), freeFall);
      }
      cue(g, grip, grip, 0, !large && launch ? S_TOSS : S_LOWER);
      p->hold = 0;
      p->gripTime = p->throwTime = 0;
   }
   fw_body_push(b, mul(push, fw_body_mass(b)), grip);
}
// The game supplies its moving anchors. Fieldwork owns selection, occlusion,
// button state, activation and cooldowns across all registered targets.
static bool locate(void *context, Id id, unsigned slot, V *center)
{
   App *g = context;
   fw_entity_ref_t ref = fw_entity_lookup(g->reg, id);
   switch (ref.kind)
   {
      case ENTITY_CONTROL:
         *center = g->map->controls[((Wall *)ref.object)->control - 1];
         return true;
      case ENTITY_ATV:
         *center = add(seat_pos(ref.object, slot), up(-.66f));
         return true;
      case ENTITY_PLAYER:
      {
         const Player *p = ref.object;
         *center = add(p->pos, up(-.49f));
         return p->in && !p->hp;
      }
      case ENTITY_LOOT:
      {
         const Drop *drop = ref.object;
         *center = drop->pos;
         return drop->gear.type && !drop->armed;
      }
      default:
         return false;
   }
}

static bool available(const fw_game_t *game, fw_interaction_event_t event)
{
   const App *g = game->state;
   const Match *m = &g->sim->m;
   switch (event.action)
   {
      case ACT_START: return m->phase == PREP || m->phase == BREAK;
      case ACT_POWER: return m->power == POWER_BREAKER;
      case ACT_GEN: return m->power == POWER_GENERATOR;
      case ACT_SHOP: return event.source == FW_INTERACT_INPUT && event.actor.value;
      default: return false;
   }
}

static void activate(fw_game_t *game, fw_interaction_event_t event)
{
   App *g = game->state;
   Match *m = &g->sim->m;
   Quad *q = &m->bike;
   fw_entity_ref_t actor = fw_entity_lookup(g->reg, event.actor);
   Player *p = actor.kind == ENTITY_PLAYER ? actor.object : NULL;
   // Timers can operate lodge controls without a player.
   if (!p && (event.action == ACT_SHOP || event.action == ACT_GET || event.action == ACT_REVIVE || event.action == ACT_RIDE))
      return;
   int i = p ? (int)(p - m->player) : -1;
   V at;
   if (!locate(g, event.target, event.slot, &at))
      at = p ? eye(p) : fw_entity_position(g->reg, event.target);
   switch (event.action)
   {
      case ACT_SHOP:
         open_supplies(g, i);
         break;
      case ACT_START:
         begin_wave(g);
         break;
      case ACT_POWER:
         grid_set_stage(g, POWER_GENERATOR);
         break;
      case ACT_GEN:
         grid_set_stage(g, POWER_RESTORED);
         m->balance += 2;
         break;

      case ACT_GET:
      {
         Drop *b = fw_entity_lookup(g->reg, event.target).object;
         if (!b || !give(p, b->gear))
            return;
         for (int k = 0; k < slots(p); k++)
            if (p->gear[k].type == b->gear.type)
            {
               p->sel = k;
               break;
            }
         p->load = p->charge = 0;
         set_drop(g, b - m->loot, (Drop){0});
         break;
      }
      case ACT_REVIVE:
      {
         Player *r = fw_entity_lookup(g->reg, event.target).object;
         if (!r)
            return;
         int j = r - m->player;
         V spot = r->pos;
         if (!standing_space(g, &spot, j))
            return;
         if (r->hp)
            return;
         if (g->level->downed[j].count)
            g->sim->recovery[j] = RECOVERY_TICKS;
         r->pos = spot;
         r->hp = (maxhp(r) + 1) / 2;
         r->shield = 2;
         g->sim->teleports |= 1u << j;
         fw_entity_teleport(g->reg, g->sim->pawn[j], r->pos, &ZERO);
         break;
      }
      case ACT_RIDE:
      {
         int j = event.slot;
         if (hypotf(q->speed, q->side) > 3)
            return;
         if (q->seats[j])
            return;
         q->seats[j] = i + 1;
         p->seat = j + 1;
         p->throwTime = p->charge = p->gripTime = 0;
         g->sim->teleports |= 1u << i;
         fw_entity_teleport(g->reg, g->sim->pawn[i], v(48, i + 10, 0), &ZERO);
         break;
      }
      default:
         return;
   }
   static const int sounds[] = {
       [ACT_SHOP] = S_SWITCH, [ACT_START] = S_SWITCH, [ACT_POWER] = S_BREAKER,
       [ACT_GEN] = S_GENERATOR, [ACT_GET] = S_PICKUP, [ACT_REVIVE] = S_HEAL, [ACT_RIDE] = S_RIDE};
   cue(g, at, at, 0, sounds[event.action]);
}

const fw_interaction_action_t actions[ACT_EXIT + 1] = {
    [ACT_START] = {"Start wave", activate, available},
    [ACT_POWER] = {"Reset breaker", activate, available},
    [ACT_GEN] = {"Start generator", activate, available},
    [ACT_SHOP] = {"Open supplies", activate, available},
    [ACT_GET] = {"Pick up", activate, .runtime_only = true},
    [ACT_REVIVE] = {"Revive", activate, .runtime_only = true},
    [ACT_RIDE] = {"Ride ATV", activate, .runtime_only = true}};

void interaction_contact(fw_game_t *game, const fw_physics_contact_t *contact)
{
   App *g = game->state;
   if (!contact->entered || !playing(g) || g->guest)
      return;
   Id a = contact->a.id, b = contact->b.id;
   if (fw_entity_lookup(g->reg, b).kind == ENTITY_CONTROL)
   {
      a = contact->b.id;
      b = contact->a.id;
   }
   fw_entity_ref_t actor = fw_entity_lookup(g->reg, b);
   if (actor.kind == ENTITY_PLAYER && ((Player *)actor.object)->hp)
      fw_game_interaction_event(game, (fw_interaction_event_t){.target = a, .actor = b, .source = FW_INTERACT_COLLISION});
}

void interact(App *g, int i)
{
   Match *m = &g->sim->m;
   Player *p = &m->player[i];
   Cmd *c = &g->sim->cmd[i];
   Quad *q = &m->bike;
   V o = eye(p), d = look(p);
   PlayerLinks *links = player_links(g, i);
   p->action = 0;
   if (!links)
      return;
   if (p->seat || (c->actions & DROP_WEAPON))
      links->use = (fw_interaction_button_t){0};
   if (p->seat)
   {
      links->positioned = false;
      p->action = ACT_EXIT;
      if ((c->actions & USE) && hypotf(q->speed, q->side) < 3 && q->grounded)
         for (int s = -1; s <= 1; s += 2)
         {
            V pos = add(q->pos, add(up(.5), mul(right(q->yaw), 1.64 * s)));
            if (standing_space(g, &pos, i) && clear(g, q->pos, pos))
            {
               q->seats[p->seat - 1] = 0;
               p->seat = 0;
               p->pos = pos;
               cue(g, pos, pos, 0, S_DISMOUNT);
               g->sim->teleports |= 1u << i;
               fw_entity_teleport(g->reg, g->sim->pawn[i], pos, &ZERO);
               break;
            }
         }
      return;
   }
   if (c->actions & DROP_WEAPON)
   {
      Gear *weapon = held(p);
      if (p->hold || !weapon->type || weapon->type > AXE || (c->actions & CANCEL))
         return;
      // Release at waist height, shortening the reach beside a wall or prop.
      // Transfer the exact loaded weapon only after a loot slot is secured.
      V ahead = forward(p->yaw);
      Hit stop = cast(g, p->pos, ahead, .94f, 0, -1);
      V pos = add(p->pos, mul(ahead, fmaxf(0, stop.dist - .16f)));
      if (drop_item(g, *weapon, pos, ZERO, -1, false))
      {
         *weapon = (Gear){0};
         p->load = p->charge = p->throwTime = p->kick = 0;
         p->aim = 0;
         p->blocked = c->fire;
         cue(g, pos, pos, 0, S_LOWER);
      }
      return;
   }
   fw_interaction_query_t query = {.actor = g->sim->pawn[i], .placement = {1}, .binding = INTERACT,
                                   .origin = o, .direction = d, .visible = visible_target, .locate = locate, .context = g};
   if (g->map->proximity)
   {
      fw_game_interaction_move(g->game, query, links->positioned ? &links->previous : NULL);
      links->previous = o;
      links->positioned = true;
   }
   fw_interaction_input_t use = {.pressed = c->actions & USE, .held = c->use, .released = !c->use,
                                 .cancel = p->hold || (c->actions & CANCEL)};
   fw_interaction_prompt_t prompt;
   fw_game_interact(g->game, query, &links->use, use, &prompt);
   p->action = prompt.pick.action;
   p->target = prompt.pick.slot;
   if (p->action && p->action <= ACT_SHOP)
   {
      // Only a compact, map-stable prompt index travels to the guest.
      const Wall *wall = fw_entity_lookup(g->reg, (Id){prompt.pick.target}).object;
      p->target += (wall->control - 1) * FW_INTERACTION_SLOTS;
   }
   Hit h = {0};
   if (!p->action && !p->hold)
   {
      h = cast(g, o, d, 2, 0, -1);
      if (h.what == PROP)
      {
         p->action = ACT_PROP;
         p->target = h.index;
      }
   }
   // A throw is the only pending Q gesture. Keep its duration and held prop in the saved player.
   fw_interaction_button_t button = {
       .action = p->throwTime > 0 ? THROW : 0, .target = p->throwTarget, .elapsed = p->throwTime};
   fw_interaction_pick_t toss = {.action = THROW, .trigger = FW_INTERACT_RELEASE, .seconds = .4f, .target = p->hold};
   if (!p->hold && p->action == ACT_RIDE)
      toss = (fw_interaction_pick_t){.action = SHOVE};
   unsigned intent = c->actions & (THROW | SHOVE);
   fw_interaction_input_t input = {
       .pressed = intent != 0, .intent = intent, .target = p->hold, .held = c->toss, .released = c->actions & DROP,
       .cancel = c->slot || c->fire || p->load || (c->actions & (DOWN | BASH | RELOAD | USE | CANCEL))};
   unsigned fired = fw_interaction_step(&button, toss, input, DT);
   p->throwTime = button.elapsed;
   p->throwTarget = button.target;
   if (fired == SHOVE)
   {
      float before = q->shove;
      shove(q, d);
      if (q->shove > before)
         cue(g, q->pos, q->pos, 0, S_SUSPENSION);
   }
   bool carrying = p->hold != 0;
   carry(g, i, h, fired == THROW);
   if (p->hold || carrying)
      return;
   Gear *w = held(p);
   if (fired == THROW && w->type && clear(g, o, add(o, mul(d, .55))))
   {
      Gear one = *w;
      one.n = 1;
      V velocity = add(mul(d, 4), up(1));
      if (w->type == CORE)
         velocity = add(velocity, mul(flat(d), 20));
      if (drop_item(g, one, add(o, mul(d, .4)), velocity, i, false))
      {
         cue(g, o, o, 0, S_TOSS);
         if (!--w->n)
            *w = (Gear){0};
      }
   }
   if (c->buy &&
       (c->revision != p->revision || c->wallet != m->balance || c->purchases != m->purchases || !buy(g, p, c->buy)))
      p->refused++;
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
      cue(g, p->pos, p->pos, 0, held(p)->type && held(p)->type <= AXE ? S_DRAW : S_LOWER);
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
   V speed = walk_velocity(p, c);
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
void simulate(App *g)
{
   Match *m = &g->sim->m;
   Cmd *h = g->sim->cmd;
   if (m->phase == LOBBY)
   {
      bool ready = true;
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
            if (c->actions & READY)
               p->ready = !p->ready;
            if (i && !p->ready)
               ready = false;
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
         ready = true;
         for (int i = 1; i < MAXP; i++)
            if (m->player[i].in)
               ready = false;
      }
      if (ready && (h->actions & GO))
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
   else if (h->actions & STOP)
   {
      fw_game_match_end_review(g->game);
      lobby(g);
   }
   if (m->phase >= WIN && g->sim->oldphase < WIN)
   {
      update_lock(g);
      for (int i = 0; i < MAXP; i++)
      {
         Player *p = m->player + i;
         p->throwTime = p->load = p->charge = p->hold = 0;
      }
      mark_objective(g);
      fw_game_match_finish(g->game);
   }
   for (int i = 0; i < MAXP; i++)
      g->sim->cmd[i].actions = g->sim->cmd[i].slot = g->sim->cmd[i].buy = 0;
}
