#include "poses.h"

// The game owns action timing. Import order is irrelevant, including for
// weapons whose clips have different durations from a gameplay reload.
enum Clip
{
   Idle,
   Walk,
   Back,
   Left,
   Right,
   Run,
   RunBack,
   RunLeft,
   RunRight,
   Jump,
   Fall,
   Land,
   Down,
   HitReact,
   Punch,
   Swing,
   Throw,
   Fist,
   Grip,
   AxeGrip,
   AutoGrip,
   LongGrip,
   PistolAim,
   PistolShoot,
   PistolReload,
   AutoAim,
   AutoShoot,
   AutoReload,
   LongAim,
   LongShoot,
   LongReload,
   ClipCount
};
static const char *const names[ClipCount] = {
    "Idle",         "Walk",    "Back",      "Left",       "Right",    "Run",       "RunBack",   "RunLeft",
    "RunRight",     "Jump",    "Fall",      "Land",       "Down",     "Hit",       "Punch",     "Swing",
    "Throw",        "Fist",    "Grip",      "AxeGrip",    "AutoGrip", "LongGrip",  "PistolAim", "PistolShoot",
    "PistolReload", "AutoAim", "AutoShoot", "AutoReload", "LongAim",  "LongShoot", "LongReload"};

typedef struct CharacterRig
{
   fw_animated_model_t *model;
   const fw_rig_t *rig;
   const fw_motion_t *motion;
   const fw_pick_skin_t *pick;
   const fw_animation_clip_t *clip[ClipCount];
   fw_mask_t *upper, *fingers;
   fw_ik_binding_t chain[4];
   int hips, chest, head;
} CharacterRig;

static bool bind_actor(fw_alloc_t *arena, CharacterRig *a, const char *path)
{
   for (int i = 0; i < ClipCount; i++)
      if (!(a->clip[i] = fw_rig_clip(a->rig, names[i])))
      {
         fprintf(stderr, "%s lacks %s\n", path, names[i]);
         return false;
      }
   a->hips = fw_rig_joint(a->rig, "Hips");
   a->head = fw_rig_joint(a->rig, "Head");
   a->chest = fw_rig_joint(a->rig, "Spine_03");
   a->upper = fw_mask_create(a->rig, arena);
   a->fingers = fw_mask_create(a->rig, arena);
   const char *digits[] = {
       "IndexFinger_01_R", "Finger_01_R", "Thumb_01_R", "IndexFinger_01_L", "Finger_01_L", "Thumb_01_L"};
   for (int j = 0; j < COUNT(digits); j++)
      if (!fw_mask_set(a->fingers, fw_rig_joint(a->rig, digits[j]), 1, true))
         return false;
   return a->hips >= 0 && a->head >= 0 && a->chest >= 0 &&
          fw_mask_set(a->upper, fw_rig_joint(a->rig, "Spine_01"), 1, true) &&
          !fw_ik_bind_two_bone(a->rig, "Shoulder_R", "Elbow_R", "Hand_R", &a->chain[0]) &&
          !fw_ik_bind_two_bone(a->rig, "Shoulder_L", "Elbow_L", "Hand_L", &a->chain[1]) &&
          !fw_ik_bind_two_bone(a->rig, "UpperLeg_R", "LowerLeg_R", "Ankle_R", &a->chain[2]) &&
          !fw_ik_bind_two_bone(a->rig, "UpperLeg_L", "LowerLeg_L", "Ankle_L", &a->chain[3]);
}

bool load_characters(App *g)
{
   g->actors = fw_alloc_push_struct_array(g->game->engine, CharacterRig, ACTORS);
   for (int i = 0; i < ACTORS; i++)
   {
      char path[64];
      snprintf(path, sizeof path, "assets/actor%02d.glb", i);
      CharacterRig *a = g->actors + i;
      a->model = fw_renderer_load_rigged_model(g->game->renderer, path, &a->rig, &a->pick);
      if (!a->model || !a->pick || !(a->motion = fw_model_motion(a->model)) || !bind_actor(g->game->engine, a, path))
      {
         fprintf(stderr, "Cannot bind character %s\n", path);
         return false;
      }
   }
   return true;
}

