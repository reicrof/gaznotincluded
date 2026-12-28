#include "character_internal.h"

_Static_assert(FALLS <= FW_RAGDOLL_MAX_INSTANCES, "Rebuild Fieldwork with support for all robot falls");

// A presentation record survives a rewind. A simulation instance does not.
void clear_falls(App *g)
{
   fw_ragdoll_destroy(g->fallen.scene);
   g->fallen = (FallenRobots){0};
}

bool valid_fall(const RobotFall *f)
{
   return f->serial && f->slot < ENEMIES && f->kind < DRONE && len(f->pos) < 2000 &&
          len(sub(f->hit, f->pos)) < 5 && len(f->impulse) < 1000 && len(f->travel) <= 2 &&
          fabsf(f->yaw) < 100000 && fabsf(f->time) < 1000000 && fabsf(f->stride) < 100000 &&
          fabsf(f->timer) < 100 && fabsf(f->rest) < 100 && fabsf(f->flash) < 100 &&
          fabsf(f->weight) <= 2 && fabsf(f->air) <= 2 && fabsf(f->speed) < 100;
}

// Only impulses and clipped paths enter the timeline. A headless recorder
// can supply them without loading or advancing a visual robot rig.
static fw_radial_impulse_t frag_field(V origin)
{
   return (fw_radial_impulse_t){.origin = origin, .radius = FRAG_RADIUS, .strength = 48, .upward_bias = 1.2f,
       .category_mask = FW_PHYSICS_CATEGORY_DEFAULT, .occlude = true};
}

bool valid_impact(const FallImpact *e)
{
   return e->serial && e->kind >= FALL_SHOT && e->kind <= FALL_PROP && len(e->origin) < 2000 &&
          len(e->delta) <= 256 && e->radius >= 0 && e->radius <= 5;
}

// Releases occupy consecutive ring slots, including simultaneous kills. The
// release 64 places later supplies the exact fade start on hosts, guests and
// isolated review frames. No wall clock or solver state decides eviction.
static unsigned fade_ticks(const Simulation *s, int i, unsigned now)
{
   const RobotFall *f = &s->falls[i], *next = &s->falls[(i + FALL_LIMIT) % FALLS];
   if (!f->serial || now - f->tick > INT32_MAX)
      return FALL_FADE;
   if (!next->serial || next->serial - f->serial > INT32_MAX || now - next->tick > INT32_MAX)
      return 0;
   return now - next->tick;
}

bool fall_visible(const Simulation *s, int i, unsigned tick)
{
   return fade_ticks(s, i, tick) < FALL_FADE;
}

static unsigned elapsed_fade(const App *g, int i, unsigned tick)
{
   unsigned age = fade_ticks(g->sim, i, tick);
   if (age < FALL_FADE && g->fallen.ending)
      age += g->sim->now - g->fallen.ended_at;
   return age;
}

float fall_fade(const App *g, int i, float alpha)
{
   unsigned ticks = elapsed_fade(g, i, g->fallen.tick);
   if (!ticks)
      return 0;
   float t = clamp((ticks - 1 + alpha) / FALL_FADE, 0, 1);
   return t * t * (3 - 2 * t);
}

static void remember_impact(Simulation *s, FallImpact e)
{
   // Keep blasts independent of automatic fire. Do not discard inputs that
   // are still needed to reconstruct a sleeping robot after a seek.
   int start = e.kind == FALL_BLAST ? 0 : FALL_BLASTS;
   int end = e.kind == FALL_BLAST ? FALL_BLASTS : FALL_IMPACTS;
   for (int i = start; i < end; ++i)
   {
      FallImpact *old = s->impacts + i;
      if (old->serial && s->m.ticks - old->tick < IMPACT_TICKS)
         continue;
      if (!++s->impactSerial)
         ++s->impactSerial;
      e.serial = s->impactSerial;
      e.tick = s->m.ticks;
      *old = e;
      return;
   }
}

void frag_impulse(App *g, V origin)
{
   Simulation *s = g->sim;
   fw_radial_impulse_t blast = frag_field(origin);
   fw_physics_radial_impulse(g->level->world, blast);
   // Furniture uses unit density. The articulated limbs use authored densities.
   blast.category_mask = CONTACT_FURNITURE;
   blast.strength = .8f;
   fw_physics_radial_impulse(g->level->world, blast);
   for (int i = 0; i < FALLS; ++i)
      if (fall_visible(s, i, s->m.ticks))
      {
         remember_impact(s, (FallImpact){.kind = FALL_BLAST, .origin = origin});
         break;
      }
}

