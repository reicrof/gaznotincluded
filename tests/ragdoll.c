#include "character_internal.h"
#include <limits.h>

static bool push(fw_editor_ragdoll_state_t *p, V point, V normal)
{
   return fw_editor_ragdoll_push(p, point, add(up(22), mul(normal, -32)));
}

bool check_fall_isolation(App *host)
{
   // Borrow the live level in a separate presentation. The headless fixture
   // already has a compatible skeleton, so no renderer is needed.
   fw_alloc_t *frame = host->game->frame;
   fw_alloc_tmp_t tmp = fw_alloc_tmp_begin(frame);
   App *g = fw_alloc_push_struct(frame, App);
   g->level = host->level;
   g->sim = host->sim;
   g->game = host->game;
   g->actors = fw_alloc_push_struct_array(frame, CharacterRig, ACTORS);
   g->actors[AVATARS] = *host->authorityRig;
   g->animations = fw_alloc_push_struct_array(frame, fw_animator_binding_t, ACTORS);
   g->animations[AVATARS] = character_binding(g->actors + AVATARS);
   g->charactersReady = ACTORS;
   unsigned start = g->sim->m.ticks;
   bool ok = true;
   for (int i = 0; i < 12 && ok; i++)
   {
      uint64_t before = replay_digest(g->game, 0);
      tick_falls(g);
      ok = before == replay_digest(g->game, 0) && fw_ragdoll_stats(g->fallen.scene).bursts == FALLS;
      ++g->sim->m.ticks;
   }
   g->sim->m.ticks = start;
   clear_falls(g);
   fw_alloc_tmp_end(&tmp);
   return ok;
}

// Exercise the inspector's actual rig, clip samples and floor. Compare body
// centres across the first simulated tick, not just the two release poses.
static bool check_releases(App *g, fw_alloc_t *frame)
{
   fw_editor_ragdoll_state_t p = {0};
   fw_editor_ragdoll_init(&p, &g->actors[AVATARS].definition);
   g->inspected = AVATARS;
   fw_editor_ragdoll_desc_t desc = character_preview(g, frame);
   const CharacterRig *robot = g->actors + g->inspected;
   unsigned clips = fw_rig_clip_count(robot->rig), longest = 0;
   float worst = 0, idle = 0, head_travel = 0;
   unsigned total = 0, stops = 0;
   bool ok = true;
   for (unsigned i = 0; ok && i < clips; ++i)
   {
      const fw_animation_clip_t *clip = fw_rig_clip_at(robot->rig, i);
      for (int k = 0; ok && k < 4; ++k)
      {
         fw_alloc_tmp_t tmp = fw_alloc_tmp_begin(frame);
         g->preview = (fw_editor_animation_t){.active = true, .clip = i, .time = k * .25f * clip->duration};
         fw_editor_ragdoll_reset(&p, &desc);
         fw_debris_shape_t before[LIMBS], after[LIMBS];
         ok = p.scene && !p.status && fw_ragdoll_shapes(p.scene, p.id, before, LIMBS) == LIMBS;
         for (int j = 1; ok && j < LIMBS; ++j)
         {
            fw_joint_state_t joint;
            ok = fw_ragdoll_joint(p.scene, p.id, j, &joint) && len(sub(joint.a, joint.b)) < .0001f &&
                 (p.parts[j].joint.type != FW_JOINT_HINGE || joint.swing < .0001f);
         }
         if (ok)
         {
            fw_editor_ragdoll_step(&p);
            ok = fw_ragdoll_shapes(p.scene, p.id, after, LIMBS) == LIMBS;
         }
         for (int j = 0; ok && j < LIMBS; ++j)
         {
            float distance = len(sub(before[j].shape.center, after[j].shape.center));
            ok = before[j].key == after[j].key && distance < .015f;
            worst = fmaxf(worst, distance);
            if (!k && clip == robot->clip[Idle])
            {
               idle = fmaxf(idle, distance);
               ok = ok && distance < .004f;
            }
         }
         // Drop the starting pose of every clip until the whole island sleeps.
         if (ok && !k)
         {
            // Count entries into the 1 mrad hard-stop tolerance, not dwell time.
            bool at_stop[LIMBS] = {0};
            fw_joint_state_t head;
            ok = fw_ragdoll_joint(p.scene, p.id, HEAD_PART, &head);
            while (ok && p.ticks < 600 && !fw_ragdoll_sleeping(p.scene, p.id))
            {
               fw_editor_ragdoll_step(&p);
               for (int j = 1; ok && j < LIMBS; ++j)
               {
                  fw_joint_state_t joint = {0};
                  ok = fw_ragdoll_joint(p.scene, p.id, j, &joint) && len(sub(joint.a, joint.b)) < .05f;
                  if (j == HEAD_PART)
                  {
                     head_travel += hypotf(joint.angle - head.angle, joint.swing - head.swing);
                     head = joint;
                  }
                  bool hit = joint.at_upper || joint.at_lower || joint.at_cone;
                  if (hit && !at_stop[j])
                     ++stops;
                  at_stop[j] = hit;
               }
            }
            ok = ok && fw_ragdoll_sleeping(p.scene, p.id);
            total += p.ticks;
            if (p.ticks > longest)
               longest = p.ticks;
         }
         if (!ok)
            fprintf(stderr, "Unstable release of %s at %.3f s, tick %u\n",
                clip->name, g->preview.time, p.ticks);
         fw_editor_ragdoll_close(&p);
         fw_alloc_tmp_end(&tmp);
      }
   }
   if (ok)
      printf("Robot: %u poses, first tick %.2f mm idle / %.2f mm peak, %u stops in %u drops, "
             "sleep %.2f s mean / %u ticks max, head travel %.3f rad mean\n",
          clips * 4, idle * 1000, worst * 1000, stops, clips, total * DT / clips, longest,
          head_travel / clips);
   return ok;
}

