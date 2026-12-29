#include "character_internal.h"

unsigned character_joints(const App *g, int avatar)
{
   return (unsigned)avatar < (unsigned)g->charactersReady ? fw_rig_joint_count(g->actors[avatar].rig) : 0;
}

const fw_ragdoll_rig_t *character_rig(const App *g, int avatar)
{
   return (unsigned)avatar < (unsigned)g->charactersReady ? g->actors[avatar].physics : NULL;
}

void submit_character(Models *m, int avatar, fw_model_instance_t body, fw_pose_t *pose)
{
   if (!m->actors[avatar])
   {
      const fw_animator_binding_t *a = m->g->animations + avatar;
      unsigned capacity = avatar == AVATARS ? ENEMIES + FALLS : MAXP;
      if (!m->batches)
         m->scene->models = m->batches = fw_alloc_push_struct_array(m->frame, fw_model_batch_t, ACTORS);
      fw_model_batch_t *draw = m->batches + m->scene->model_batch_count++;
      *draw = (fw_model_batch_t){.model = a->model, .pick_skin = a->skin};
      m->actors[avatar] = fw_animator_batch(draw, capacity, true, m->frame);
   }
   if (!fw_animator_submit(m->actors[avatar], m->owner, body, pose))
      assert(false && "Invalid character pose or full batch");
}

fw_clip_sample_t character_phase(const CharacterRig *a, enum Clip clip, float t, float weight)
{
   return (fw_clip_sample_t){a->clip[clip], clamp(t, 0, 1) * a->clip[clip]->duration, weight, false};
}

static fw_layers_t *locomotion(const CharacterRig *a, const Character *c, const Gait *g, fw_clip_sample_t idle, fw_alloc_t *frame)
{
   // A common distance phase keeps footfalls aligned on direction and speed changes.
   float yaw = -c->animation.yaw, speed = clamp((g->speed - 2.6f) / 2.5f, 0, 1);
   float f = dot(g->travel, forward(yaw)), s = dot(g->travel, right(yaw));
   float norm = fabsf(f) + fabsf(s);
   float move = norm > .001f ? g->weight : 0, progress = g->stride / (2 * PI);
   idle.time += c->index * .19f;
   idle.weight = 1 - move;
   fw_clip_sample_t blend[5] = {idle};
   int n = 1;
   if (move > 0)
   {
      float straight = move * fabsf(f) / norm, side = move * fabsf(s) / norm;
      blend[n++] = character_phase(a, f < 0 ? Back : Walk, progress, straight * (1 - speed));
      blend[n++] = character_phase(a, s < 0 ? Left : Right, progress, side * (1 - speed));
      blend[n++] = character_phase(a, f < 0 ? RunBack : Run, progress, straight * speed);
      blend[n++] = character_phase(a, s < 0 ? RunLeft : RunRight, progress, side * speed);
   }
   fw_layers_t *layers = fw_layers_sample(a->motion, blend, n, frame);
   if (c->player && g->airborne > 0)
   {
      fw_layers_override(layers, character_phase(a, Jump, g->airborne / .52f, g->air), NULL);
      fw_layers_override(layers, character_phase(a, Fall, g->airborne - .3f, clamp((g->airborne - .25f) * 6, 0, 1)), NULL);
   }
   if (c->player && g->landing > 0)
      fw_layers_override(layers, character_phase(a, Land, 1 - g->landing / .24f, g->landing / .24f), NULL);
   return layers;
}

