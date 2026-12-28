#include "grenville.h"

uint64_t route_digest(const Level *level, uint64_t hash)
{
   // Only the scheduling queue survives into the next pathfinding pass.
   if (!level->world || !level->routes)
      return hash;
   hash = fw_replay_hash_value(hash, level->routes->cursor);
   return fw_replay_hash_value(hash, level->routes->waiting);
}

static V absolute(V a)
{
   return v(fabsf(a.x), fabsf(a.y), fabsf(a.z));
}
static Obstacle wall_box(Wall w)
{
   V e = mul(w.sz, .5f);
   if (w.tilt)
   {
      float c = fabsf(cosf(w.tilt)), s = fabsf(sinf(w.tilt));
      e = v(e.x, e.y * c + e.z * s, e.z * c + e.y * s);
   }
   return (Obstacle){w.p, e, -1};
}

// Slab intersection in segment fractions. Keep the face normal for sliding.
// A moving prop may already overlap a bot. Allow the bot to step out of it.
typedef struct
{
   float fraction;
   V normal;
   int prop;
} Stop;

typedef struct
{
   float near, far;
   V normal;
} Interval;

static bool clip_axis(Interval *range, float x, float d, float radius, V axis)
{
   if (fabsf(d) < 1e-7f)
      return fabsf(x) < radius;
   float side = copysignf(1, d);
   float enter = (-side * radius - x) / d;
   if (enter > range->near)
   {
      range->near = enter;
      range->normal = mul(axis, -side);
   }
   range->far = fminf(range->far, (side * radius - x) / d);
   return range->far > range->near && range->far > 0;
}

static void clip(Stop *hit, V a, V step, V extent, Obstacle box)
{
   V p = sub(a, box.c), e = add(box.half, extent);
   if (fabsf(p.x) >= e.x + fabsf(step.x) || fabsf(p.y) >= e.y + fabsf(step.y) || fabsf(p.z) >= e.z + fabsf(step.z))
      return;
   // Visit X, Y, Z in order so a tie at a corner keeps the first face.
   const V x = {1, 0, 0}, y = {0, 1, 0}, z = {0, 0, 1};
   Interval range = {-1e9f, hit->fraction, ZERO};
   if (!clip_axis(&range, p.x, step.x, e.x, x) ||
       !clip_axis(&range, p.y, step.y, e.y, y) ||
       !clip_axis(&range, p.z, step.z, e.z, z))
      return;
   if (range.near < 0)
   {
      V depth = sub(e, absolute(p));
      // The least penetration axis is the way back out.
      if (depth.y < fminf(depth.x, depth.z))
         range.normal = mul(y, copysignf(1, p.y));
      else if (depth.x < depth.z)
         range.normal = mul(x, copysignf(1, p.x));
      else
         range.normal = mul(z, copysignf(1, p.z));
      if (dot(step, range.normal) >= 0)
         return;
   }
   *hit = (Stop){fmaxf(0, range.near), range.normal, box.prop};
}
static Stop trace_boxes(Routes *nav, V a, V step, V extent, int count)
{
   Stop hit = {1, ZERO, -1};
   for (int j = 0; j < count; j++)
      clip(&hit, a, step, extent, nav->box[j]);
   return hit;
}

static Stop trace(Routes *nav, V a, V step, V extent)
{
   return trace_boxes(nav, a, step, extent, nav->count);
}

// Headless guests have no physics world. The playtest uses the visible lodge
// and replicated furniture to avoid aiming at enemies through walls.
bool sightline(App *g, V from, V to)
{
   if (g->level->world)
      return clear(g, from, to);
   Stop hit = {1, ZERO, -1};
   for (int j = 0; j < g->level->lodge.ns; j++)
      clip(&hit, from, sub(to, from), ZERO, wall_box(g->level->lodge.solid[j]));
   for (int j = 0; j < PROPS; j++)
      clip(&hit, from, sub(to, from), ZERO, (Obstacle){g->sim->m.prop[j].pos, mul(g->level->furn[j].size, .5f), j});
   return hit.fraction == 1;
}