// Reproduce three real mesh hits across LowerLeg_L in the robot's idle pose.
// Measure upward travel from a running low so the initial fall is excluded.
static bool check_shin_push(App *g, fw_alloc_t *frame)
{
   static const struct { V point, normal; } hits[] = {
       {{.112567075f, .247390151f, .091318846f}, {-.482067972f, -.27179423f, .832909524f}},
       {{.142496124f, .250854671f, .102867126f}, {-.125597149f, -.334565163f, .933965385f}},
       {{.174029097f, .244757414f, .082543135f}, {.425152928f, -.237769961f, .873332977f}}};
   fw_editor_ragdoll_state_t p = {0};
   fw_editor_ragdoll_init(&p, &g->actors[AVATARS].definition);
   g->inspected = AVATARS;
   fw_editor_ragdoll_desc_t desc = character_preview(g, frame);
   g->preview = (fw_editor_animation_t){.active = true, .physics = true};
   const fw_rig_t *rig = g->actors[g->inspected].rig;
   int toes[] = {fw_rig_joint(rig, "Toes_R"), fw_rig_joint(rig, "Toes_L")};
   float worst = 0, depth = 0, turn = 0, tilt = 0;
   for (int i = 0; i < COUNT(hits); ++i)
   {
      fw_alloc_tmp_t tmp = fw_alloc_tmp_begin(frame);
      fw_editor_ragdoll_reset(&p, &desc);
      bool ok = p.scene && push(&p, hits[i].point, hits[i].normal);
      float low = 1;
      while (ok && p.ticks < FW_TICK_RATE * 2 && !fw_ragdoll_sleeping(p.scene, p.id))
      {
         fw_editor_ragdoll_step(&p);
         fw_debris_shape_t bodies[LIMBS];
         ok = fw_ragdoll_shapes(p.scene, p.id, bodies, LIMBS) == LIMBS && bodies[0].key == 0;
         if (!ok)
            break;
         // The center hit used to push the neck against both stops as the head hit the floor.
         fw_joint_state_t neck;
         ok = fw_ragdoll_joint(p.scene, p.id, HEAD_PART, &neck);
         if (!ok)
            break;
         turn = fmaxf(turn, fabsf(neck.angle));
         tilt = fmaxf(tilt, neck.swing);
         // Test the rendered toes. A shin can clear the floor with the entire forefoot buried.
         fw_alloc_tmp_t sample = fw_alloc_tmp_begin(frame);
         fw_model_instance_t model;
         fw_pose_t *pose = fw_ragdoll_pose(p.scene, p.id, 1, frame, &model);
         for (int side = 0; ok && side < COUNT(toes); ++side)
         {
            V tip;
            ok = pose && toes[side] >= 0 && fw_pose_point_world(pose, toes[side], ZERO, &tip);
            if (ok)
               depth = fmaxf(depth, -tip.y);
         }
         fw_alloc_tmp_end(&sample);
         float height = bodies[0].shape.center.y;
         low = fminf(low, height);
         if (low < .5f)
            worst = fmaxf(worst, height - low);
      }
      fw_editor_ragdoll_close(&p);
      fw_alloc_tmp_end(&tmp);
      if (!ok || low > .3f)
         return false;
   }
   printf("Robot left shin pushes: %.1f cm maximum hip rebound, %.1f mm maximum toe depth\n", worst * 100, depth * 1000);
   printf("Robot neck peaks: %.1f degrees twist, %.1f degrees tilt\n", turn * 180 / PI, tilt * 180 / PI);
   return worst < .12f && depth < .015f && turn < .55f && tilt < .48f;
}

