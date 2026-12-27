#include "poses.h"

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

void record_fall(App *g, int slot, V hit, V impulse)
{
   Simulation *s = g->sim;
   const Robot *r = s->m.enemy + slot;
   const Gait *a = s->gait + MAXP + slot;
   int pick = -1;
   for (int i = 0; i < FALLS; i++)
   {
      RobotFall *f = s->falls + i;
      if (!f->serial || s->m.ticks - f->tick >= FALL_TICKS)
      {
         pick = i;
         break;
      }
      if ((pick < 0 || f->tick < s->falls[pick].tick) && g->fallen.serial[i] == f->serial &&
          fw_ragdoll_sleeping(g->fallen.scene, g->fallen.id[i]))
         pick = i;
   }
   if (pick < 0)
      return;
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
   return (fw_ragdoll_config_t){.gravity = {0, -18, 0}, .substeps = 4, .iterations = 19};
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
   Gait gait = {.travel = f->travel, .speed = f->speed, .stride = f->stride, .weight = f->weight, .air = f->air};
   Robot robot = {.pos = f->pos, .yaw = f->yaw, .timer = f->timer, .rest = f->rest, .flash = f->flash,
                  .kind = f->kind, .hp = 1};
   fw_alloc_tmp_t scope = fw_alloc_tmp_begin(g->game->frame);
   Models m = {.g = g, .frame = g->game->frame, .captureGait = &gait, .captureTime = f->time};
   automaton(&m, MAXP + f->slot, &robot);
   fw_ragdoll_spawn_t spawn = {.rig = character_rig(g, AVATARS), .pose = m.captured,
       .fallback_velocity = mul(f->travel, f->speed)};
   FallenRobots *r = &g->fallen;
   r->serial[i] = f->serial;
   if (fw_ragdoll_spawn(r->scene, &spawn, r->id + i) == FW_RAGDOLL_OK)
      fw_ragdoll_push(r->scene, r->id[i], f->impulse, f->hit);
   fw_alloc_tmp_end(&scope);
}

void tick_falls(App *g)
{
   if (!character_rig(g, AVATARS))
      return;
   unsigned now = g->sim->m.ticks;
   FallenRobots *r = &g->fallen;
   if (g->guest && playing(g))
   {
      // Fill the two ticks between host snapshots. Ignore small backwards
      // corrections to this cosmetic clock when a packet arrives late.
      unsigned since = g->sim->now - g->mp.arrived;
      now += since < 3 ? since : 2;
      if (now < r->tick && r->tick - now <= 3)
         now = r->tick;
   }
   unsigned first = now;
   bool any = false;
   for (int i = 0; i < FALLS; i++)
   {
      const RobotFall *f = g->sim->falls + i;
      bool active = f->serial && now - f->tick < FALL_TICKS;
      if (r->serial[i] && (!active || r->serial[i] != f->serial))
      {
         fw_ragdoll_remove(r->scene, r->id[i]);
         r->serial[i] = 0;
         r->id[i].value = 0;
      }
      if (!active)
         continue;
      any = true;
      if (f->tick < first)
         first = f->tick;
   }
   if (!any)
   {
      r->tick = now;
      return;
   }
   if (!r->scene || now < r->tick || now - r->tick >= FALL_TICKS)
   {
      clear_falls(g);
      r->scene = lodge_scene(&g->sim->lodge);
      if (!r->scene)
         return;
      r->tick = first;
   }
   // Restore or seek by replaying only the surviving release events. Several
   // views of the same tick never advance the solver a second time.
   for (;;)
   {
      for (int i = 0; i < FALLS; i++)
      {
         const RobotFall *f = g->sim->falls + i;
         if (f->serial && !r->serial[i] && f->tick <= r->tick && now - f->tick < FALL_TICKS)
            spawn_fall(g, i);
      }
      if (r->tick == now)
         break;
      fw_ragdoll_step(r->scene);
      r->tick++;
   }
}
