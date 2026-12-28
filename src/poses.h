#pragma once
#include "grenville.h"

fw_ragdoll_config_t character_physics(void);

typedef fw_part_pose_t Pose3;
typedef struct
{
   fw_part_batch_t *batch;
   Pose3 *poses;
   Id owner, *owners;
   int count[240], offset[240], id[2200];
   int n, capacity;
   const App *g;
   float alpha;
   fw_alloc_t *frame;
   fw_scene_draw_t *scene;
   fw_model_batch_t *batches;
   struct ActorBatch *actors[ACTORS];
} Models;
enum
{
   REAR_NOTCH = 94,
   REAR_RING,
   FRONT_BLADE,
   FRONT_PAINT,
   REAR_PAINT
};
typedef struct
{
   fw_ik_target_t wrists[2];
   float reload, kick, swing, release;
   float lift, reach, rack, draw;
   bool cycle;
   int item;
} HandPose;
void skin_arms(App *g, const fw_view_t *view, const HandPose *hands, fw_frame_overlay_t *out);
V display_muzzle(App *g, V origin);
void mesh(Models *m, int id, Pose3 pose);
fw_parts_t grouped(Models *m);
void survivor(Models *m, int index, V feet, float yaw, float height, const Player *p, int avatar);
typedef struct
{
   V visor, edge, gun, lens, chest, plate, wrist[2], elbow[2];
} RobotPose;
typedef struct
{
   int index, avatar;
   Gait gait;
   float time;
   Pose3 *weapon;
   int weaponParts;
   fw_model_instance_t body;
   fw_ik_target_t goals[4];  // Right hand, left hand, right foot, left foot.
   const Player *player;
   const Robot *robot;
   V hipOffset;
   float reload;
   bool armed;
} Character;
bool draw_fall(Models *m, int i, float alpha, RobotPose *mounts);
Character robot_character(int index, const Robot *robot, Gait gait, float time);
const fw_ragdoll_rig_t *robot_rig(const App *g);
fw_pose_t *robot_release_pose(const App *g, const RobotFall *fall, fw_alloc_t *frame);
unsigned character_joints(const App *g, int avatar);
const fw_ragdoll_rig_t *character_rig(const App *g, int avatar);
void skin_character(Models *m, const Character *actor, RobotPose *mounts);
void inspect_character(Models *m);
RobotPose automaton(Models *m, int index, const Robot *r);
V drone_pose(Models *m, const Robot *r);
