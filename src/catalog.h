#pragma once
#include <fieldwork/effects.h>

// The network bank retains its compact slot numbers. Fieldwork derives
// stable replay IDs and the catalog fingerprint from these declarations.
// Allow for the slowest pitch, 1 - .0275 = 389 / 400, on spatial clips.
#define SOUND(id, file, level, reach, ms) \
   static const fw_sound_def_t snd_##id = { \
       .key = "grenville." #id, .asset = "assets/fx/" file ".wav", \
       .gain = level, .duration_ms = (level) ? ((reach) ? (ms * 400 + 388) / 389 : ms) : 0, .loop = !(level), \
       .replaceable = (reach) != 0, \
       .centered = !(reach), .pitch_variation = (reach) ? .0275f : 0, \
       .min_distance = reach, .max_distance = (reach) && 12 * (reach) < 75 ? 12 * (reach) : 75};
#include "sound_bank.def"
#undef SOUND

#include "visuals.h"
// One definition per visual. The game supplies contact normals, wind and
// positions. Fieldwork resolves the instances and records admitted births.

static const fw_effect_def_t fx_gren_flash = {
   .key = "grenville.flash", .particles = {
       {.count = 5, .lifetime_ms = 57, .radius = .047, .spread = 1.42, .color = {4, 1.65, .21}},
       {.count = 4, .sprite = 5, .sprite_count = 2, .spin_variation = 1, .lifetime_ms = MUZZLE_SMOKE_MS,
        .radius = .03, .end_radius = .19, .spread = .38, .velocity = {0, .28, 0},
        .color = {.33, .35, .38}, .opacity = .25, .flags = FW_PARTICLE_ALPHA}}};

static const fw_effect_def_t fx_gren_sparks = {
   .key = "grenville.sparks", .particles = {
       {.count = 11, .lifetime_ms = 320, .radius = .081, .spread = 3.4, .spread_drag = 2, .gravity = 8.5,
        .velocity = {0, 1.3, 0}, .color = {4, 1.38, .24}, .lifetime_variation = .48, .sprite = 7,
        .flags = FW_PARTICLE_ALONG_VELOCITY}}};

static const fw_effect_def_t fx_gren_explosion = {
   .key = "grenville.explosion", .particles = {
       {.count = 58, .lifetime_ms = 820, .radius = .136, .spread = 8, .spread_drag = 2, .gravity = 8.5,
        .velocity = {0, 1.3, 0}, .color = {4, 1.38, .24}, .lifetime_variation = .48, .sprite = 7,
        .flags = FW_PARTICLE_ALONG_VELOCITY},
       {.count = 30, .lifetime_ms = 470, .radius = .56, .spread = 5, .spread_drag = 1, .velocity = {0, 1, 0},
        .color = {3, .54, .06}, .stagger_ms = 120},
       {.count = 21, .sprite = 5, .sprite_count = 2, .spin_variation = 1, .lifetime_ms = 1770, .radius = .33,
        .end_radius = 1.13, .spread = 2.3, .spread_drag = 1, .velocity = {0, 1, 0},
        .color = {.11, .13, .14}, .opacity = .61, .fade_in = .15, .flags = FW_PARTICLE_ALPHA}}};

static const fw_effect_def_t fx_gren_interaction = {
   .key = "grenville.interaction", .particles = {
       {.count = 14, .lifetime_ms = 440, .velocity = {0, .7, 0}, .spread = 1, .radius = .033,
        .color = {.12, 2, 1.87}}}};

static const fw_effect_def_t fx_gren_flame = {
   .key = "grenville.flame", .particles = {
       {.count = 7, .sprite = 1, .sprite_count = 4, .lifetime_ms = 770, .radius = .312, .end_radius = .094,
        .velocity = {0, 1.47, 0}, .stagger_ms = 48, .spread = .28, .turbulence = .082,
        .color = {1.74, .42, .023}, .opacity = .62, .lifetime_variation = .39, .fade_in = .11,
        .fade_out = .54},
       {.count = 5, .sprite = 1, .sprite_count = 4, .lifetime_ms = 438, .radius = .254,
        .velocity = {0, .97, 0}, .spread = .28, .turbulence = .057, .color = {3.33, 1.21, .126},
        .opacity = .62, .fade_out = .65}}};

