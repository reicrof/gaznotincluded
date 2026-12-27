#include "character_internal.h"
#include <sys/stat.h>

static const char *const names[ClipCount] = {
    "Idle",         "Walk",    "Back",      "Left",       "Right",    "Run",       "RunBack",   "RunLeft",
    "RunRight",     "Jump",    "Fall",      "Land",       "Down",     "Hit",       "Punch",     "Swing",
    "Throw",        "Fist",    "Grip",      "AxeGrip",    "AutoGrip", "LongGrip",  "PistolAim", "PistolShoot",
    "PistolReload", "AutoAim", "AutoShoot", "AutoReload", "LongAim",  "LongShoot", "LongReload"};

unsigned character_joints(const App *g, int avatar)
{
   return avatar >= 0 && avatar < g->charactersReady ? fw_rig_joint_count(g->actors[avatar].rig) : 0;
}

const fw_ragdoll_rig_t *character_rig(const App *g, int avatar)
{
   return avatar < g->charactersReady ? g->actors[avatar].physics : NULL;
}

static bool decode_physics(CharacterRig *a, const void *data, size_t size, fw_alloc_t *frame, const char *path)
{
   const char *error = fw_ragdoll_asset_decode(data, size, a->rig, frame, &a->definition);
   const fw_ragdoll_part_t *parts = a->definition.parts;
   // Replication and hit reactions address these parts by index.
   if (!error && (a->definition.count != LIMBS || strcmp(parts[0].bone, "Hips") ||
                  strcmp(parts[SPINE_PART].bone, "Spine_03") || strcmp(parts[HEAD_PART].bone, "Head")))
      error = "Incompatible Grenville ragdoll layout";
   if (error)
      fprintf(stderr, "%s: %s\n", path, error);
   return !error;
}

static bool bind_physics(CharacterRig *a, fw_alloc_t *arena)
{
   fw_ragdoll_desc_t desc = {a->definition.parts, a->definition.count};
   const char *error = fw_ragdoll_bind(a->rig, &desc, arena, &a->physics);
   if (error)
      fprintf(stderr, "Character physics binding failed: %s\n", error);
   return !error;
}

static bool bind_actor(fw_alloc_t *arena, CharacterRig *a, const char *path, bool arms)
{
   for (int i = 0; i < ClipCount; i++)
      if (!(a->clip[i] = fw_rig_clip(a->rig, names[i])))
      {
         fprintf(stderr, "%s lacks %s\n", path, names[i]);
         return false;
      }
   if (!arms && !bind_physics(a, arena))
      return false;
   a->root = fw_rig_joint(a->rig, "Root");
   a->hips = fw_rig_joint(a->rig, "Hips");
   a->head = fw_rig_joint(a->rig, "Head");
   a->chest = fw_rig_joint(a->rig, "Spine_03");
   a->upper = fw_mask_create(a->rig, arena);
   a->fingers = fw_mask_create(a->rig, arena);
   const char *digits[] = {"IndexFinger", "Finger", "Ring", "Little"};
   a->support = fw_mask_create(a->rig, arena);
   for (int side = 0; side < 2; side++)
   {
      a->thumb[side] = fw_mask_create(a->rig, arena);
      int thumb = fw_rig_joint(a->rig, side ? "Thumb_01_L" : "Thumb_01_R");
      if (!fw_mask_set(a->thumb[side], thumb, 1, true) || !fw_mask_set(a->fingers, thumb, 1, true) ||
          (side && !fw_mask_set(a->support, thumb, 1, true)))
         return false;
      for (int d = 0; d < (arms ? 4 : 2); d++)
      {
         for (int j = 0; j < 3; j++)
         {
            char name[32];
            snprintf(name, sizeof name, "%s_0%d_%c", digits[d], j + 1, side ? 'L' : 'R');
            int bone = fw_rig_joint(a->rig, name);
            if (bone < 0 || (j && fw_rig_parent(a->rig, bone) != a->digit[side][d][j - 1]))
               return false;
            a->digit[side][d][j] = bone;
         }
         int root = a->digit[side][d][0];
         if (!fw_mask_set(a->fingers, root, 1, true) || (side && !fw_mask_set(a->support, root, 1, true)))
            return false;
      }
   }
   return a->root >= 0 && a->hips >= 0 && a->head >= 0 && a->chest >= 0 &&
          fw_mask_set(a->upper, fw_rig_joint(a->rig, "Spine_01"), 1, true) &&
          !fw_ik_bind_two_bone(a->rig, "Shoulder_R", "Elbow_R", "Hand_R", &a->chain[0]) &&
          !fw_ik_bind_two_bone(a->rig, "Shoulder_L", "Elbow_L", "Hand_L", &a->chain[1]) &&
          !fw_ik_bind_two_bone(a->rig, "UpperLeg_R", "LowerLeg_R", "Ankle_R", &a->chain[2]) &&
          !fw_ik_bind_two_bone(a->rig, "UpperLeg_L", "LowerLeg_L", "Ankle_L", &a->chain[3]);
}

