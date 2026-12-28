#include "character_internal.h"
#include <sys/stat.h>

static const char *const names[ClipCount] = {
    "Idle",         "Walk",    "Back",      "Left",       "Right",    "Run",       "RunBack",   "RunLeft",
    "RunRight",     "Jump",    "Fall",      "Land",       "Down",     "Hit",       "Punch",     "Swing",
    "Throw",        "Fist",    "Grip",      "AxeGrip",    "AutoGrip", "LongGrip",  "PistolAim", "PistolShoot",
    "PistolReload", "AutoAim", "AutoShoot", "AutoReload", "LongAim",  "LongShoot", "LongReload"};

const fw_ragdoll_rig_t *robot_rig(const App *g)
{
   return g->charactersReady > AVATARS ? g->actors[AVATARS].physics : NULL;
}

static bool decode_physics(CharacterRig *a, const void *data, size_t size, fw_alloc_t *assets, fw_alloc_t *frame, const char *path)
{
   const char *error = fw_ragdoll_bind_glb(data, size, a->rig, assets, frame, &a->physics, &a->definition);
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
   if (!arms && !a->physics && !bind_physics(a, arena))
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
   ok = ok && decode_physics(a, data, size, g->game->engine, frame, path);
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
   g->authorityAnimations = fw_alloc_push_struct_array(assets, fw_animator_binding_t, AVATARS);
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
      g->authorityAnimations[i] = character_binding(g->authorityRig);
      g->authorityAnimations[i].rig = a->physics;
   }
   return true;
}

// Keep a bounded number of decoded models alive. The renderer owns outstanding
// requests and retires them even when the player quits or changes sessions.
bool load_characters(App *g, bool wait)
{
   if (!g->actors)
   {
      g->actors = fw_alloc_push_struct_array(g->game->engine, CharacterRig, CHARACTER_COUNT);
      g->animations = fw_alloc_push_struct_array(g->game->engine, fw_animator_binding_t, CHARACTER_COUNT);
   }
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
      g->animations[i] = character_binding(a);
      g->charactersReady++;
   }
   return true;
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
   if (!a.motion || (!arms && !decode_physics(&a, bytes, size, arena, frame, path)) ||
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