static const fw_effect_def_t fx_gren_embers = {
   .key = "grenville.embers", .particles = {
       {.count = 4, .lifetime_ms = 1553, .radius = .022, .velocity = {.24, 1.26, 0}, .spread = .57,
        .turbulence = .22, .color = {4, 1.44, .21}, .stagger_ms = 182, .lifetime_variation = .34}}};

static const fw_effect_def_t fx_gren_chimney = {
   .key = "grenville.chimney", .particles = {
       {.count = 3, .sprite = 5, .sprite_count = 2, .spin_variation = .3, .lifetime_ms = 5760,
        .velocity = {.94, 1.15, .05}, .turbulence = .48, .spread = .35, .radius = .47,
        .end_radius = 2.39, .fade_in = .09, .opacity = .19, .color = {.21, .265, .36},
        .flags = FW_PARTICLE_ALPHA}}};

static const fw_effect_def_t fx_gren_snow = {
   .key = "grenville.snow", .particles = {
       {.count = 3, .sprite = 8, .spin_variation = 2, .lifetime_ms = 6830, .velocity = {.4, -1.93, .06},
        .lifetime_variation = .16, .spread = .68, .turbulence = .46, .radius = .048,
        .end_radius = .034, .color = {.62, .72, .91}, .opacity = .61, .fade_in = .13, .fade_out = .2,
        .flags = FW_PARTICLE_ALPHA}}};

static const fw_effect_def_t fx_gren_flurry = {
   .key = "grenville.flurry", .particles = {
       {.count = 4, .sprite = 8, .lifetime_ms = 2970, .velocity = {.6f, -1.25f, .02f}, .spread = .51f,
        .turbulence = .4f, .spin_variation = 1, .radius = .032f, .end_radius = .016f,
        .color = {.64f, .78f, .97f}, .opacity = .63f, .fade_in = .18f, .fade_out = .23f,
        .flags = FW_PARTICLE_ALPHA}}};

static const fw_effect_def_t fx_gren_dust = {
   .key = "grenville.dust", .particles = {
       {.count = 5, .lifetime_ms = 3700, .radius = .013, .end_radius = .009, .velocity = {.07, -.17, .1},
        .spread = .51, .turbulence = .15, .fade_in = .35, .fade_out = .5, .color = {1, .63, .34},
        .opacity = .61}}};

static const fw_effect_def_t fx_gren_smoke = {
   .key = "grenville.smoke", .particles = {
       {.count = 14, .sprite = 5, .sprite_count = 2, .spin_variation = .43, .lifetime_ms = 2600, .radius = .41,
        .end_radius = 2.57, .velocity = {0, .53, 0}, .spread = 2.25, .spread_drag = .61,
        .turbulence = .43, .color = {.16, .21, .25}, .opacity = .77, .fade_in = .15, .fade_out = .31,
        .flags = FW_PARTICLE_ALPHA}}};

static const fw_effect_def_t fx_gren_hole = {
   .key = "grenville.hole", .decal = {
       .sprite = 1, .radius = .064f, .depth = .055f, .lifetime_ms = MARK_SECONDS * 1000,
       .fade_ms = 5000}};

static const fw_effect_def_t fx_gren_soot = {
   .key = "grenville.soot", .decal = {
       .sprite = 4, .radius = .44f, .depth = .055f, .lifetime_ms = SOOT_SECONDS * 1000,
       .fade_ms = 5000}};

static const fw_effect_def_t fx_gren_crater = {
   .key = "grenville.crater", .decal = {
       .sprite = 5, .radius = 1.72f, .depth = .055f, .lifetime_ms = MARK_SECONDS * 1000,
       .fade_ms = 5000, .grow_ms = 85}};

static const fw_effect_def_t fx_gren_scorch = {
   .key = "grenville.scorch", .decal = {
       .sprite = 7, .radius = 1.92f, .depth = .055f, .lifetime_ms = MARK_SECONDS * 1000,
       .fade_ms = 5000, .grow_ms = 680}};

static const fw_effect_def_t fx_gren_glow = {
   .key = "grenville.glow", .decal = {
       .sprite = 8, .radius = 1.92f, .depth = .055f, .lifetime_ms = 9300,
       .fade_ms = 4400, .blend = FW_DECAL_ADDITIVE, .grow_ms = 680}};
