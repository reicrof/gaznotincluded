#pragma once
#include "poses.h"
#include <fieldwork/editor_ragdoll.h>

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

enum { SPINE_PART = 1, HEAD_PART = 2 };

typedef struct CharacterRig
{
   fw_model_request_t *request;
   fw_animated_model_t *model;
   const fw_rig_t *rig;
   const fw_ragdoll_rig_t *physics;
   fw_ragdoll_asset_t definition;
   fw_editor_ragdoll_state_t *draft;
   const char *source_path;
   const fw_motion_t *motion;
   const fw_pick_skin_t *pick;
   const fw_animation_clip_t *clip[ClipCount];
   fw_mask_t *upper, *fingers, *support, *thumb[2];
   int digit[2][4][3];
   fw_ik_binding_t chain[4];
   int hips, chest, head, root;
} CharacterRig;

fw_animator_binding_t character_binding(const CharacterRig *rig);
void submit_character(Models *m, int avatar, fw_model_instance_t body, fw_pose_t *pose);
fw_clip_sample_t character_phase(const CharacterRig *a, enum Clip clip, float t, float weight);
fw_editor_ragdoll_desc_t character_preview(App *g, fw_alloc_t *frame);
bool check_falls(CharacterRig *rig, fw_alloc_t *frame);