static float height(int level)
{
   return 1.65f + .75f * level;
}
static V center(int cell)
{
   return v((cell % SIDE) * .5f - 44, height(cell / DECK), (cell % DECK / SIDE) * .5f - 44);
}
static int cell_at(V p)
{
   int x = clamp(roundf((p.x + 44) * 2), 0, SIDE - 1), z = clamp(roundf((p.z + 44) * 2), 0, SIDE - 1);
   int y = clamp(roundf((p.y - height(0)) / .75f), 0, LAYERS - 1);
   return x + z * SIDE + y * DECK;
}
static void block(Routes *nav, Obstacle b, int *parent, V extent, float floorY)
{
   V e = add(b.half, extent);
   int x0 = fmaxf(0, ceilf((b.c.x - e.x + 44) * 2)), x1 = fminf(SIDE - 1, floorf((b.c.x + e.x + 44) * 2));
   int z0 = fmaxf(0, ceilf((b.c.z - e.z + 44) * 2)), z1 = fminf(SIDE - 1, floorf((b.c.z + e.z + 44) * 2));
   for (int level = 0; level < (floorY ? 1 : LAYERS); level++)
      if (fabsf((floorY ? floorY : height(level)) - b.c.y) <= e.y)
         for (int z = z0; z <= z1; z++)
            for (int x = x0; x <= x1; x++)
            {
               int i = x + z * SIDE + level * DECK;
               if (!parent)
                  nav->baked[i] = 1;
               else
                  parent[i] = -1;
            }
}

void reset_routes(App *g, fw_alloc_t *level)
{
   if (!g->level->routes)
      g->level->routes = fw_world_new(level, Routes);
   Routes *nav = g->level->routes;
   memset(nav, 0, sizeof *nav);
   for (int i = 0; i < g->level->lodge.ns; i++)
   {
      Obstacle b = wall_box(g->level->lodge.solid[i]);
      nav->box[nav->fixed++] = b;
      block(nav, b, NULL, v(.325, .325, .325), 0);
   }
   nav->count = nav->fixed;
}

void paths(App *g)
{
   for (int i = 0; i < 2; i++)
      fw_nav_begin_tick(g->level->nav[i], 24);
   Routes *nav = g->level->routes;
   nav->count = nav->fixed;
   nav->searches = 2;
   // Reserve next tick's slots for waiters in circular order. Combat
   // remains in stable slot order for damage and kill attribution.
   memset(nav->granted, 0, sizeof nav->granted);
   for (int n = 0; n < ENEMIES && nav->searches; n++)
   {
      int i = nav->cursor;
      nav->cursor = (i + 1) % ENEMIES;
      if (!nav->waiting[i])
         continue;
      nav->waiting[i] = false;
      if (!g->sim->m.enemy[i].hp)
         continue;
      nav->granted[i] = true;
      nav->searches--;
   }
   for (int i = 0; i < PROPS; i++)
      for (unsigned j = 0; j < g->level->furn[i].count; j++)
      {
         fw_shape_t *s = &g->level->furn[i].shape[j];
         V e =
             add(add(mul(absolute(s->axes[0]), s->size.x), mul(absolute(s->axes[1]), s->size.y)),
                 mul(absolute(s->axes[2]), s->size.z));
         nav->box[nav->count++] = (Obstacle){s->center, mul(e, .5f), i};
      }
}

// Four connected flight layers. Cache the static grid per run and overlay
// live obstacles for each budgeted search. Follow the longest clear shortcut.
static V search_grid(Routes *nav, int *parent, int *queue, V from, V goal, V extent, bool flying, bool breach)
{
   int count = breach ? nav->fixed : nav->count;
   int cells = flying ? AIR : DECK;
   for (int i = 0; i < cells; i++)
      parent[i] = flying ? -nav->baked[i] : 0;
   for (int i = flying ? nav->fixed : 0; i < count; i++)
      block(nav, nav->box[i], parent, extent, flying ? 0 : from.y);
   int root = cell_at(from), head = 0, tail = 0, best = -1;
   if (!flying)
   {
      goal.y = height(0);
      root %= DECK;
   }
   float nearest = 1e9f;
   // The nearest grid point may be inside a tree or across a narrow
   // corner. Seed only cells the full body can actually reach.
   for (int z = -1; z <= 1; z++)
      for (int x = -1; x <= 1; x++)
      {
         int i = root + z * SIDE + x;
         if (i < 0 || i >= cells || parent[i] || i / DECK != root / DECK || abs(i % SIDE - root % SIDE) > 1)
            continue;
         V start = center(i);
         if (!flying)
            start.y = from.y;
         if (trace_boxes(nav, from, sub(start, from), extent, count).fraction < 1)
            continue;
         parent[i] = i + 1;
         queue[tail++] = i;
      }
   while (head < tail)
   {
      int cell = queue[head++];
      V d = sub(center(cell), goal);
      float distance = dot(d, d);
      if (distance < nearest)
      {
         nearest = distance;
         best = cell;
         if (distance < .13f)
            break;
      }
      int x = cell % SIDE, z = cell % DECK / SIDE;
      int link[] = {
          x ? cell - 1 : cell,
          x + 1 < SIDE ? cell + 1 : cell,
          z ? cell - SIDE : cell,
          z + 1 < SIDE ? cell + SIDE : cell,
          cell >= DECK ? cell - DECK : cell,
          cell < cells - DECK ? cell + DECK : cell};
      for (int i = 0; i < COUNT(link); i++)
         if (!parent[link[i]])
         {
            parent[link[i]] = cell + 1;
            queue[tail++] = link[i];
         }
   }
   for (int i = best; i >= 0; i = parent[i] - 1)
   {
      V point = center(i);
      if (!flying)
         point.y = from.y;
      if (trace_boxes(nav, from, sub(point, from), extent, count).fraction == 1)
         return point;
      if (parent[i] == i + 1)
         break;
   }
   return flying ? center(root) : from;
}

