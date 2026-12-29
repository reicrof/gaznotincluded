#include "grenville.h"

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

static bool can_collect(const fw_game_t *game, fw_interaction_event_t event)
{
   const App *g = game->state;
   fw_entity_ref_t actor = fw_entity_lookup(g->reg, event.actor);
   return !g->guest && event.target.value == g->sim->control[CONTROL_EYE].value &&
          actor.kind == ENTITY_PLAYER && ((const Player *)actor.object)->hp > 0 &&
          !(g->sim->m.upgrades & EYE_CAPTURED);
}

static const fw_flow_graph_t *collectible(const fw_game_t *game, fw_interaction_event_t event)
{
   const App *g = game->state;
   return event.target.value == g->sim->control[CONTROL_EYE].value ? g->map->eyeGraph : NULL;
}

const fw_interaction_action_t actions[ACTION_COUNT] = {
    [ACT_CAPTURE] = {.name = "Capture the eye", .available = can_collect, .graph = collectible},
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
      if (p->hold || !is_weapon(weapon->type) || (c->actions & CANCEL))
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
   if (is_control_action(p->action))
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
