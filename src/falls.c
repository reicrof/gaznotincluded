#include "poses.h"

_Static_assert(FALLS <= FW_RAGDOLL_MAX_INSTANCES, "Rebuild Fieldwork with support for all robot falls");

// A presentation record survives a rewind. A simulation instance does not.
void clear_falls(App *g)
{
   fw_ragdoll_destroy(g->fallen.scene);
   g->fallen = (FallenRobots){0};
}

// A seek within the same lodge can keep all its static collision shapes.
void reset_falls(App *g)
{
   fw_ragdoll_clear(g->fallen.scene);
   g->fallen = (FallenRobots){.scene = g->fallen.scene};
}

bool valid_fall(const RobotFall *f)
{
   return f->serial && f->slot < ENEMIES && f->kind < DRONE && len(f->pos) < 2000 &&
          len(sub(f->hit, f->pos)) < 5 && len(f->impulse) < 1000 && len(f->travel) <= 2 &&
          fabsf(f->yaw) < 100000 && fabsf(f->time) < 1000000 && fabsf(f->stride) < 100000 &&
          fabsf(f->timer) < 100 && fabsf(f->rest) < 100 && fabsf(f->flash) < 100 &&
          fabsf(f->weight) <= 2 && fabsf(f->air) <= 2 && fabsf(f->speed) < 100;
}

static int fall_slot(const App *g)
{
   const Simulation *s = g->sim;
   for (int i = 0; i < FALLS; i++)
      if (!s->falls[i].serial || s->m.ticks - s->falls[i].tick >= FALL_TICKS)
         return i;

   // Only query the solver if the pool is full. Keep moving bodies visible.
   int pick = -1;
   for (int i = 0; i < FALLS; i++)
   {
      const RobotFall *f = s->falls + i;
      if ((pick < 0 || s->m.ticks - f->tick > s->m.ticks - s->falls[pick].tick) &&
          g->fallen.serial[i] == f->serial &&
          fw_ragdoll_sleeping(g->fallen.scene, g->fallen.id[i]))
         pick = i;
   }
   return pick;
}

void record_fall(App *g, int slot, V hit, V impulse)
{
   int pick = fall_slot(g);
   if (pick < 0)
      return;
   Simulation *s = g->sim;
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
   fw_alloc_tmp_t scope = fw_alloc_tmp_begin(g->game->frame);
   fw_ragdoll_spawn_t spawn = {.rig = robot_rig(g), .pose = robot_release_pose(g, f, g->game->frame),
       .fallback_velocity = mul(f->travel, f->speed)};
   FallenRobots *r = &g->fallen;
   if (fw_ragdoll_spawn(r->scene, &spawn, r->id + i) == FW_RAGDOLL_OK)
   {
      r->serial[i] = f->serial;
      fw_ragdoll_push(r->scene, r->id[i], f->impulse, f->hit);
   }
   fw_alloc_tmp_end(&scope);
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
   // Unsigned ages work across tick rollover. A backwards seek also
   // exceeds the lifetime of every solver instance.
   if (r->scene && now - r->tick >= FALL_TICKS)
      reset_falls(g);

   int pending[FALLS], count = 0;
   unsigned oldest = 0;
   bool retained = false;
   for (int i = 0; i < FALLS; i++)
   {
      const RobotFall *f = g->sim->falls + i;
      unsigned age = now - f->tick;
      bool active = f->serial && age < FALL_TICKS;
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
      r->tick = now - oldest;
      if (!count)
         return;
   }
   if (!r->scene)
   {
      r->scene = lodge_scene(&g->sim->lodge);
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
      if (r->tick == now)
         break;
      fw_ragdoll_step(r->scene);
      r->tick++;
   }
}