// Keep frame-owned palettes and transforms together, one batch per distinct mesh.
typedef struct ActorBatch
{
   fw_model_batch_t *draw;
   fw_model_instance_t *instances;
   const fw_skin_pose_t **solved;
} ActorBatch;

static void submit(Models *m, int avatar, fw_model_instance_t body, fw_pose_t *pose)
{
   ActorBatch *batch = m->actors[avatar];
   if (!batch)
   {
      const CharacterRig *a = m->g->actors + avatar;
      int capacity = avatar == AVATARS ? ENEMIES : MAXP;
      batch = m->actors[avatar] = fw_alloc_push_struct(m->frame, ActorBatch);
      batch->instances = fw_alloc_push_struct_array(m->frame, fw_model_instance_t, capacity);
      batch->solved = fw_alloc_push_struct_array(m->frame, const fw_skin_pose_t *, capacity);
      if (!m->batches)
         m->scene->models = m->batches = fw_alloc_push_struct_array(m->frame, fw_model_batch_t, ACTORS);
      batch->draw = m->batches + m->scene->model_batch_count++;
      *batch->draw = (fw_model_batch_t){
          .model = a->model, .instances = batch->instances, .pick_skin = a->pick, .solved = batch->solved};
   }
   unsigned slot = batch->draw->count++;
   batch->instances[slot] = body;
   batch->solved[slot] = fw_pose_finish(pose, m->frame);
   assert(batch->solved[slot]);
}

static fw_clip_sample_t phase(const CharacterRig *a, enum Clip clip, float t, float weight)
{
   return (fw_clip_sample_t){a->clip[clip], clamp(t, 0, 1) * a->clip[clip]->duration, weight, false};
}

static fw_layers_t *locomotion(const CharacterRig *a, const Character *c, const Gait *g, float time, fw_alloc_t *frame)
{
   // A common distance phase keeps footfalls aligned on direction and speed changes.
   float yaw = -c->body.yaw, speed = clamp((g->speed - 2.6f) / 2.5f, 0, 1);
   float f = dot(g->travel, forward(yaw)), s = dot(g->travel, right(yaw));
   float norm = fabsf(f) + fabsf(s);
   float move = norm > .001f ? g->weight : 0, progress = g->stride / (2 * PI);
   fw_clip_sample_t blend[5] = {{a->clip[Idle], time + c->index * .19f, 1 - move, true}};
   int n = 1;
   if (move > 0)
   {
      float straight = move * fabsf(f) / norm, side = move * fabsf(s) / norm;
      blend[n++] = phase(a, f < 0 ? Back : Walk, progress, straight * (1 - speed));
      blend[n++] = phase(a, s < 0 ? Left : Right, progress, side * (1 - speed));
      blend[n++] = phase(a, f < 0 ? RunBack : Run, progress, straight * speed);
      blend[n++] = phase(a, s < 0 ? RunLeft : RunRight, progress, side * speed);
   }
   fw_layers_t *layers = fw_layers_sample(a->motion, blend, n, frame);
   if (c->player && g->airborne > 0)
   {
      fw_layers_override(layers, phase(a, Jump, g->airborne / .52f, g->air), NULL);
      fw_layers_override(layers, phase(a, Fall, g->airborne - .3f, clamp((g->airborne - .25f) * 6, 0, 1)), NULL);
   }
   if (c->player && g->landing > 0)
      fw_layers_override(layers, phase(a, Land, 1 - g->landing / .24f, g->landing / .24f), NULL);
   return layers;
}