static bool check_descent(App *g, fw_alloc_t *frame, fw_editor_ragdoll_terrain_t terrain)
{
   fw_editor_ragdoll_state_t p;
   fw_editor_ragdoll_init(&p, &g->actors[AVATARS].definition);
   p.terrain = terrain;
   g->inspected = AVATARS;
   fw_editor_ragdoll_desc_t desc = character_preview(g, frame);
   g->preview = (fw_editor_animation_t){.active = true, .physics = true};
   fw_editor_ragdoll_reset(&p, &desc);
   fw_debris_shape_t boxes[LIMBS];
   bool slope = terrain == FW_EDITOR_RAGDOLL_SLOPE;
   bool ok = p.scene && fw_ragdoll_shapes(p.scene, p.id, boxes, LIMBS) == LIMBS;
   while (ok && p.ticks < 600 && !fw_ragdoll_sleeping(p.scene, p.id))
      fw_editor_ragdoll_step(&p);
   // The pelvis should reach the runout on the slope or pass the middle
   // of the stairs. A new impulse must wake the whole rig.
   ok = ok && fw_ragdoll_sleeping(p.scene, p.id) && fw_ragdoll_shapes(p.scene, p.id, boxes, LIMBS) == LIMBS;
   if (ok)
   {
      V hip = boxes[0].shape.center;
      printf("%s settled at tick %u, pelvis (%.2f, %.2f, %.2f) m\n", slope ? "Slope" : "Stairs",
             p.ticks, hip.x, hip.y, hip.z);
      ok = hip.x > (slope ? .59f : .05f) && hip.y < .15f && hip.y > -.5f &&
           fw_ragdoll_push(p.scene, p.id, up(22), hip) && !fw_ragdoll_sleeping(p.scene, p.id);
   }
   fw_editor_ragdoll_close(&p);
   return ok;
}

static bool same_drop(const fw_editor_ragdoll_state_t *p, const fw_debris_shape_t expected[LIMBS])
{
   fw_debris_shape_t actual[LIMBS];
   if (fw_ragdoll_shapes(p->scene, p->id, actual, LIMBS) != LIMBS)
      return false;
   for (int i = 0; i < LIMBS; ++i)
   {
      if (len(sub(expected[i].shape.center, actual[i].shape.center)) > .00001f)
         return false;
      for (int axis = 0; axis < 3; ++axis)
         if (len(sub(expected[i].shape.axes[axis], actual[i].shape.axes[axis])) > .00001f)
            return false;
   }
   return true;
}

