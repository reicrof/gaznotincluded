#include "character_internal.h"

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
   bool pinch = h->item == SNUB || is_shotgun(h->item);
   float freeIndex = fmaxf(h->lift, h->draw);
   float press = clamp(h->kick * 1.8f, 0, 1);
   V trigger = fw_lerp(v(.47f, .79f, .44f), v(.69f, 1.03f, .7f), press);
   curl(layers, a, 0, 0, fw_lerp(trigger, v(.02f, .12f, .09f), freeIndex), -.062f * freeIndex);
   if (h->item == EAGLE)
   {
      // Wrap the thumb around the deep backstrap, below the moving slide.
      const float thumb[][4] = {{-.24446f, .22252f, -.46414f, .82177f},
                                {.24908f, -.38838f, .52189f, .71746f}};
      for (int j = 0; j < 2; j++)
      {
         int bone = fw_rig_joint(a->rig, j ? "Thumb_02_R" : "Thumb_01_R");
         fw_joint_pose_t local;
         fw_layers_joint(layers, bone, &local);
         memcpy(local.orientation, thumb[j], sizeof thumb[j]);
         fw_layers_edit(layers, bone, local, 1);
      }
   }
   else
      fw_layers_override(layers, character_phase(a, Idle, 0, .76f * freeIndex), a->thumb[0]);
   fw_layers_override(layers, character_phase(a, Grip, 1, h->reach), a->thumb[1]);
   fw_layers_override(layers, character_phase(a, Idle, 0, uncurl(h, 0)), a->thumb[1]);

   for (int d = 0; d < 4; d++)
   {
      float open = uncurl(h, d);
      float squeeze = .07f * press + .036f * d;
      if (d)
         curl(layers, a, 0, d, v(1.02f + squeeze, 1.16f + squeeze, .74f + squeeze), -.025f);
      V hold = is_pistol(h->item) ? v(.79f, 1.03f, .75f) : v(.90f, .58f, .34f);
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
   bool gun = is_gun(id);
   enum Clip grip = Grip;
   fw_clip_sample_t base = {a->clip[Idle], g->sim->time, 1, true};
   fw_layers_t *layers = fw_layers_sample(a->motion, &base, 1, frame);
   if (gun)
   {
      enum Clip aim = is_pistol(id) ? PistolAim : id <= SAW ? AutoAim : LongAim;
      grip = is_pistol(id) ? Grip : id <= SAW ? AutoGrip : LongGrip;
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
