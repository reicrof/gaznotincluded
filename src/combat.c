#include "grenville.h"
static V landing(App *g, int i, const Quad *q)
{
   // A rider may be several metres above the snow at impact.
   // Try the sides first, then the fore and aft of the chassis.
   for (int j = 0; j < 12; j++)
   {
      V delta = mul(right(q->yaw + (j % 2) * PI + (j / 2) * PI / 6), 1.68f);
      V from = add(q->pos, delta);
      if (!clear(g, q->pos, from))
         continue;
      Hit ground = cast(g, from, up(-1), 12, 0, -1);
      if (ground.what != MAP)
         continue;
      V pos = add(ground.point, up(.92f));
      if (standing_space(g, &pos, i))
         return pos;
   }
   return arrival_point(g, i);
}
void damage_player(App *g, int i, int dmg, V from)
{
   Player *p = &g->sim->m.player[i];
   if (!p->in || !p->hp || p->shield > 0 || g->sim->m.invulnerable)
      return;
   float remaining = fmaxf(0, p->hp - dmg);
   p->shield = 1;
   p->flash = .65;
   V dir = sub(from, p->pos);
   p->hitDir = atan2f(dir.x, -dir.z);
   if (!remaining)
   {
      PlayerLinks *links = player_links(g, i);
      if (links)
         links->use = (fw_interaction_button_t){0};
      if (p->seat)
      {
         Quad *q = &g->sim->m.bike;
         q->seats[p->seat - 1] = 0;
         p->pos = landing(g, i, q);
      }
      else
      {
         // Also ground on-foot knockouts during a jump.
         Hit ground = cast(g, p->pos, up(-1), 3, 0, -1);
         if (ground.what == MAP)
            p->pos = add(ground.point, up(.92f));
      }
      p->seat = 0;
      // Release the upright pose before switching actions to the downed state.
      release_survivor(g, i, from);
      p->hold = p->load = p->charge = p->throwTime = p->gripTime = 0;
      fw_entity_teleport(g->reg, g->sim->pawn[i], v(-48 + i, -5, 0), &ZERO);
   }
   p->hp = remaining;
   cue(g, p->pos, p->pos, FX_DAMAGE, p->hp ? S_HURT : S_DOWN);
}
void damage_bot(App *g, int i, int dmg, int owner)
{
   damage_bot_at(g, i, dmg, owner, g->sim->m.enemy[i].pos, up(12));
}

void damage_bot_at(App *g, int i, int dmg, int owner, V hit, V impulse)
{
   Robot *r = &g->sim->m.enemy[i];
   if (r->hp <= 0)
      return;
   if (dmg >= r->hp && r->kind != DRONE)
      record_fall(g, i, hit, impulse);
   r->hp = fmaxf(0, r->hp - dmg);
   r->flash = .12;
   if (!r->hp)
   {
      gren_mark(g, MARK_KILL, ROBOTS + i, 0, r->pos);
      if (owner >= 0)
         g->sim->m.player[owner].kills++;
      drop_item(g, equip(CORE), r->pos, up(2.7), -1, false);
      cue(g, r->pos, r->pos, FX_BLAST, r->kind == BOMB && owner < 0 ? S_FRAG : S_BREAK);
   }
}
Hit sample(App *g, V o, V d, float range, float width, int target, int ignore)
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
V spread(V d, float angle, unsigned seed)
{
   V x = unit(cross(d, v(0, 1, 0))), y = cross(x, d);
   float t = noise(seed) * 6.283f;
   return unit(add(d, mul(add(mul(x, cosf(t)), mul(y, sinf(t))), tanf(angle * PI / 180) * sqrtf(noise(seed + 172)))));
}
// Every aimed shot has a centre ray. A shotgun keeps its authored cone
// and pellet count. Rotate the outer pattern per shot without moving its centre.
V aimed_shot(V d, int gun, int pellet, unsigned seed)
{
   if (!pellet)
      return d;
   const Spec *s = &item[gun];
   V x = unit(cross(d, up(1))), y = cross(x, d);
   float angle = 2 * PI * (noise(seed) + (float)(pellet - 1) / (s->pellets - 1));
   float radius = tanf(s->aim * PI / 180) * (.57f + .43f * noise(seed + 172));
   return unit(add(d, mul(add(mul(x, cosf(angle)), mul(y, sinf(angle))), radius)));
}