// Same oriented hit boxes as the furniture query. Round limbs use their
// local bounding boxes. The shot still stops at its original gameplay hit.
static bool pick_limb(const fw_shape_t *s, fw_pick_ray_t *ray)
{
   V size;
   if (s->type == FW_COLLIDER_BOX)
      size = s->size;
   else if (s->type == FW_COLLIDER_CAPSULE)
      size = v(2 * s->capsule.radius, s->capsule.height, 2 * s->capsule.radius);
   else if (s->type == FW_COLLIDER_SPHERE)
      size = mul(v(2, 2, 2), s->radius);
   else
      return false;
   V p = sub(ray->origin, s->center), d = ray->direction;
   fw_pick_ray_t local = {v(dot(p, s->axes[0]), dot(p, s->axes[1]), dot(p, s->axes[2])),
                          v(dot(d, s->axes[0]), dot(d, s->axes[1]), dot(d, s->axes[2])), ray->range};
   fw_surface_hit_t hit;
   if (!fw_pick_boxes(fw_unit_cube(), &(fw_instance_t){.size = size}, local, &hit))
      return false;
   ray->range = hit.distance;
   return true;
}

static bool near_path(V center, fw_pick_ray_t ray, float radius)
{
   V gap = sub(center, ray.origin);
   gap = sub(gap, mul(ray.direction, clamp(dot(gap, ray.direction), 0, ray.range)));
   return dot(gap, gap) <= radius * radius;
}

static bool robot_shot(App *g, const FallImpact *e, bool apply)
{
   FallenRobots *r = &g->fallen;
   fw_pick_ray_t ray = {e->origin, unit(e->delta), len(e->delta)};
   int closest = -1;
   unsigned part = 0;
   for (int i = 0; i < FALLS; ++i)
   {
      const RobotFall *f = g->sim->falls + i;
      unsigned age = e->tick - f->tick;
      if (!age || !fall_visible(g->sim, i, e->tick))
         continue;
      if (!r->scene)
      {
         // Conservative filter for a recorder without a presentation scene.
         if (near_path(f->pos, ray, 3 + 8 * fminf(age, IMPACT_TICKS) * DT))
            return true;
         continue;
      }
      V center;
      if (r->serial[i] != f->serial || !fw_ragdoll_center(r->scene, r->id[i], &center) || !near_path(center, ray, 2))
         continue;
      fw_debris_shape_t shapes[LIMBS];
      unsigned n = fw_ragdoll_shapes(r->scene, r->id[i], shapes, LIMBS);
      for (unsigned j = 0; j < n && j < LIMBS; ++j)
         if (pick_limb(&shapes[j].shape, &ray))
         {
            if (!apply)
               return true;
            closest = i;
            part = shapes[j].key;
         }
   }
   if (closest < 0)
      return false;
   V point = add(ray.origin, mul(ray.direction, ray.range));
   // Carry the sleeping island off its support, then let the hit limb twist.
   fw_ragdoll_add_velocity(r->scene, r->id[closest], mul(ray.direction, .85f));
   return fw_ragdoll_push_part(r->scene, r->id[closest], part, mul(ray.direction, 16), point);
}

void fall_shot(App *g, V from, V to)
{
   FallImpact e = {.tick = g->sim->m.ticks, .kind = FALL_SHOT, .origin = from, .delta = sub(to, from)};
   if (len(e.delta) < .0001f)
      return;
   // Survivor limbs are actual world bodies. Never let the cosmetic
   // solver decide whether to queue a gameplay impulse.
   fw_pick_ray_t ray = {from, unit(e.delta), len(e.delta)};
   fw_body_t *hit = NULL;
   for (int i = 0; i < MAXP; ++i)
   {
      const fw_ragdoll_actor_t *a = g->level->downed + i;
      for (unsigned j = 0; j < a->count; ++j)
      {
         fw_body_t *b = body(g, a->bodies[j]);
         fw_shape_t shape;
         if (b && fw_body_shapes(b, 1, &shape, 1) && pick_limb(&shape, &ray))
            hit = b;
      }
   }
   if (hit)
      fw_body_push(hit, mul(ray.direction, 29), add(from, mul(ray.direction, ray.range)));
   if (robot_shot(g, &e, false))
      remember_impact(g->sim, e);
}