static void action(const CharacterRig *a, fw_layers_t *layers, const Character *c, const Gait *g, float time)
{
   const Player *p = c->player;
   if (!p)
   {
      if (c->robot)
         fw_layers_override(layers, character_phase(a, Fist, 1, 1), a->fingers);
      return;
   }
   if (!p->hp)
   {
      fw_layers_override(layers, character_phase(a, Down, g->down / a->clip[Down]->duration, clamp(g->down * 9, 0, 1)), NULL);
      return;
   }
   int id = p->gear[p->sel].type;
   if (c->armed && is_gun(id))
   {
      enum Clip aim = is_pistol(id) ? PistolAim : id <= SAW ? AutoAim : LongAim;
      fw_layers_override(layers, (fw_clip_sample_t){a->clip[aim], time, 1, true}, a->upper);
      if (p->load > 0)
         fw_layers_override(layers, character_phase(a, aim + 2, c->reload, clamp(sinf(PI * c->reload) * 6, 0, 1)), a->upper);
      else if (p->kick > 0)
         fw_layers_override(layers, character_phase(a, aim + 1, 1 - p->kick / .15f, clamp(p->kick * 15, 0, 1)), a->upper);
   }
   if (p->swipe > 0)
   {
      float t = 1 - p->swipe / .32f;
      fw_layers_override(layers, character_phase(a, id == AXE ? Swing : Punch, t, clamp(sinf(PI * t) * 4, 0, 1)), a->upper);
   }
   if (p->throwTime > 0)
      fw_layers_override(layers, character_phase(a, Throw, p->throwTime / .7f, clamp(p->throwTime * 7, 0, 1)), a->upper);
   if (g->hurt > 0)
      fw_layers_override(layers, character_phase(a, HitReact, 1 - g->hurt / .42f, g->hurt), a->upper);
   if (c->armed || p->hold || id || p->swipe)
   {
      enum Clip grip = !id                      ? Fist
                       : id == AXE              ? AxeGrip
                       : id <= SNUB || id > AXE ? Grip
                       : id <= SAW              ? AutoGrip
                                                : LongGrip;
      fw_layers_override(layers, character_phase(a, grip, 1, 1), a->fingers);
   }
}

// Reposition the complete gun, including moving parts, within reach of
// both animated shoulders. The stance and the reload can move either one.
static V fit_grips(const Character *c, const CharacterRig *a, const fw_pose_t *pose)
{
   V offset = ZERO;
   for (int i = 0; i < 2; i++)
   {
      fw_ik_binding_t arm = a->chain[i];
      V shoulder, elbow, wrist;
      fw_pose_point_world(pose, arm.root, ZERO, &shoulder);
      fw_pose_point_world(pose, arm.middle, ZERO, &elbow);
      fw_pose_point_world(pose, arm.tip, ZERO, &wrist);
      float reach = len(sub(shoulder, elbow)) + len(sub(elbow, wrist)) - .006f;
      V d = sub(add(c->goals[i].position, offset), shoulder);
      float distance = len(d);
      if (distance > reach && distance > 0)
         offset = sub(offset, mul(d, (distance - reach) / distance));
   }
   for (int i = 0; i < c->weaponParts; i++)
      c->weapon[i].origin = add(c->weapon[i].origin, offset);
   return offset;
}

// The sleeping player has no active upright collider. Limbs collide with
// the lodge and each other on layer 2, outside the active player/prop layer.
// The existing downed-player position is the replicated revive target.
void remove_survivor(App *g, int i)
{
   fw_ragdoll_release(g->level->downed + i, g->reg);
   g->sim->recovery[i] = 0;
   g->sim->bodies[i] = (fw_ragdoll_snapshot_t){0};
}

void release_survivor(App *g, int i, V from)
{
   if (g->guest || !g->authorityAnimations || !g->level->world || !g->sim->pawn[i].value)
      return;
   Simulation *s = g->sim;
   const Player *p = s->m.player + i;
   fw_animators_t actors = fw_animators(g->reg, g->authorityAnimations, AVATARS);
   Character c = survivor_character(g->level, NULL, i, sub(p->pos, up(.9f)), p->yaw, 1.8f, p, p->avatar);
   fw_animated_actor_t source = fw_animator_sample(actors, s->pawn[i], c.animation, &c);
   if (!source.binding)
      return;
   fw_ragdoll_actor_t *actor = g->level->downed + i;
   if (actor->count)
   {
      remove_survivor(g, i);
      drain_removals(g);
   }
   fw_ragdoll_spawn_t spawn = {.animation = &source, .frame = g->game->frame,
       .fallback_velocity = flat(fw_entity_velocity(g->reg, s->pawn[i])),
       .impact = {.part = SPINE_PART, .point = add(p->pos, up(.35f)),
                  .impulse = add(mul(unit(flat(sub(p->pos, from))), 22), up(4))}};
   fw_ragdoll_activate(actor, g->level->world, g->reg, ENTITY_LIMB, 2, &spawn);
}