// A seek must replay inputs at their original ticks and keep applying edits
// to the whole drop, even if the user changes another slider mid-replay.
static bool check_studio_timeline(App *g, fw_alloc_t *frame)
{
   fw_editor_ragdoll_state_t p = {0}, reference = {0};
   fw_debris_shape_t before[LIMBS], edited[LIMBS];
   g->inspected = AVATARS;
   fw_editor_ragdoll_desc_t desc = character_preview(g, frame);
   g->preview = (fw_editor_animation_t){.active = true, .physics = true, .clip = 1, .time = .12f};
   fw_editor_ragdoll_init(&p, &g->actors[AVATARS].definition);
   p.terrain = FW_EDITOR_RAGDOLL_STAIRS;
   fw_editor_ragdoll_reset(&p, &desc);
   bool ok = p.scene != NULL;
   for (int i = 0; ok && i < 48; ++i)
   {
      if (i == 8 || i == 26)
         ok = fw_ragdoll_shapes(p.scene, p.id, before, LIMBS) == LIMBS &&
              push(&p, before[i == 8 ? 10 : HEAD_PART].shape.center, v(0, .2f, 1));
      fw_editor_ragdoll_step(&p);
   }
   ok = ok && p.push_count == 2 && fw_ragdoll_shapes(p.scene, p.id, before, LIMBS) == LIMBS;
   if (ok)
   {
      fw_editor_ragdoll_seek(&p, &desc, 8);
      fw_editor_ragdoll_advance(&p, UINT64_MAX);
      ok = p.ticks == 8 && p.next_push == 1;
      fw_editor_ragdoll_seek(&p, &desc, 48);
      fw_editor_ragdoll_advance(&p, UINT64_MAX);
      ok = ok && p.next_push == 2 && same_drop(&p, before);
   }
   if (ok)
   {
      p.parts[4].joint.limits.lower = p.parts[4].joint.limits.upper;
      ok = fw_editor_ragdoll_rebuild(&p, &desc);
      fw_editor_ragdoll_advance(&p, 0);  // One step of work with the old pose still visible.
      ok = ok && p.replay.tick == 1 && p.ticks == 48 && same_drop(&p, before);
      p.parts[12].density = 550;
      ok = ok && fw_editor_ragdoll_rebuild(&p, &desc);
      p.parts[12].density = 1200;
      ok = ok && fw_editor_ragdoll_rebuild(&p, &desc);
      fw_editor_ragdoll_advance(&p, UINT64_MAX);
      ok = ok && p.ticks == 48 && !p.replay.scene && !p.queued.scene && !same_drop(&p, before);
   }
   if (ok)
   {
      fw_editor_ragdoll_init(&reference, &g->actors[AVATARS].definition);
      reference.terrain = FW_EDITOR_RAGDOLL_STAIRS;
      memcpy(reference.parts, p.parts, sizeof p.parts);
      fw_editor_ragdoll_reset(&reference, &desc);
      ok = reference.scene != NULL;
      // Independent run with the final settings already applied at release.
      for (unsigned i = 0; ok && i < 48; ++i)
      {
         for (unsigned j = 0; j < p.push_count; ++j)
            if (p.pushes[j].tick == i)
               ok = fw_ragdoll_push_hit(reference.scene, reference.id, p.pushes[j].hit, p.pushes[j].impulse);
         fw_ragdoll_step(reference.scene);
      }
      ok = ok && fw_ragdoll_shapes(reference.scene, reference.id, edited, LIMBS) == LIMBS && same_drop(&p, edited);
      fw_editor_ragdoll_seek(&p, &desc, 7);
      fw_editor_ragdoll_advance(&p, UINT64_MAX);
      ok = ok && !p.next_push && fw_ragdoll_shapes(p.scene, p.id, before, LIMBS) == LIMBS &&
           push(&p, before[1].shape.center, up(1)) && p.push_count == 1;
      fw_editor_ragdoll_reset(&p, &desc);
      ok = ok && !p.ticks && !p.push_count && !p.replay.scene && !p.queued.scene;
   }
   fw_editor_ragdoll_close(&p);
   fw_editor_ragdoll_close(&reference);
   printf("Stair timeline, repeated pushes and paused slider replay %s\n", ok ? "passed" : "failed");
   return ok;
}