static bool character_source(void)
{
   char dir[4096];
   struct stat info;
   return fw_game_asset_path("character-source", dir, sizeof dir) && !stat(dir, &info) && S_ISDIR(info.st_mode);
}

static void actor_path(const App *g, int index, char path[64])
{
   if (index == ACTORS)
      strcpy(path, "assets/arms.glb");
   else
      snprintf(path, 64, "%s/actor%02d.glb", g->characterSource ? "character-source" : "assets", index);
}

static bool read_character(App *g, CharacterRig *a, const char *path)
{
   char absolute[4096];
   if (!fw_game_asset_path(path, absolute, sizeof absolute))
      return false;
   FILE *file = fopen(absolute, "rb");
   if (!file)
      return false;
   fw_alloc_t *frame = g->game->frame;
   fw_alloc_tmp_t tmp = fw_alloc_tmp_begin(frame);
   long size = fseek(file, 0, SEEK_END) ? -1 : ftell(file);
   void *data = size > 0 && size <= (16 << 20) ? fw_alloc_push_uninit(frame, size) : NULL;
   bool ok = data && !fseek(file, 0, SEEK_SET) && fread(data, 1, size, file) == (size_t)size;
   fclose(file);
   if (ok && !a->rig)
      ok = !fw_rig_decode(data, size, g->game->engine, frame, &a->rig);
   ok = ok && decode_physics(a, data, size, frame, path);
   fw_alloc_tmp_end(&tmp);
   return ok;
}

// The authority shares a skeleton and locomotion across the avatars, but
// binds each GLB's own physical bodies and constraints, even when headless.
bool load_survivor_rig(App *g)
{
   fw_alloc_t *assets = g->game->engine;
   g->characterSource = character_source();
   g->authorityRig = fw_alloc_push_struct_array(assets, CharacterRig, AVATARS);
   for (int i = 0; i < AVATARS; ++i)
   {
      CharacterRig *a = g->authorityRig + i;
      char path[64];
      actor_path(g, i, path);
      a->rig = g->authorityRig->rig;
      if (!read_character(g, a, path) || !fw_game_add_gameplay_revision(g->game, a->definition.revision))
         return false;
      if (i == 0)
      {
         a->motion = fw_motion_create(a->rig, assets);
         if (!a->motion || !bind_actor(assets, a, path, false))
            return false;
      }
      else if (!bind_physics(a, assets))
         return false;
   }
   return true;
}