static bool prop_sweep(App *g, const FallImpact *e, bool apply)
{
   FallenRobots *r = &g->fallen;
   fw_pick_ray_t ray = {e->origin, unit(e->delta), len(e->delta)};
   bool hit = false;
   for (int i = 0; i < FALLS; ++i)
   {
      V center;
      unsigned age = e->tick - g->sim->falls[i].tick;
      if (!age || !fall_visible(g->sim, i, e->tick) || r->serial[i] != g->sim->falls[i].serial ||
          !fw_ragdoll_center(r->scene, r->id[i], &center))
         continue;
      fw_instance_t target = {.center = center, .size = mul(v(2, 2, 2), e->radius + .3f)};
      fw_surface_hit_t h;
      if (!fw_pick_boxes(fw_unit_cube(), &target, ray, &h) || dot(h.normal, ray.direction) >= 0)
         continue;
      if (!apply)
         return true;
      hit |= fw_ragdoll_add_velocity(r->scene, r->id[i], mul(ray.direction, fminf(4, .45f * ray.range / DT)));
   }
   return hit;
}

void fall_props(App *g)
{
   Simulation *s = g->sim;
   if (!g->fallen.scene || !fw_ragdoll_stats(g->fallen.scene).bursts)
      return;
   for (int i = 0; i < PROPS; ++i)
   {
      const Furniture *f = g->level->furn + i;
      V from = fw_entity_pose(g->reg, f->id, 0).position;
      V motion = sub(s->m.prop[i].pos, from);
      if (dot(motion, motion) < 4 * DT * DT)
         continue;
      FallImpact e = {.tick = s->m.ticks, .kind = FALL_PROP, .origin = from, .delta = motion,
                      .radius = .5f * fmaxf(f->size.x, f->size.z)};
      if (prop_sweep(g, &e, false))
         remember_impact(s, e);
   }
}

static void apply_impacts(App *g)
{
   FallenRobots *r = &g->fallen;
   for (int i = 0; i < FALL_IMPACTS; ++i)
   {
      const FallImpact *e = g->sim->impacts + i;
      if (!e->serial || e->serial == r->applied[i] || r->tick - e->tick > (g->guest ? 30u : 0u))
         continue;
      r->applied[i] = e->serial;
      if (e->kind == FALL_SHOT)
         robot_shot(g, e, true);
      else if (e->kind == FALL_PROP)
         prop_sweep(g, e, true);
      else
         for (int j = 0; j < FALLS; ++j)
            if (r->serial[j] && fall_visible(g->sim, j, e->tick))
               fw_ragdoll_radial_impulse(r->scene, r->id[j], frag_field(e->origin));
   }
}

void record_fall(App *g, int slot, V hit, V impulse)
{
   Simulation *s = g->sim;
   // Never cut a fade short if a burst fills both halves of the ring.
   unsigned pick = s->fallSerial % FALLS;
   if (fall_visible(s, pick, s->m.ticks))
      return;
   const Robot *r = s->m.enemy + slot;
   const Gait *a = s->gait + MAXP + slot;
   if (!++s->fallSerial)
      ++s->fallSerial;
   s->falls[pick] = (RobotFall){.serial = s->fallSerial, .tick = s->m.ticks, .slot = slot, .kind = r->kind,
       .pos = r->pos, .yaw = r->yaw, .timer = r->timer, .rest = r->rest, .flash = r->flash, .time = s->time,
       .hit = hit, .impulse = impulse, .travel = a->travel, .stride = a->stride, .weight = a->weight,
       .speed = a->speed, .air = a->air};
}

// Use the same settings for robot drops and previews. The release and shin
// push tests cover settling and rebound in both debug and optimized builds.
fw_ragdoll_config_t character_physics(void)
{
   return (fw_ragdoll_config_t){.gravity = {0, -18, 0}, .substeps = 3, .iterations = 20};
}

static fw_ragdoll_scene_t *lodge_scene(const Lodge *l)
{
   fw_ragdoll_config_t config = character_physics();
   config.capacity = FALLS;
   config.max_static = l->ns;
   fw_ragdoll_scene_t *scene = fw_ragdoll_create(config);
   if (!scene)
      return NULL;
   for (int i = 0; i < l->ns; i++)
   {
      Wall w = l->solid[i];
      float c = cosf(w.tilt), s = sinf(w.tilt);
      fw_shape_t shape = {.center = w.p, .size = w.sz, .axes = {{1, 0, 0}, {0, c, s}, {0, -s, c}}};
      if (!fw_ragdoll_add_static(scene, shape))
      {
         fw_ragdoll_destroy(scene);
         return NULL;
      }
   }
   return scene;
}