void sync_survivors(App *g)
{
   Simulation *s = g->sim;
   for (int i = 0; i < MAXP; ++i)
   {
      const fw_ragdoll_actor_t *actor = g->level->downed + i;
      if (!actor->count)
         continue;
      // Sample the solved actor once at physics publication, including on
      // dedicated hosts. The viewer has no limb handles or live registry.
      if (!fw_ragdoll_snapshot(&s->bodies[i], actor, g->reg, 1))
      {
         fprintf(stderr, "Could not record survivor %d at tick %u\n", i, s->m.ticks);
         fw_game_exit(g->game, 1);
         return;
      }
      Player *p = s->m.player + i;
      if (!p->in || p->hp)
      {
         if (!p->in || !s->recovery[i] || !--s->recovery[i])
            remove_survivor(g, i);
         continue;
      }
      V hips = fw_entity_position(g->reg, actor->bodies[0]);
      Hit floor = cast(g, add(hips, up(.2f)), up(-1), 2, 0, -1);
      if (floor.what == MAP)
         p->pos = add(floor.point, up(.92f));
   }
}

static void robot_mounts(const CharacterRig *a, const fw_pose_t *pose, RobotPose *mounts);

static fw_pose_t *solve_character(const fw_animated_actor_t *actor, fw_model_instance_t root,
                                  fw_clip_sample_t idle, fw_alloc_t *frame)
{
   const CharacterRig *a = actor->binding->context;
   const Character *c = actor->input;
   if (!c)
      return NULL;
   fw_layers_t *layers = locomotion(a, c, &c->gait, idle, frame);
   action(a, layers, c, &c->gait, idle.time);
   fw_joint_pose_t hips;
   if (dot(c->hipOffset, c->hipOffset) > 0 && fw_layers_joint(layers, a->hips, &hips))
   {
      float yaw = -c->animation.yaw;
      V d = c->hipOffset;
      hips.position = add(hips.position, v(dot(d, right(yaw)), d.y, -dot(d, forward(yaw))));
      fw_layers_edit(layers, a->hips, hips, 1);
   }
   // Apply look pitch above the animated neck, retaining the clip's head turn.
   fw_joint_pose_t head;
   if (c->player && c->player->hp && fw_layers_joint(layers, a->head, &head))
   {
      float half = .5f * clamp(c->player->pitch, -.65f, .65f);
      float s = sinf(half), co = cosf(half);
      float *q = head.orientation;
      float x = q[0], y = q[1], z = q[2], w = q[3];
      q[0] = co * x + s * w;
      q[1] = co * y + s * z;
      q[2] = co * z - s * y;
      q[3] = co * w - s * x;
      fw_layers_edit(layers, a->head, head, 1);
   }
   fw_pose_t *pose = fw_layers_evaluate(layers, root, frame);
   if (!pose)
      return NULL;
   V offset = c->armed ? fit_grips(c, a, pose) : ZERO;
   for (int i = 0; i < 4; i++)
   {
      fw_ik_target_t goal = c->goals[i];
      if (i < 2)
         goal.position = add(goal.position, offset);
      else if (c->lift > 0 && !goal.weight)
      {
         // Lift the animated ankle only during the swing phase. The
         // planted foot stays on the supporting collider under the layer.
         float swing = fmaxf(0, sinf(c->gait.stride + (i == 3 ? PI : 0)));
         V ankle, knee;
         if (swing && fw_pose_point_world(pose, a->chain[i].tip, ZERO, &ankle) &&
             fw_pose_point_world(pose, a->chain[i].middle, ZERO, &knee))
         {
            goal.position = add(ankle, up(c->lift * swing));
            goal.pole = add(knee, forward(-c->animation.yaw));
            goal.weight = c->gait.weight * (1 - c->gait.air);
         }
      }
      if (goal.weight > 0)
         fw_pose_solve_two_bone(pose, a->chain[i], goal);
   }
   return pose;
}