// Keep a bounded number of decoded models alive. The renderer owns outstanding
// requests and retires them even when the player quits or changes sessions.
bool load_characters(App *g, bool wait)
{
   if (!g->actors)
      g->actors = fw_alloc_push_struct_array(g->game->engine, CharacterRig, CHARACTER_COUNT);
   int limit = wait ? CHARACTER_COUNT : g->charactersReady + 1;
   while (g->charactersReady < CHARACTER_COUNT)
   {
      char path[64];
      while (g->charactersQueued < CHARACTER_COUNT && g->charactersQueued - g->charactersReady < 3)
      {
         int i = g->charactersQueued;
         actor_path(g, i, path);
         g->actors[i].request = fw_renderer_request_rigged_model(g->game->renderer, path);
         if (!g->actors[i].request)
         {
            fprintf(stderr, "Cannot queue character %s\n", path);
            return false;
         }
         g->charactersQueued++;
      }
      int i = g->charactersReady;
      CharacterRig *a = g->actors + i;
      // Refill the queue immediately, but upload at most one model per menu frame.
      if (i == limit || (!wait && !fw_model_request_ready(a->request)))
         break;
      actor_path(g, i, path);
      a->model = fw_renderer_finish_rigged_model(a->request, &a->rig, &a->pick);
      a->request = NULL;
      if (i < AVATARS)
         a->definition = g->authorityRig[i].definition;
      if (!a->model || !a->pick || !(a->motion = fw_model_motion(a->model)) ||
          (i == AVATARS && !read_character(g, a, path)) ||
          !bind_actor(g->game->engine, a, path, i == ACTORS))
      {
         fprintf(stderr, "Cannot bind character %s\n", path);
         return false;
      }
      if (g->opts.characters && g->characterSource && i < ACTORS)
      {
         char absolute[4096];
         if (!fw_game_asset_path(path, absolute, sizeof absolute))
            return false;
         a->source_path = strcpy(fw_alloc_push_uninit(g->game->engine, strlen(absolute) + 1), absolute);
      }
      g->charactersReady++;
   }
   return true;
}

// Keep frame-owned palettes and transforms together, one batch per distinct mesh.
typedef struct ActorBatch
{
   fw_model_batch_t *draw;
   fw_model_instance_t *instances;
   Id *owners;
   const fw_skin_pose_t **solved;
} ActorBatch;

void submit_character(Models *m, int avatar, fw_model_instance_t body, fw_pose_t *pose)
{
   ActorBatch *batch = m->actors[avatar];
   if (!batch)
   {
      const CharacterRig *a = m->g->actors + avatar;
      int capacity = avatar == AVATARS ? ENEMIES + FALLS : MAXP;
      batch = m->actors[avatar] = fw_alloc_push_struct(m->frame, ActorBatch);
      batch->instances = fw_alloc_push_struct_array(m->frame, fw_model_instance_t, capacity);
      batch->owners = fw_alloc_push_struct_array(m->frame, Id, capacity);
      batch->solved = fw_alloc_push_struct_array(m->frame, const fw_skin_pose_t *, capacity);
      if (!m->batches)
         m->scene->models = m->batches = fw_alloc_push_struct_array(m->frame, fw_model_batch_t, ACTORS);
      batch->draw = m->batches + m->scene->model_batch_count++;
      *batch->draw = (fw_model_batch_t){
          .model = a->model, .instances = batch->instances, .pick_entities = batch->owners,
          .pick_skin = a->pick, .solved = batch->solved};
   }
   unsigned slot = batch->draw->count++;
   batch->owners[slot] = m->owner;
   batch->instances[slot] = body;
   batch->solved[slot] = fw_pose_finish(pose, m->frame);
   assert(batch->solved[slot]);
}