static void spawn_fall(App *g, int i)
{
   const RobotFall *f = g->sim->falls + i;
   FallenRobots *r = &g->fallen;
   Gait gait = {.travel = f->travel, .speed = f->speed, .stride = f->stride, .weight = f->weight, .air = f->air};
   Robot robot = {.pos = f->pos, .yaw = f->yaw, .timer = f->timer, .rest = f->rest, .flash = f->flash,
                  .kind = f->kind, .hp = 1};
   // The slot may already contain another robot when this event arrives.
   fw_animators_t actors = fw_animators(NULL, g->animations, g->charactersReady);
   Character c = robot_character(MAXP + f->slot, &robot, gait, f->time);
   fw_animated_actor_t source = fw_animator_sample(actors, (Id){0}, c.animation, &c);
   fw_ragdoll_spawn_t spawn = {.animation = &source, .frame = g->game->frame,
       .fallback_velocity = mul(f->travel, f->speed), .impact = {.point = f->hit, .impulse = f->impulse, .part = -1}};
   if (fw_ragdoll_spawn(r->scene, &spawn, r->id + i) == FW_RAGDOLL_OK)
   {
      r->serial[i] = f->serial;
      // An unreliable blast packet may arrive before this robot's release.
      // Catch up just the late robot without kicking its neighbours twice.
      if (g->guest)
         for (int j = 0; j < FALL_BLASTS; ++j)
         {
            const FallImpact *e = g->sim->impacts + j;
            if (e->serial && r->applied[j] == e->serial && fall_visible(g->sim, i, e->tick))
               fw_ragdoll_radial_impulse(r->scene, r->id[i], frag_field(e->origin));
         }
   }
}

void tick_falls(App *g)
{
   if (!robot_rig(g))
      return;
   unsigned now = g->sim->m.ticks;
   FallenRobots *r = &g->fallen;
   if (g->guest && playing(g))
   {
      // Fill the two ticks between host snapshots. Ignore small backwards
      // corrections to this cosmetic clock when a packet arrives late.
      unsigned since = g->sim->now - g->mp.arrived;
      now += since < 3 ? since : 2;
      if (r->scene && r->tick - now <= 3)
         now = r->tick;
   }
   // Rebuild on a backwards seek or a jump beyond the available impact history.
   if (r->scene && now - r->tick > IMPACT_TICKS)
      clear_falls(g);
   // Match time freezes on the results screen. Finish any ongoing fades
   // and start fading the remaining bodies using the presentation clock.
   if (!g->reviewLevel && g->sim->m.phase >= WIN && !r->ending)
   {
      r->ending = true;
      r->ended_at = g->sim->now;
   }

   int pending[FALLS], count = 0;
   unsigned oldest = 0;
   bool retained = false;
   for (int i = 0; i < FALLS; i++)
   {
      const RobotFall *f = g->sim->falls + i;
      unsigned age = now - f->tick;
      bool active = elapsed_fade(g, i, now) < FALL_FADE;
      if (r->serial[i] && (!active || r->serial[i] != f->serial))
      {
         fw_ragdoll_remove(r->scene, r->id[i]);
         r->serial[i] = 0;
         r->id[i].value = 0;
      }
      if (!active)
         continue;
      if (r->serial[i])
         retained = true;
      else
         pending[count++] = i;
      if (age > oldest)
         oldest = age;
   }
   if (!retained)
   {
      // Bound reconstruction cost even when the first kill was hours ago.
      r->tick = now - (oldest < IMPACT_TICKS ? oldest : IMPACT_TICKS);
      if (!count)
         return;
   }
   if (!r->scene)
   {
      r->scene = lodge_scene(&g->level->lodge);
      if (!r->scene)
         return;
   }
   // Restore or seek by replaying only the surviving release events. Several
   // views of the same tick never advance the solver a second time.
   for (;;)
   {
      int waiting = 0;
      for (int j = 0; j < count; j++)
      {
         int i = pending[j];
         if (now - g->sim->falls[i].tick >= now - r->tick)
            spawn_fall(g, i);
         else
            pending[waiting++] = i;
      }
      count = waiting;
      apply_impacts(g);
      if (r->tick == now)
         break;
      fw_ragdoll_step(r->scene);
      r->tick++;
   }
}