static void action(const CharacterRig *a, fw_layers_t *layers, const Character *c, const Gait *g, float time)
{
   const Player *p = c->player;
   if (!p)
   {
      if (c->robot)
         fw_layers_override(layers, phase(a, Fist, 1, 1), a->fingers);
      return;
   }
   if (!p->hp)
   {
      fw_layers_override(layers, phase(a, Down, g->down / a->clip[Down]->duration, clamp(g->down * 9, 0, 1)), NULL);
      return;
   }
   int id = p->gear[p->sel].type;
   if (c->armed && id < AXE)
   {
      enum Clip aim = id <= SNUB ? PistolAim : id <= SAW ? AutoAim : LongAim;
      fw_layers_override(layers, (fw_clip_sample_t){a->clip[aim], time, 1, true}, a->upper);
      if (p->load > 0)
         fw_layers_override(layers, phase(a, aim + 2, c->reload, clamp(sinf(PI * c->reload) * 6, 0, 1)), a->upper);
      else if (p->kick > 0)
         fw_layers_override(layers, phase(a, aim + 1, 1 - p->kick / .15f, clamp(p->kick * 15, 0, 1)), a->upper);
   }
   if (p->swipe > 0)
   {
      float t = 1 - p->swipe / .32f;
      fw_layers_override(layers, phase(a, id == AXE ? Swing : Punch, t, clamp(sinf(PI * t) * 4, 0, 1)), a->upper);
   }
   if (p->throwTime > 0)
      fw_layers_override(layers, phase(a, Throw, p->throwTime / .7f, clamp(p->throwTime * 7, 0, 1)), a->upper);
   if (g->hurt > 0)
      fw_layers_override(layers, phase(a, HitReact, 1 - g->hurt / .42f, g->hurt), a->upper);
   if (c->armed || p->hold || id || p->swipe)
   {
      enum Clip grip = !id                      ? Fist
                       : id == AXE              ? AxeGrip
                       : id <= SNUB || id > AXE ? Grip
                       : id <= SAW              ? AutoGrip
                                                : LongGrip;
      fw_layers_override(layers, phase(a, grip, 1, 1), a->fingers);
   }
}

// Reposition the complete gun, including moving parts, within reach of
// both animated shoulders. The stance and the reload can move either one.
static V fit_grips(Models *m, const Character *c, const CharacterRig *a, const fw_pose_t *pose)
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
      if (len(d) > reach)
         offset = sub(offset, mul(unit(d), len(d) - reach));
   }
   for (int i = c->firstPart; i < m->n; i++)
      m->poses[i].origin = add(m->poses[i].origin, offset);
   return offset;
}