static int compare_ticks(const void *a, const void *b)
{
   uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
   return (x > y) - (x < y);
}

// Rebuild two releases on opposite sides of a clock rollover. A second
// camera at the same tick must see exactly the same simulated pose.
static bool check_fall_clock(App *g)
{
   Simulation *s = g->sim;
   memset(s->falls, 0, sizeof s->falls);
   s->fallSerial = 0;
   clear_falls(g);
   s->m.ticks = UINT_MAX - 2;
   record_fall(g, 0, s->m.enemy[0].pos, up(12));
   s->m.ticks += 4;
   record_fall(g, 1, s->m.enemy[1].pos, up(12));
   tick_falls(g);
   const FallenRobots *r = &g->fallen;
   fw_joint_state_t first, second;
   if (fw_ragdoll_stats(r->scene).bursts != 2 || !fw_ragdoll_joint(r->scene, r->id[0], 1, &first))
      return false;
   tick_falls(g);
   if (!fw_ragdoll_joint(r->scene, r->id[0], 1, &second) || len(sub(first.a, second.a)) != 0)
      return false;
   s->m.ticks = s->falls[0].tick + 60 * FW_TICK_RATE;
   tick_falls(g);
   return r->serial[0] && r->serial[1] && fw_ragdoll_stats(r->scene).bursts == 2 &&
          !fall_fade(g, 0, 1) && !fall_fade(g, 1, 1);
}

static bool check_blast_cover(App *g)
{
   Simulation *s = g->sim;
   FallenRobots *r = &g->fallen;
   clear_falls(g);
   memset(s->falls, 0, sizeof s->falls);
   s->fallSerial = 0;
   memset(s->impacts, 0, sizeof s->impacts);
   g->level->lodge.solid[g->level->lodge.ns++] = (Wall){.p = {0, 1.5f, -6.8f}, .sz = {3, 3, .1f}};
   V at[] = {{1, 1.1f, -8}, {3.1f, 1.1f, -8}, {0, 1.1f, -5.6f}, {-5, 1.1f, -8}};
   V before[COUNT(at)], after[COUNT(at)];
   for (int i = 0; i < COUNT(at); ++i)
   {
      s->m.enemy[i] = (Robot){.pos = at[i]};
      s->gait[MAXP + i] = (Gait){0};
      record_fall(g, i, at[i], ZERO);
   }
   frag_impulse(g, v(0, .35f, -8));
   tick_falls(g);
   for (int i = 0; i < COUNT(at); ++i)
      if (!fw_ragdoll_center(r->scene, r->id[i], before + i))
         return false;
   ++s->m.ticks;
   tick_falls(g);
   for (int i = 0; i < COUNT(at); ++i)
      if (!fw_ragdoll_center(r->scene, r->id[i], after + i))
         return false;
   float near = after[0].x - before[0].x, far = after[1].x - before[1].x;
   V covered = sub(after[2], before[2]), outside = sub(after[3], before[3]);
   fprintf(stderr, "Blast displacement: near %.4f m, far %.4f m, covered vs outside %.6f m\n",
           near, far, len(sub(covered, outside)));
   return near > far && far > 0 && len(sub(covered, outside)) < .0001f;
}