fw_clip_sample_t character_phase(const CharacterRig *a, enum Clip clip, float t, float weight)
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
   if (c->armed && id < AXE)
   {
      enum Clip aim = id <= SNUB ? PistolAim : id <= SAW ? AutoAim : LongAim;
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
   if (g->guest || !g->authorityRig || !g->level->world)
      return;
   Simulation *s = g->sim;
   const Player *p = s->m.player + i;
   const CharacterRig *a = g->authorityRig;
   if ((unsigned)p->avatar >= AVATARS)
      return;
   fw_ragdoll_actor_t *actor = g->level->downed + i;
   if (actor->count)
   {
      remove_survivor(g, i);
      drain_removals(g);
   }
   fw_alloc_tmp_t tmp = fw_alloc_tmp_begin(g->game->frame);
   Character c = {.index = i, .body = {.scale = 1, .yaw = -p->yaw, .position = sub(p->pos, up(.9f))}};
   fw_layers_t *layers = locomotion(a, &c, s->gait + i, s->time, g->game->frame);
   fw_pose_t *pose = fw_layers_evaluate(layers, c.body, g->game->frame);
   fw_ragdoll_spawn_t spawn = {.rig = a[p->avatar].physics, .pose = pose,
                              .fallback_velocity = flat(fw_entity_velocity(g->reg, s->pawn[i]))};
   if (fw_ragdoll_activate(actor, g->level->world, g->reg, ENTITY_LIMB, 2, &spawn))
   {
      V push = add(mul(unit(flat(sub(p->pos, from))), 22), up(4));
      fw_body_push(body(g, actor->bodies[1]), push, add(p->pos, up(.35f)));
   }
   fw_alloc_tmp_end(&tmp);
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

void skin_character(Models *m, const Character *c, RobotPose *mounts)
{
   const CharacterRig *a = m->g->actors + c->avatar;
   float time = m->captureGait ? m->captureTime : m->g->sim->time;
   Gait gait = m->captureGait ? *m->captureGait : c->player || c->robot ? m->g->sim->gait[c->index] : (Gait){0};
   fw_layers_t *layers = locomotion(a, c, &gait, time, m->frame);
   action(a, layers, c, &gait, time);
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
   if (m->captureGait)
   {
      m->captured = pose;
      return;
   }
   if (c->player && (m->g->reviewLevel ? m->g->sim->bodies[c->index].count : m->g->level->downed[c->index].count))
   {
      const Simulation *s = m->g->sim;
      fw_model_instance_t body;
      fw_pose_t *physical = m->g->reviewLevel ?
          fw_ragdoll_snapshot_pose(s->bodies + c->index, a->physics, m->frame, &body) :
          fw_ragdoll_actor_pose(m->g->level->downed + c->index, a->physics, m->g->reg, m->alpha, m->frame, &body);
      if (physical)
      {
         if (c->player->hp)
            fw_ragdoll_recover(physical, pose, 1 - (float)s->recovery[c->index] / RECOVERY_TICKS);
         submit_character(m, c->avatar, body, physical);
         return;
      }
   }
   if (mounts)
      robot_mounts(a, pose, mounts);
   submit_character(m, c->avatar, c->body, pose);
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
   submit_character(m, AVATARS, body, pose);
   return true;
}

// The overlay uses camera-relative targets but the engine solves and renders
// them in world space. Root pitch keeps both shoulders attached when looking up.
typedef struct
{
   fw_model_instance_t body;
   const fw_skin_pose_t *skin;
   fw_model_batch_t batch;
   Id owner;
} ArmDraw;

// Local +X runs out along the right fingers, -X along the left. Flex toward
// the palm about Z and spread only at the knuckle about Y.
static void curl(fw_layers_t *layers, const CharacterRig *a, int side, int digit, V angles, float spread)
{
   float flex[] = {angles.x, angles.y, angles.z};
   float sign = side ? 1 : -1;
   for (int j = 0; j < 3; j++)
   {
      int bone = a->digit[side][digit][j];
      fw_joint_pose_t local;
      fw_layers_joint(layers, bone, &local);
      float z = .5f * sign * flex[j], y = j ? 0 : .5f * sign * spread;
      local.orientation[0] = sinf(y) * sinf(z);
      local.orientation[1] = sinf(y) * cosf(z);
      local.orientation[2] = cosf(y) * sinf(z);
      local.orientation[3] = cosf(y) * cosf(z);
      fw_layers_edit(layers, bone, local, 1);
   }
}

// The index leads the reach. The remaining fingertips peel off, then
// close around the part in succession. Keep the delay in real seconds.
static float uncurl(const HandPose *h, int digit)
{
   float t = h->reload - fminf(.009f, .014f / item[h->item].reload) * digit;
   float approach = clamp(fminf((t - .005f) / .065f, (.19f - t) / .065f), 0, 1);
   float contact = h->cycle ? .755f : .87f;
   float release = clamp(fminf((t - .59f) / .055f, (contact - t) / .085f), 0, 1);
   float open = fmaxf(approach, release);
   if (h->cycle)
      open = fmaxf(open, clamp(fminf((t - .835f) / .055f, (.97f - t) / .065f), 0, 1));
   return fmaxf(h->draw * .58f, open * open * (3 - 2 * open));
}

static void gun_fingers(fw_layers_t *layers, const CharacterRig *a, const HandPose *h)
{
   bool pinch = h->item == SNUB || h->item >= BENELLI;
   float freeIndex = fmaxf(h->lift, h->draw);
   float press = clamp(h->kick * 1.8f, 0, 1);
   V trigger = fw_lerp(v(.47f, .79f, .44f), v(.69f, 1.03f, .7f), press);
   curl(layers, a, 0, 0, fw_lerp(trigger, v(.02f, .12f, .09f), freeIndex), -.062f * freeIndex);
   fw_layers_override(layers, character_phase(a, Idle, 0, .76f * freeIndex), a->thumb[0]);
   fw_layers_override(layers, character_phase(a, Grip, 1, h->reach), a->thumb[1]);
   fw_layers_override(layers, character_phase(a, Idle, 0, uncurl(h, 0)), a->thumb[1]);

   for (int d = 0; d < 4; d++)
   {
      float open = uncurl(h, d);
      float squeeze = .07f * press + .036f * d;
      if (d)
         curl(layers, a, 0, d, v(1.02f + squeeze, 1.16f + squeeze, .74f + squeeze), -.025f);
      V hold = h->item <= SNUB ? v(.79f, 1.03f, .75f) : v(.90f, .58f, .34f);
      if (h->item == SAW || h->item == BENELLI)
         hold = mul(hold, .85f);
      V grasp = pinch && d < 2 ? v(.91f, 1.31f, .84f) : v(.97f, .98f, .67f);
      if (h->item == SAW)
         grasp = v(.44f, .71f, .41f);
      V closed = fw_lerp(hold, grasp, h->reach);
      closed = fw_lerp(closed, v(1.08f, 1.15f, .86f), h->rack);
      closed = add(closed, v(squeeze, squeeze, squeeze));
      V relaxed = v(.10f + .095f * d, .24f + .068f * d, .13f);
      curl(layers, a, 1, d, fw_lerp(closed, relaxed, open), (d - 1.5f) * .115f * open);
   }
}

void skin_arms(App *g, const fw_view_t *view, const HandPose *h, fw_frame_overlay_t *out)
{
   fw_alloc_t *frame = g->game->frame;
   const CharacterRig *a = g->actors + ACTORS;
   int id = h->item;
   bool gun = id >= PISTOL && id <= FIELD;
   enum Clip grip = Grip;
   fw_clip_sample_t base = {a->clip[Idle], g->sim->time, 1, true};
   fw_layers_t *layers = fw_layers_sample(a->motion, &base, 1, frame);
   if (gun)
   {
      enum Clip aim = id <= SNUB ? PistolAim : id <= SAW ? AutoAim : LongAim;
      grip = id <= SNUB ? Grip : id <= SAW ? AutoGrip : LongGrip;
      fw_layers_override(layers, (fw_clip_sample_t){a->clip[aim], g->sim->time, .45f, true}, a->upper);
      if (h->reload > 0)
         fw_layers_override(layers, character_phase(a, aim + 2, h->reload, .58f * sinf(PI * h->reload)), a->upper);
      else if (h->kick > 0)
         fw_layers_override(layers, character_phase(a, aim + 1, 1 - h->kick, .6f * h->kick), a->upper);
   }
   if (id == AXE)
      grip = AxeGrip;
   else if (!id)
      grip = Fist;
   if (h->swing > 0)
   {
      // Both hands stay on the gun during a bash. Limit shoulder travel
      // so the punching shoulder cannot run into the fixed rear grip.
      float drive = (gun ? .2f : .6f) * sinf(PI * h->swing);
      fw_layers_override(layers, character_phase(a, id == AXE ? Swing : Punch, h->swing, drive), a->upper);
   }
   if (h->release > 0)
      fw_layers_override(layers, character_phase(a, Throw, 1 - .5f * h->release, .6f * h->release), a->upper);

   fw_layers_override(layers, character_phase(a, grip, 1, 1), a->fingers);
   if (gun)
      gun_fingers(layers, a, h);
   else if (h->release > 0)
      fw_layers_override(layers, character_phase(a, Throw, .62f, h->release), a->fingers);
   else if (id > AXE)
      fw_layers_override(layers, character_phase(a, Fist, 1, 1), a->support);

   // The prototype uses oversized hands. Shrink the hand subtrees only,
   // keeping the authored shoulder-to-wrist reach for the longest guns.
   for (int side = 0; side < 2; side++)
   {
      fw_joint_pose_t hand;
      fw_layers_joint(layers, a->chain[side].tip, &hand);
      hand.scale = mul(hand.scale, .79f);
      fw_layers_edit(layers, a->chain[side].tip, hand, 1);
   }
   fw_joint_pose_t root;
   fw_layers_joint(layers, a->root, &root);
   float angle = view->camera.pitch * .5f;
   root.orientation[0] = sinf(angle);
   root.orientation[1] = root.orientation[2] = 0;
   root.orientation[3] = cosf(angle);
   fw_layers_edit(layers, a->root, root, 1);

   ArmDraw *draw = fw_alloc_push_struct(frame, ArmDraw);
   draw->body = (fw_model_instance_t){
       .position = add(sub(view->camera.eye, mul(view->up, 1.575f)), mul(view->forward, .04f)),
       .scale = 1,
       .yaw = -view->camera.yaw};
   fw_pose_t *pose = fw_layers_evaluate(layers, draw->body, frame);
   for (int i = 0; i < 2; i++)
      fw_pose_solve_two_bone(pose, a->chain[i], h->wrists[i]);
   draw->skin = fw_pose_finish(pose, frame);
   draw->owner = g->sim->pawn[g->input.me];
   draw->batch = (fw_model_batch_t){.model = a->model, .instances = &draw->body, .count = 1,
                                   .pick_entities = &draw->owner, .solved = &draw->skin};
   out->models = &draw->batch;
   out->model_batch_count = 1;
}

// Exercise the production joint bindings before installing a conversion.
// Test scale as well as validity. Centimetre-scale keys can be valid glTF.
bool check_character(
    const void *bytes, size_t size, fw_alloc_t *arena, fw_alloc_t *frame, const char *path, bool arms, bool test_drop)
{
   CharacterRig a = {0};
   const char *error = fw_rig_decode(bytes, size, arena, frame, &a.rig);
   if (error)
   {
      fprintf(stderr, "%s: %s\n", path, error);
      return false;
   }
   a.motion = fw_motion_create(a.rig, arena);
   if (!a.motion || (!arms && !decode_physics(&a, bytes, size, frame, path)) ||
       !bind_actor(arena, &a, path, arms))
      return false;
   for (int i = 0; i < ClipCount; i++)
   {
      fw_clip_sample_t clip = character_phase(&a, i, .5f, 1);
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
   // Reimport validates the edited rig independently of the reference drop metrics.
   if (test_drop && !check_falls(&a, frame))
      return false;
   printf(
       "%s passed %u joints, %u clips and four limb chains\n",
       path,
       fw_rig_joint_count(a.rig),
       fw_rig_clip_count(a.rig));
   return true;
}