fw_animator_binding_t character_binding(const CharacterRig *rig)
{
   return (fw_animator_binding_t){.animation = {.rig = rig->rig, .clips = rig->clip, .count = ClipCount},
       .model = rig->model, .skin = rig->pick, .rig = rig->physics, .solve = solve_character, .context = rig};
}

void skin_character(Models *m, Character *c, RobotPose *mounts)
{
   if (!m->animators.bindings)
      m->animators = fw_animators(m->g->reg, m->g->animations, m->g->charactersReady);
   fw_animated_actor_t actor = fw_animator_sample(m->animators, m->owner, c->animation, c);
   if (!actor.binding)
      return;
   const CharacterRig *a = actor.binding->context;
   fw_model_instance_t body;
   if (c->player && (m->g->reviewLevel ? m->g->sim->bodies[c->index].count : m->g->level->downed[c->index].count))
   {
      const Simulation *s = m->g->sim;
      fw_pose_t *physical = m->g->reviewLevel ?
          fw_ragdoll_snapshot_pose(s->bodies + c->index, a->physics, m->frame, &body) :
          fw_ragdoll_actor_pose(m->g->level->downed + c->index, a->physics, m->g->reg, m->alpha, m->frame, &body);
      if (physical)
      {
         if (c->player->hp)
            fw_ragdoll_recover(physical, fw_animator_pose(&actor, 1, m->frame, NULL),
                               1 - (float)s->recovery[c->index] / RECOVERY_TICKS);
         submit_character(m, actor.state.binding, body, physical);
         return;
      }
   }
   fw_pose_t *pose = fw_animator_pose(&actor, 1, m->frame, &body);
   if (!pose)
      return;
   if (mounts)
      robot_mounts(a, pose, mounts);
   submit_character(m, actor.state.binding, body, pose);
}

static void robot_mounts(const CharacterRig *a, const fw_pose_t *pose, RobotPose *mounts)
{
   fw_pose_point_world(pose, a->head, v(0, .065f, -.142f), &mounts->visor);
   fw_pose_point_world(pose, a->chest, v(0, -.03f, -.15f), &mounts->chest);
   for (int i = 0; i < 2; i++)
   {
      fw_pose_point_world(pose, a->chain[i].tip, ZERO, &mounts->wrist[i]);
      fw_pose_point_world(pose, a->chain[i].middle, ZERO, &mounts->elbow[i]);
   }
   fw_pose_point_world(pose, a->head, v(.115f, .065f, -.142f), &mounts->edge);
   fw_pose_point_world(pose, a->chest, v(.29f, .12f, -.15f), &mounts->gun);
   fw_pose_point_world(pose, a->chest, v(.29f, .12f, -.43f), &mounts->lens);
   fw_pose_point_world(pose, a->chest, v(.204f, -.03f, -.15f), &mounts->plate);
}

bool draw_fall(Models *m, int i, float alpha, RobotPose *mounts)
{
   const FallenRobots *r = &m->g->fallen;
   if (!r->id[i].value)
      return false;
   fw_model_instance_t body;
   fw_pose_t *pose = fw_ragdoll_pose(r->scene, r->id[i], alpha, m->frame, &body);
   if (!pose)
      return false;
   robot_mounts(m->g->actors + AVATARS, pose, mounts);
   body.fade_out = fall_fade(m->g, i, alpha);
   submit_character(m, AVATARS, body, pose);
   return true;
}