void skin_character(Models *m, const Character *c, RobotPose *mounts)
{
   const CharacterRig *a = m->g->actors + c->avatar;
   Gait gait = c->player || c->robot ? m->g->gait[c->index] : (Gait){0};
   fw_layers_t *layers = locomotion(a, c, &gait, m->g->time, m->frame);
   action(a, layers, c, &gait, m->g->time);
   fw_joint_pose_t hips;
   if (dot(c->hipOffset, c->hipOffset) > 0 && fw_layers_joint(layers, a->hips, &hips))
   {
      float yaw = -c->body.yaw;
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
   fw_pose_t *pose = fw_layers_evaluate(layers, c->body, m->frame);
   V offset = c->armed ? fit_grips(m, c, a, pose) : ZERO;
   for (int i = 0; i < 4; i++)
   {
      fw_ik_target_t goal = c->goals[i];
      if (i < 2)
         goal.position = add(goal.position, offset);
      if (goal.weight > 0)
         fw_pose_solve_two_bone(pose, a->chain[i], goal);
   }
   if (mounts)
   {
      fw_pose_point_world(pose, a->head, v(0, .065f, -.142f), &mounts->visor);
      fw_pose_point_world(pose, a->chest, v(0, -.03f, -.15f), &mounts->chest);
      for (int i = 0; i < 2; i++)
      {
         fw_pose_point_world(pose, a->chain[i].tip, ZERO, &mounts->wrist[i]);
         fw_pose_point_world(pose, a->chain[i].middle, ZERO, &mounts->elbow[i]);
      }
   }
   submit(m, c->avatar, c->body, pose);
}

// Fieldwork's animation inspector runs in an offline workspace. Preview
// transforms and the bone overlay sample the same clock, even while paused.
static fw_model_instance_t studio(const App *g)
{
   return (fw_model_instance_t){.scale = 1, .yaw = PI + g->previewAngle * PI / 180};
}
static fw_pose_t *preview_pose(const App *g, fw_alloc_t *frame)
{
   const CharacterRig *a = g->actors + g->inspected;
   const fw_editor_animation_t *edit = &g->preview;
   fw_clip_sample_t sample = {a->clip[Idle], g->time, 1, true};
   if (edit->active)
      sample = (fw_clip_sample_t){fw_rig_clip_at(a->rig, edit->clip), edit->time, 1, false};
   fw_layers_t *layers = fw_layers_sample(a->motion, &sample, 1, frame);
   if (!edit->base)
      for (int i = PistolAim; i <= LongReload; i++)
         if (sample.clip == a->clip[i])
         {
            enum Clip grip = i < AutoAim ? Grip : i < LongAim ? AutoGrip : LongGrip;
            fw_layers_override(layers, phase(a, grip, 1, 1), a->fingers);
         }
   return fw_layers_evaluate(layers, studio(g), frame);
}

void inspect_character(Models *m)
{
   submit(m, m->g->inspected, studio(m->g), preview_pose(m->g, m->frame));
}
bool select_character(fw_game_t *game, const fw_scene_hit_t *hit)
{
   App *g = game->state;
   return hit->kind == FW_SCENE_SKIN && hit->skin == g->actors[g->inspected].pick;
}
void character_tool(fw_game_t *game, fw_editor_tool_t *tool)
{
   App *g = game->state;
   const CharacterRig *a = g->actors + g->inspected;
   if (!fw_editor_animation(tool, a->rig, &g->preview))
      return;
   fw_editor_skeleton(tool, preview_pose(g, game->frame), a->upper, NULL, 0);
   char label[64];
   snprintf(label, sizeof label, "Next model  (%d/%d)", g->inspected + 1, ACTORS);
   if (fw_editor_button(tool, label))
      g->inspected = (g->inspected + 1) % ACTORS;
   snprintf(
       label,
       sizeof label,
       "%s    /    %u joints",
       g->inspected < AVATARS ? faces[g->inspected] : "Robot",
       fw_rig_joint_count(a->rig));
   fw_editor_note(tool, label);
   fw_editor_slider(tool, "Turn (deg)", &g->previewAngle, -180, 180);
   if (fw_editor_button(tool, "Face camera"))
      g->previewAngle = 0;
   fw_editor_note(tool, "Orange marks the upper body");
   fw_editor_note(tool, "used for weapon actions.");
}

// Exercise the production joint bindings before installing a conversion.
// Test scale as well as validity. Centimetre-scale keys can be valid glTF.
bool check_character(const void *bytes, size_t size, fw_alloc_t *arena, fw_alloc_t *frame, const char *path)
{
   CharacterRig a = {0};
   const char *error = fw_rig_decode(bytes, size, arena, frame, &a.rig);
   if (error)
   {
      fprintf(stderr, "%s: %s\n", path, error);
      return false;
   }
   a.motion = fw_motion_create(a.rig, arena);
   if (!a.motion || !bind_actor(arena, &a, path))
      return false;
   for (int i = 0; i < ClipCount; i++)
   {
      fw_clip_sample_t clip = phase(&a, i, .5f, 1);
      fw_layers_t *layer = fw_layers_sample(a.motion, &clip, 1, frame);
      fw_pose_t *pose = fw_layers_evaluate(layer, (fw_model_instance_t){.scale = 1}, frame);
      V head;
      if (!fw_pose_point_world(pose, a.head, ZERO, &head) || !(len(head) < 2.5f) ||
          (i == Idle && (head.y < 1.4f || head.y > 1.8f)))
         return false;
      for (int limb = 0; limb < 4; limb++)
      {
         fw_ik_binding_t chain = a.chain[limb];
         fw_ik_target_t goal = {.weight = 1};
         if (!fw_pose_point_world(pose, chain.tip, ZERO, &goal.position) ||
             !fw_pose_point_world(pose, chain.middle, ZERO, &goal.pole) || !(len(goal.position) < 3))
            return false;
         fw_ik_result_t ik = fw_pose_solve_two_bone(pose, chain, goal);
         if ((ik.status != FW_IK_REACHED && ik.status != FW_IK_LIMITED) || !(ik.error < .001f))
            return false;
      }
      if (!fw_pose_finish(pose, frame))
         return false;
   }
   printf(
       "%s passed %u joints, %u clips and four limb chains\n",
       path,
       fw_rig_joint_count(a.rig),
       fw_rig_clip_count(a.rig));
   return true;
}