static int surface_sound(App *g, Hit h)
{
   if (h.what == PROP)
   {
      int kind = g->level->furn[h.index].kind;
      return kind == BARREL ? S_METAL_HIT : kind == COUCH ? S_SOFT_HIT : S_WOOD_HIT;
   }
   if (h.index > 0 && h.index <= CONTROL_CAPACITY)
      return S_METAL_HIT;
   bool outside = fabsf(h.point.x) > 18 || fabsf(h.point.z) > 15;
   return outside && h.point.y < .2f ? S_SOFT_HIT : S_WOOD_HIT;
}

static bool impact(App *g, Hit h, int owner, int gun, int melee, bool audible)
{
   if (!h.what)
      return false;
   if (h.what == MAP && h.index > 0 && h.index <= CONTROL_CAPACITY)
      fw_game_interaction_event(g->game, (fw_interaction_event_t){
          .target = control_id(g, h.index - 1), .actor = g->sim->pawn[owner], .source = FW_INTERACT_HIT,
          .hit_source = melee ? FW_HIT_MELEE : item[gun].speed ? FW_HIT_PROJECTILE : FW_HIT_HITSCAN,
          .damage = melee ? melee : item[gun].body});
   if (h.what == PROP)
   {
      fw_body_t *b = body(g, g->level->furn[h.index].id);
      fw_body_push(b, mul(look(&g->sim->m.player[owner]), fw_body_mass(b) * (melee ? 1.65f : gun == EAGLE ? 2.45f : .58f)), h.point);
   }
   if (h.what == BOT)
   {
      damage_bot_at(g, h.index, melee ? melee : h.part ? item[gun].head : item[gun].body, owner,
                    h.point, mul(look(&g->sim->m.player[owner]), melee ? 48 : gun == EAGLE ? 78 : 29));
      int id = melee ? S_CLASH : gun == EAGLE ? S_EAGLE_HIT : h.part ? S_CRITICAL : S_SPARKS;
      cue(g, h.point, h.point, FX_SPARK, audible && (g->sim->m.enemy[h.index].hp || id == S_EAGLE_HIT) ? id : -1);
   }
   else if (h.what == MAP && !melee)
      cue(g, h.point, h.normal, FX_BULLET, audible ? surface_sound(g, h) : -1);
   else
   {
      int id = surface_sound(g, h);
      if (melee)
         id = id == S_METAL_HIT ? S_CLASH : S_SMASH;
      cue(g, h.point, h.point, FX_SPARK, audible ? id : -1);
   }
   return h.what == BOT;
}
bool drop_item(App *g, Gear gear, V pos, V vel, int owner, bool armed)
{
   int pick = -1, oldest = -1, active = 0;
   for (int i = 0; i < DROPS; i++)
   {
      Drop *d = &g->sim->m.loot[i];
      if (!d->gear.type && pick < 0)
         pick = i;
      if (d->armed)
         active++;
      if (d->gear.type == CORE && (oldest < 0 || d->born < g->sim->m.loot[oldest].born))
         oldest = i;
   }
   if (armed && active >= 64)
      return false;
   if (pick < 0 && gear.type == CORE && owner < 0)
      pick = oldest;
   if (pick >= 0)
   {
      set_drop(g, pick, (Drop){
          .serial = spawn_serial(g),
          .born = g->sim->m.ticks,
          .pos = pos,
          .vel = vel,
          .gear = gear,
          .timer = gear.type == SMOKE ? 2 : 2.5,
          .armed = armed,
          .owner = owner < 0 ? 255 : owner,
          .thrown = owner >= 0});
      return g->sim->m.loot[pick].serial != 0;
   }
   return false;
}
static void blast(App *g, Drop *d, const Hit *contact)
{
   int t = d->gear.type;
   int slot = d - g->sim->m.loot;
   int owner = attack_owner(g, g->sim->pool.drops[slot], ENTITY_LOOT);
   V c = d->pos;
   if (t == FRAG)
   {
      for (int j = 0; j < ENEMIES; j++)
      {
         Robot *r = &g->sim->m.enemy[j];
         if (r->hp && len(sub(c, r->pos)) < FRAG_RADIUS && clear(g, c, r->pos))
            damage_bot_at(g, j, 3, owner, r->pos, ZERO);
      }
      // Include this tick's releases without also giving them a point kick.
      frag_impulse(g, c);
   }
   else
      for (int i = 0; i < FIELDS; i++)
         if (!g->sim->m.area[i].type)
         {
            set_area(g, i, (Field){.pos = c, .time = t == SMOKE ? 10 : 8, .type = t,
                                   .owner = owner, .serial = spawn_serial(g)});
            break;
         }
   // A bottle can break on a wall. Timed charges leave soot only when
   // close to a floor, with intervening furniture blocking the projection.
   Hit surface = contact ? *contact : cast(g, c, up(-1), t == SMOKE ? .55f : 1.45f, 0, -1);
   int sound = t == SMOKE ? S_SMOKE : t == FIRE ? S_MOLOTOV : S_FRAG;
   if (surface.what == MAP)
      cue(g, surface.point, surface.normal, t == FIRE ? FX_MOLOTOV : t == FRAG ? FX_FRAG : FX_SMOKE, sound);
   else
      cue(g, c, c, FX_BLAST, sound);
   set_drop(g, slot, (Drop){0});
}
// The sweep ends at the first surface. An unthrown drop at the
// dispenser, or one behind furniture, must stay on the floor.
static bool deposit(App *g, Drop *d, V from, V to)
{
   V store = g->map->controls[CONTROL_STORE];
   if (d->gear.type != CORE || !d->thrown || from.x >= store.x)
      return false;
   V path = sub(to, from);
   float t = clamp(dot(sub(store, from), path) / fmaxf(.000001f, dot(path, path)), 0, 1);
   V point = fw_lerp(from, to, t), intake = sub(store, v(.465f, 0, 0));
   if (len(sub(store, point)) > 1.55f || !clear(g, point, intake))
      return false;
   set_drop(g, d - g->sim->m.loot, (Drop){0});
   g->sim->m.balance++;
   g->sim->m.deposits++;
   cue(g, point, intake, FX_DEPOSIT, S_DEPOSIT);
   return true;
}
static void score_hit(App *g, int i)
{
   Player *p = &g->sim->m.player[i];
   ++p->hits;
   gren_mark(g, MARK_IMPACT, CREW + i, 1, p->pos);
}