void kick_drone(App *g, Robot *r)
{
   V delta = mul(r->recoil, 50 * DT);
   Stop hit = trace(g->level->routes, r->pos, delta, v(.32, .32, .32));
   r->pos = add(r->pos, mul(delta, hit.fraction));
   if (hit.fraction < 1)
      r->recoil = ZERO;
}

// Search bookkeeping has no effect after this query. Never record it.
static V grid_route(App *g, V from, V goal, V extent, bool flying, bool breach)
{
   fw_alloc_t *scratch = g->game->frame;
   fw_alloc_tmp_t mark = fw_alloc_tmp_begin(scratch);
   size_t cells = flying ? AIR : DECK;
   int *work = fw_alloc_push_uninit(scratch, 2 * cells * sizeof(int));
   V result = work ? search_grid(g->level->routes, work, work + cells, from, goal, extent, flying, breach) : from;
   fw_alloc_tmp_end(&mark);
   return result;
}

static bool reserve_search(App *g, Robot *r)
{
   Routes *nav = g->level->routes;
   int i = r - g->sim->m.enemy;
   if (nav->granted[i])
      nav->granted[i] = false;
   else if (nav->searches)
      nav->searches--;
   else
   {
      nav->waiting[i] = true;
      return false;
   }
   return true;
}

static V flight(App *g, Robot *r, V target)
{
   Routes *nav = g->level->routes;
   target.y = height(0);
   if (trace(nav, r->pos, sub(target, r->pos), v(.32, .32, .32)).fraction == 1)
   {
      r->waypoint = ZERO;
      return target;
   }
   if (len(sub(r->pos, r->waypoint)) < .002f)
      r->waypoint = ZERO;
   if (len(sub(target, r->goal)) > 1.5f)
   {
      r->waypoint = ZERO;
      r->retry = 0;
   }
   if ((!r->waypoint.y || g->sim->m.ticks >= r->repath) && g->sim->m.ticks >= r->retry && reserve_search(g, r))
   {
      r->goal = target;
      r->waypoint = grid_route(g, r->pos, target, v(.32, .32, .32), true, false);
      r->repath = g->sim->m.ticks + 48;
      if (len(sub(r->pos, r->waypoint)) < .002f)
      {
         r->waypoint = ZERO;
         r->retry = g->sim->m.ticks + 24;
      }
   }
   return r->waypoint.y ? r->waypoint : r->pos;
}