static bool check_reactions(App *g)
{
   Simulation *s = g->sim;
   FallenRobots *r = &g->fallen;
   memset(s->falls, 0, sizeof s->falls);
   s->fallSerial = 0;
   clear_falls(g);
   s->m.ticks = 11;
   V at = v(0, .92f, -6);
   s->m.enemy[0] = (Robot){.pos = at};
   s->gait[MAXP] = (Gait){0};
   record_fall(g, 0, at, ZERO);
   tick_falls(g);
   while (s->m.ticks < 11 + IMPACT_TICKS - 12 && !fw_ragdoll_sleeping(r->scene, r->id[0]))
   {
      ++s->m.ticks;
      tick_falls(g);
   }
   // A minute-old sleeper must still respond to a shot, a chair and a blast.
   s->m.ticks += 60 * FW_TICK_RATE;
   tick_falls(g);
   V rest, moved, rebuilt;
   fw_debris_shape_t parts[LIMBS];
   if (!fw_ragdoll_sleeping(r->scene, r->id[0]) || !fw_ragdoll_center(r->scene, r->id[0], &rest) ||
       fw_ragdoll_shapes(r->scene, r->id[0], parts, LIMBS) != LIMBS)
      return false;
   unsigned quiet = s->m.ticks;
   // A clipped shot stops above the body. A shot through its hips wakes it.
   V hip = parts[0].shape.center;
   ++s->m.ticks;
   fall_shot(g, add(hip, up(3)), add(hip, up(2)));
   tick_falls(g);
   if (s->impactSerial || !fw_ragdoll_sleeping(r->scene, r->id[0]))
      return false;
   fall_shot(g, add(hip, v(-2, 0, 0)), add(hip, v(2, 0, 0)));
   tick_falls(g);
   if (!s->impactSerial || fw_ragdoll_sleeping(r->scene, r->id[0]))
      return false;
   tick_falls(g);
   s->m.ticks += 6;
   tick_falls(g);
   if (!fw_ragdoll_center(r->scene, r->id[0], &moved) || moved.x <= rest.x + .005f)
      return false;
   clear_falls(g);
   tick_falls(g);
   if (!fw_ragdoll_center(r->scene, r->id[0], &rebuilt) || len(sub(moved, rebuilt)) > .0001f)
      return false;

   // Branch before the shot. Sweep a moving chair into the same sleeper.
   memset(s->impacts, 0, sizeof s->impacts);
   s->m.ticks = quiet;
   tick_falls(g);
   if (!fw_ragdoll_sleeping(r->scene, r->id[0]))
      return false;
   s->impacts[FALL_BLASTS] = (FallImpact){.tick = ++s->m.ticks, .serial = ++s->impactSerial,
       .kind = FALL_PROP, .origin = add(rest, v(-.65f, 0, 0)), .delta = {.1f, 0, 0}, .radius = .3f};
   tick_falls(g);
   if (fw_ragdoll_sleeping(r->scene, r->id[0]))
      return false;
   s->m.ticks += 4;
   tick_falls(g);
   if (!fw_ragdoll_center(r->scene, r->id[0], &moved) || moved.x <= rest.x + .005f)
      return false;

   // Both a freshly killed robot and the sleeper receive the same blast
   // in opposite directions.
   memset(s->impacts, 0, sizeof s->impacts);
   s->m.ticks = quiet;
   tick_falls(g);
   ++s->m.ticks;
   V origin = add(rest, v(-1.4f, .15f, 0));
   s->m.enemy[1] = (Robot){.pos = add(origin, v(-1, .7f, 0))};
   record_fall(g, 1, s->m.enemy[1].pos, ZERO);
   frag_impulse(g, origin);
   tick_falls(g);
   V before, after;
   if (fw_ragdoll_sleeping(r->scene, r->id[0]) || !fw_ragdoll_center(r->scene, r->id[1], &before))
      return false;
   s->m.ticks += 6;
   tick_falls(g);
   if (!fw_ragdoll_center(r->scene, r->id[0], &moved) || !fw_ragdoll_center(r->scene, r->id[1], &after) ||
       moved.x < rest.x + .035f || after.x > before.x - .035f || after.y <= before.y)
      return false;
   // Destroy the entire host scene, as on checkpoint restore.
   clear_falls(g);
   tick_falls(g);
   bool match = fw_ragdoll_center(r->scene, r->id[0], &rebuilt) && len(sub(moved, rebuilt)) < .0001f &&
                fw_ragdoll_center(r->scene, r->id[1], &rebuilt) && len(sub(after, rebuilt)) < .0001f;
   // The guest sees the blast first, then receives the missing release.
   clear_falls(g);
   RobotFall late = s->falls[1];
   s->falls[1] = (RobotFall){0};
   s->m.ticks = late.tick;
   g->guest = true;
   g->mp.arrived = s->now;
   tick_falls(g);
   s->falls[1] = late;
   tick_falls(g);
   s->m.ticks += 6;
   tick_falls(g);
   g->guest = false;
   match = match && fw_ragdoll_center(r->scene, r->id[1], &rebuilt) && rebuilt.x < before.x - .035f &&
           fw_ragdoll_center(r->scene, r->id[0], &rebuilt) && len(sub(moved, rebuilt)) < .0001f;
   fprintf(stderr, "Robot shot, chair, sleeping and lethal blast, rewind and late guest release %s\n",
           match ? "passed" : "failed");
   return match && check_blast_cover(g);
}