void projectiles(App *g)
{
   for (int word = 0; word < COUNT(g->sim->pool.live); ++word)
      for (uint64_t live = g->sim->pool.live[word]; live; live &= live - 1)
      {
         int i = 64 * word + __builtin_ctzll(live);
         Round *r = &g->sim->round[i];
         float ds = fminf(r->left, item[r->gun].speed * DT);
         Hit hit = r->centered ? cast(g, r->pos, r->dir, ds, BOT, -1) : sample(g, r->pos, r->dir, ds, .012f, BOT, -1);
         fall_shot(g, r->pos, hit.point);
         if (hit.what)
         {
            int owner = attack_owner(g, g->sim->pool.shots[i], ENTITY_SHOT);
            if (owner >= 0 && impact(g, hit, owner, r->gun, 0, true))
               score_hit(g, owner);
         }
         if (hit.what || r->left <= ds)
            set_round(g, i, (Round){0});
         else
         {
            r->left -= ds;
            r->pos = hit.point;
         }
      }
   for (int i = 0; i < DROPS; i++)
   {
      Drop *d = &g->sim->m.loot[i];
      if (!d->gear.type)
         continue;
      V c = d->pos;
      d->vel.y -= 9.81f * DT;
      V delta = mul(d->vel, DT);
      float ds = len(delta);
      Hit h = cast(g, c, unit(delta), ds + .085f, 0, -1);
      V end = h.what ? add(c, mul(unit(delta), fmaxf(0, h.dist - .085f))) : add(c, delta);
      if (deposit(g, d, c, end))
         continue;
      if (h.what)
      {
         if (d->armed && d->gear.type == FIRE)
         {
            blast(g, d, &h);
            continue;
         }
         // Ignore resting contacts and the small final rebounds.
         if (ds > 2.2f * DT && (d->armed || d->thrown || (d->born && is_weapon(d->gear.type))))
            cue(g, c, c, 0, is_weapon(d->gear.type) ? S_DROP : S_BOUNCE);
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
      if (d->armed && (d->timer -= DT) <= 0)
         blast(g, d, NULL);
   }
   bool burned[ENEMIES] = {0};
   for (int i = 0; i < FIELDS; i++)
   {
      Field *f = &g->sim->m.area[i];
      if (!f->type)
         continue;
      if ((f->time -= DT) <= 0)
      {
         // The last smoke and embers outlive their gameplay field.
         g->sim->tails[i] = (FieldTail){f->pos, f->type, g->sim->m.ticks};
         set_area(g, i, (Field){0});
         continue;
      }
      if (f->type == FIRE && g->sim->m.ticks % 60 == 0)
         for (int j = 0; j < ENEMIES; j++)
         {
            Robot *r = &g->sim->m.enemy[j];
            if (!burned[j] && r->hp && len(sub(r->pos, f->pos)) <= 2.5f && clear(g, f->pos, r->pos))
            {
               damage_bot(g, j, 1, attack_owner(g, g->sim->pool.fields[i], ENTITY_AREA));
               burned[j] = true;
            }
         }
   }
}
void weapons(App *g, int i)
{
   Player *p = &g->sim->m.player[i];
   Cmd *c = &g->sim->cmd[i];
   Gear *w = held(p);
   int gun = w->type;
   const Spec *s = &item[gun];
   V o = eye(p), d = look(p);
   if (p->seat == 1)
   {
      p->aim = p->load = p->charge = 0;
      return;
   }
   if (p->load > 0)
   {
      int id = load_sound(w, p->load);
      bool interrupt = !p->hold && !p->cool && ((c->actions & BASH) ||
                       (is_shotgun(gun) && w->ammo && !p->blocked && (c->actions & DOWN)));
      if (id >= 0 && !interrupt)
         cue(g, o, o, 0, id);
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
      if (gun == DOUBLE)
         cue(g, o, o, 0, S_HINGE_OPEN);
   }
   p->aim = c->ads && is_gun(gun) && !p->load;
   if (p->hold || p->cool > 0)
      return;
   if (p->blocked && !(c->actions & BASH))
      return;
   bool down = c->actions & DOWN, bash = c->actions & BASH;
   if (gun == AXE && !bash)
   {
      if (c->fire || down)
      {
         if (p->charge < .12f && p->charge + DT >= .12f)
            cue(g, o, o, 0, S_RAISE);
         p->charge += DT;
      }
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
      cue(g, o, o, 0, axe ? (heavy ? S_CHOP : S_AXE) : gun ? S_BASH : S_PUNCH);
      impact(g, best, i, gun, axe ? heavy ? 3 : 2 : 1, true);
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
         cue(g, o, o, 0, gun == FIRE ? S_TOSS : S_PIN);
         p->cool = .7;
      }
      return;
   }
   if (down && is_gun(gun) && !w->ammo && !p->load)
      cue(g, o, o, 0, S_DRY);
   if (!is_gun(gun) || !w->ammo || (p->load > 0 && !is_shotgun(gun)))
      return;
   p->load = 0;
   p->cool = s->delay;
   p->kick = .15;
   w->ammo--;
   p->shots++;
   gren_mark(g, MARK_SHOT, CREW + i, 1, p->pos);
   // A shell reload can be interrupted on this tick. Honour ADS on the
   // accepted trigger and keep the whole ray collinear, including at a wall.
   p->aim = c->ads;
   V muzzle = shot_origin(p);
   V reach = sub(muzzle, o);
   Hit close = p->aim ? cast(g, o, d, .42f, BOT, -1) : sample(g, o, unit(reach), len(reach), .025f, BOT, -1);
   Effect flash = {muzzle, muzzle, FX_MUZZLE, shot_sound(gun, p->shots), 0};
   effect(g, flash);
   emit(g, flash, i);  // The firing guest plays this locally and reconciles the shot count.
   if (close.what)
   {
      fall_shot(g, o, close.point);
      if (impact(g, close, i, gun, 0, true))
         score_hit(g, i);
      return;
   }
   V aim = p->aim ? d : unit(sub(cast(g, o, d, s->range, BOT, -1).point, muzzle));
   unsigned seed = 1237u * g->sim->m.ticks + i * 31u;
   Hit hits[9];
   bool scored = false;
   for (int j = 0; j < s->pellets; j++)
   {
      V dir = p->aim ? aimed_shot(aim, gun, j, seed) : spread(aim, s->spread, seed + j);
      if (s->speed)
         fire_round(g, (Round){.pos = muzzle, .dir = dir, .left = s->range, .gun = gun, .owner = i, .centered = p->aim});
      else
         hits[j] =
             p->aim && !j ? cast(g, muzzle, dir, s->range, BOT, -1) : sample(g, muzzle, dir, s->range, .016, BOT, -1);
      if (j == 0)
      {
         Hit h = s->speed ? cast(g, muzzle, dir, s->range, BOT, -1) : hits[0];
         cue(g, muzzle, h.point, FX_TRACER, -1);
      }
   }
   if (!s->speed)
   {
      // Preserve every pellet's damage and decal, but mix at most one
      // environment hit and one armour hit for this shell.
      bool surface = false;
      for (int j = 0; j < s->pellets; j++)
      {
         bool bot = hits[j].what == BOT;
         fall_shot(g, muzzle, hits[j].point);
         scored |= impact(g, hits[j], i, gun, 0, bot ? !scored : !surface);
         surface |= hits[j].what && !bot;
      }
   }
   if (scored)
      score_hit(g, i);
}
