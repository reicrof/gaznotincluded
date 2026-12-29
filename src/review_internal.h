#pragma once
#include "poses.h"

// Both readers deliver ordered cues to the same viewer clock and mixer.
typedef struct
{
   // A generated frame carries the entire cue ring. Legacy frames can
   // also synthesize a muzzle cue for each player and each recent tick.
   RecordedCue list[CUE_HISTORY + MAXP * MUZZLE_TICKS];
   unsigned count;
} ReviewCues;
_Static_assert((int)CUE_HISTORY >= FW_MATCH_POSES, "Allow every legacy pose to be a cue");

void legacy_world_effects(App *g, fw_match_scene_t *scene, bool advance, bool with_sounds);
void legacy_sounds(App *g, const ReviewCues *fx, fw_match_scene_t *scene);

// Only the pose-era reader needs to interpret releases 1 through 8.
bool legacy_frame(App *g, const fw_match_view_t *viewer, fw_match_scene_t *scene);