bool check_falls(CharacterRig *rig, fw_alloc_t *frame)
{
   App *g = fw_alloc_push_struct(frame, App);
   g->level = fw_alloc_push_struct(frame, Level);
   Simulation *s = g->sim = &g->level->sim;
   fw_game_t game = {.frame = frame, .state = g};
   g->game = &game;
   g->charactersReady = ACTORS;
   g->actors = fw_alloc_push_struct_array(frame, CharacterRig, ACTORS);
   g->actors[AVATARS] = *rig;
   g->animations = fw_alloc_push_struct_array(frame, fw_animator_binding_t, ACTORS);
   g->animations[AVATARS] = character_binding(g->actors + AVATARS);
   if (!check_shin_push(g, frame) || !check_descent(g, frame, FW_EDITOR_RAGDOLL_STAIRS) ||
       !check_descent(g, frame, FW_EDITOR_RAGDOLL_SLOPE) || !check_studio_timeline(g, frame) || !check_releases(g, frame))
      return false;
   g->level->lodge.solid[g->level->lodge.ns++] = (Wall){.p = {0, -.5f, 0}, .sz = {100, 1, 100}};
   g->level->lodge.solid[g->level->lodge.ns++] = (Wall){.p = {0, .1f, .6f}, .sz = {7, .2f, .5f}};
   g->level->lodge.solid[g->level->lodge.ns++] = (Wall){.p = {0, .2f, 1.1f}, .sz = {7, .4f, .5f}};
   g->level->lodge.solid[g->level->lodge.ns++] = (Wall){.p = {0, 1, 2}, .sz = {7, 2, .2f}};
   s->m.ticks = 71;
   s->time = s->m.ticks * DT;
   fw_scene_draw_t scene = {0};
   Models models = {.g = g, .scene = &scene, .frame = frame};
   RobotPose mounts[FALLS];
   const float spacing = 2.5f;
   for (int i = 0; i < FALLS; i++)
   {
      // The last wave shares one draw batch with all surviving falls.
      if (i == FALLS - ENEMIES)
      {
         scene = (fw_scene_draw_t){0};
         models = (Models){.g = g, .scene = &scene, .frame = frame};
      }
      int slot = i % ENEMIES;
      Robot *r = s->m.enemy + slot;
      *r = (Robot){.kind = i % DRONE, .hp = 1, .pos = {(i % 16 - 7.5f) * spacing, 1.4f, -(i / 16) * spacing},
                   .yaw = i * .65f};
      s->gait[MAXP + slot] = (Gait){.travel = {0, 0, 1}, .weight = i % 2, .speed = 4, .stride = i * .7f};
      mounts[i] = automaton(&models, MAXP + slot, r);
      record_fall(g, slot, mounts[i].visor, v(4, 0, 15));
   }
   record_fall(g, 0, mounts[0].visor, up(12));
   uint64_t pos = fw_alloc_pos(frame);
   tick_falls(g);
   bool ok = s->fallSerial == FALLS && fw_alloc_pos(frame) == pos;
   for (int i = 0; ok && i < FALLS; i++)
   {
      RobotPose p;
      ok = draw_fall(&models, i, 1, &p) && len(sub(p.visor, mounts[i].visor)) < .001f &&
           len(sub(p.wrist[1], mounts[i].wrist[1])) < .001f;
   }
   ok = ok && models.batches->count == ENEMIES + FALLS;
   pos = fw_alloc_pos(frame);
   // Time only the first evaluation. The second call represents another
   // view of the same tick and must leave both the solver and scratch alone.
   uint64_t elapsed[150];
   for (int i = 0; ok && i < COUNT(elapsed); i++)
   {
      s->m.ticks++;
      uint64_t start = fw_monotonic_ns();
      tick_falls(g);
      elapsed[i] = fw_monotonic_ns() - start;
      tick_falls(g);
      ok = fw_alloc_pos(frame) == pos && fw_ragdoll_stats(g->fallen.scene).bodies == FALLS * LIMBS;
   }
   if (ok)
   {
      qsort(elapsed, COUNT(elapsed), sizeof(*elapsed), compare_ticks);
      printf("Robot falls: %d rigs, %d ticks, median %.3f ms, p95 %.3f ms per tick\n",
             FALLS, COUNT(elapsed), elapsed[COUNT(elapsed) / 2] * 1e-6, elapsed[COUNT(elapsed) * 95 / 100] * 1e-6);
   }
   for (int i = 0; ok && i < FALLS; i++)
      for (int j = 1; ok && j < LIMBS; j++)
      {
         fw_joint_state_t state;
         ok = fw_ragdoll_joint(g->fallen.scene, g->fallen.id[i], j, &state) &&
              len(sub(state.a, state.b)) < .04f;
      }
   // A local solver may already have sleeping bodies. A headless host
   // has none. Both must retain the same unexpired release records.
   record_fall(g, 0, mounts[0].visor, up(12));
   ok = ok && s->fallSerial == FALLS;
   // Seeking before the deaths clears all instances. Rebuild the same
   // slots and let the older half of the ring fade while the newer half stays.
   s->m.ticks = 70;
   tick_falls(g);
   ok = ok && !fw_ragdoll_stats(g->fallen.scene).bodies;
   s->m.ticks = 85;
   tick_falls(g);
   ok = ok && fw_ragdoll_stats(g->fallen.scene).bursts == FALLS;
   s->m.ticks = 71 + FALL_FADE / 2;
   tick_falls(g);
   ok = ok && fall_fade(g, 0, 1) == .5f && fall_fade(g, FALL_LIMIT, 1) == 0;
   models.batches->count = 0;
   RobotPose mount;
   ok = ok && draw_fall(&models, 0, 1, &mount) && models.batches->instances[0].fade_out == .5f;
   s->m.ticks += FALL_FADE / 2;
   tick_falls(g);
   ok = ok && fw_ragdoll_stats(g->fallen.scene).bursts == FALL_LIMIT;
   record_fall(g, 0, ZERO, up(12));
   tick_falls(g);
   ok = ok && fw_ragdoll_stats(g->fallen.scene).bursts == FALL_LIMIT + 1;
   s->m.ticks += FALL_FADE / 2;
   tick_falls(g);
   ok = ok && fall_fade(g, FALL_LIMIT, 1) == .5f && !fall_fade(g, FALL_LIMIT + 1, 1) && !fall_fade(g, 0, 1);
   s->m.phase = WIN;
   tick_falls(g);
   s->now += FALL_FADE / 2;
   tick_falls(g);
   ok = ok && !g->fallen.serial[FALL_LIMIT] && fall_fade(g, FALL_LIMIT + 1, 1) == .5f;
   s->now += FALL_FADE / 2;
   tick_falls(g);
   ok = ok && !fw_ragdoll_stats(g->fallen.scene).bursts;
   s->m.phase = WAVE;
   ok = ok && check_fall_clock(g) && check_reactions(g);
   clear_falls(g);
   fprintf(stderr, "Robot release, %d + %d batch, rewind, rollover, fade and slot reuse %s\n",
           ENEMIES, FALLS, ok ? "passed" : "failed");
   return ok;
}
