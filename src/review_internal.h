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

unsigned review_cue_ticks(unsigned kind);
void review_effects(App *g, const ReviewCues *fx, bool advance);
void review_sound(App *g, int id, V position);

// Only the pose-era reader needs to interpret releases 1 through 8.
bool legacy_frame(App *g, const fw_match_view_t *viewer, fw_match_scene_t *scene);
void legacy_review_audio(App *g, const fw_match_view_t *view, unsigned span, bool continuous);