static V ground(App *g, Robot *r, V target, V extent)
{
   fw_nav_agent_t *agent = bot_agent(g, r - g->sim->m.enemy);
   fw_nav_status_t status = fw_nav_status(agent);
   target.y = r->pos.y;
   if (trace(g->level->routes, r->pos, sub(target, r->pos), extent).fraction == 1)
   {
      r->navigating = false;
      r->waypoint = ZERO;
      return target;
   }
   // A navmesh corner can be reachable for a round agent but too tight for
   // the box used by movement. If actual progress stops, make one local
   // detour using the same clearance test, then hand back to Fieldwork.
   // An unreachable route can mean every door is barricaded. Plan
   // toward a real opening but keep all props solid on the actual step.
   bool breach = status == FW_NAV_UNREACHABLE;
   if (r->waypoint.y && len(sub(target, r->goal)) > 1.5f)
   {
      r->waypoint = ZERO;
      r->navigating = false;
   }
   if (r->waypoint.y && len(sub(r->waypoint, r->pos)) > .12f && g->sim->m.ticks < r->repath &&
       trace_boxes(g->level->routes, r->pos, sub(r->waypoint, r->pos), extent, breach ? g->level->routes->fixed : g->level->routes->count)
               .fraction == 1)
      return r->waypoint;
   bool continueDetour = r->waypoint.y && g->sim->m.ticks < r->repath;
   if (continueDetour && !reserve_search(g, r))
      return r->pos;
   if (r->waypoint.y)
   {
      r->waypoint = ZERO;
      r->navigating = false;
   }
   if (!r->navigating || len(sub(r->anchor, r->pos)) > .36f)
   {
      r->anchor = r->pos;
      r->progress = g->sim->m.ticks;
   }
   if ((continueDetour || (breach && r->navigating && g->sim->m.ticks >= r->repath) || g->sim->m.ticks - r->progress >= 48 ||
        (r->navigating && status == FW_NAV_BLOCKED)) &&
       (continueDetour || reserve_search(g, r)))
   {
      r->goal = target;
      r->progress = g->sim->m.ticks;
      V detour = grid_route(g, r->pos, target, extent, false, breach);
      if (len(sub(detour, r->pos)) > .15f)
      {
         r->waypoint = detour;
         if (!continueDetour)
            r->repath = g->sim->m.ticks + (breach ? 48 : 480);
         return detour;
      }
   }
   if (!r->navigating || status == FW_NAV_BLOCKED ||
       (g->sim->m.ticks >= r->repath && (len(sub(target, r->goal)) > .65f || status != FW_NAV_FOLLOWING)))
   {
      r->navigating = true;
      r->goal = target;
      r->repath = g->sim->m.ticks + 18;
      fw_nav_set_goal(agent, flat(target));
   }
   V next;
   status = fw_nav_waypoint(g->level->nav[r->kind == HEAVY], agent, flat(r->pos), &next);
   if (status == FW_NAV_PENDING)
      return r->pos;
   if (status == FW_NAV_FOLLOWING)
      return v(next.x, r->pos.y, next.z);
   return target;
}

void pursue(App *g, Robot *r, V target, float speed)
{
   bool flying = r->kind == DRONE;
   float radius = flying ? .32f : r->kind == HEAVY ? .65f : .34f;
   V extent = v(radius, flying ? radius : botHeight(r->kind) * .5f - .01f, radius);
   V next = flying ? flight(g, r, target) : ground(g, r, target, extent);
   V toward = sub(next, r->pos);
   V request = mul(unit(toward), fminf(speed * DT, len(toward)));
   V avoid = ZERO;
   for (int i = 0; i < ENEMIES; i++)
   {
      Robot *other = g->sim->m.enemy + i;
      if (other == r || !other->hp || (other->kind == DRONE) != flying)
         continue;
      V diff = sub(r->pos, other->pos);
      if (!flying)
         diff = flat(diff);
      float gap = len(diff), spacing = radius + (other->kind == HEAVY ? .65f : .34f) + .15f;
      if (gap < spacing)
         avoid = add(avoid, mul(unit(diff), 1 - gap / spacing));
   }
   // Separation cannot cancel forward progress in a narrow doorway.
   V step = add(request, mul(avoid, speed * DT * fminf(1.4f, .8f / fmaxf(.01f, len(avoid)))));
   if (len(step) > speed * DT)
      step = mul(unit(step), speed * DT);
   Stop hit = trace(g->level->routes, r->pos, step, extent);
   V actual = mul(step, hit.fraction);
   if (hit.fraction < 1)
   {
      if (flying)
         r->waypoint = ZERO;
      V slide = sub(step, mul(hit.normal, dot(hit.normal, step)));
      if (len(slide) < speed * DT * .02f && !flying)
         slide =
             mul(cross(up(1), hit.normal), copysignf(speed * DT, dot(sub(target, r->pos), cross(up(1), hit.normal))));
      else if (!flying)
         slide = mul(unit(slide), speed * DT);
      slide = mul(slide, 1 - hit.fraction);
      Stop side = trace(g->level->routes, add(r->pos, actual), slide, extent);
      actual = add(actual, mul(slide, side.fraction));
      // Give a moving barricade time to settle and the mesh time to reroute.
      // If no passage opens, spaced impulses replace continuous pushing.
      if (!flying && hit.prop >= 0 && ++r->stalled >= 36)
      {
         fw_body_t *b = body(g, g->level->furn[hit.prop].id);
         float impulse = r->kind == HEAVY ? 2.25f : .68f;
         V center = g->sim->m.prop[hit.prop].pos;
         if (fw_body_push(b, mul(hit.normal, -impulse * fw_body_mass(b)), center))
         {
            V contact = sub(r->pos, mul(hit.normal, radius));
            contact.y = center.y;
            cue(g, contact, contact, FX_SPARK, S_WOOD_HIT);
         }
         r->stalled = 0;
      }
   }
   else
      r->stalled = 0;
   if (!flying)
      fw_nav_record_motion(bot_agent(g, r - g->sim->m.enemy), request, actual);
   r->pos = add(r->pos, actual);
}
