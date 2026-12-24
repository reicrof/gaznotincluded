#pragma once
#include "grenville.h"
typedef fw_part_pose_t Pose3;
typedef struct
{
   fw_part_batch_t *batch;
   Pose3 *poses;
   int count[240], offset[240], id[2200];
   int n, capacity;
   const App *g;
   fw_alloc_t *frame;
} Models;
V display_muzzle(App *g, V origin);
void mesh(Models *m, int id, Pose3 pose);
fw_parts_t grouped(Models *m);
void survivor(Models *m, int index, V feet, float yaw, float height, const Player *p, int avatar);
typedef struct
{
   V visor, chest, wrist[2], elbow[2];
} RobotPose;
RobotPose automaton(Models *m, int index, const Robot *r);
V drone_pose(Models *m, const Robot *r);
