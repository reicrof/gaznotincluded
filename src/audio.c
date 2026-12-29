#include "grenville.h"
#include "catalog.h"
#include "fieldwork_effects.h"

static const struct
{
   const char *path;
   float gain, reach;
   uint32_t catalog;
} bank[SOUNDS] = {
#define SOUND(id, file, gain, reach, ms) [S_##id] = {"assets/fx/" file ".wav", gain, reach, SND_##id},
#include "sound_bank.def"
#undef SOUND
};

uint32_t sound_id(int id)
{
   return (unsigned)id < SOUNDS ? bank[id].catalog : 0;
}

uint32_t one_shot_id(int id)
{
   return (unsigned)id < SOUNDS && bank[id].gain > 0 ? bank[id].catalog : 0;
}

// Bus zero is reserved for reflected effects. Menus, continuous layers
// and network prediction all use the same device and listener.
static const unsigned buses[] = {FW_ACTIVE_EFFECTS, 6, [AMBIENCE_BUS] = 4 + FIELDS,
                                [LOCAL_BUS] = 16, [VEHICLE_BUS] = MOTOR_LAYERS, [DIRECT_BUS] = 64};

void configure_audio(fw_game_config_t *config)
{
   config->effects = gren_effects();
   config->extra_audio_buses = buses + 1;
   config->extra_audio_bus_count = COUNT(buses) - 1;
}

bool spatial_mode(App *g, bool headphones)
{
   if (!g->audio ||
       !fw_audio_configure_spatial(
           g->audio,
           &(fw_audio_spatial_config_t){.mode = headphones ? FW_AUDIO_HRTF : FW_AUDIO_STEREO, .max_hrtf_voices = 24}))
      return false;
   g->headphones = headphones;
   return true;
}

// The source checkout edits the lodge sidecar. Installed games leave their
// shipped map intact and keep a local override beside lighting preferences.
static bool lodge_acoustics(App *g)
{
   fw_acoustics_t rooms;
   char path[4096], local[4096] = {0};
   bool author = !strncmp(lodge_file(), "map-source/", 11);
   if (!fw_game_asset_path(author ? "map-source/grenville.rooms" : "maps/grenville.rooms", path, sizeof path))
      return false;
   if (!author && !g->opts.headless)
      fw_game_preferences_path("Grenville", "GazNotIncluded", "grenville.rooms", local, sizeof local);
   if ((!local[0] || !fw_acoustics_load(local, &rooms)) && !fw_acoustics_load(path, &rooms))
      return false;
   return fw_audio_configure_acoustics(g->audio, &rooms, author ? path : local) &&
          fw_audio_bus_reverb(g->audio, 0, .50f) &&
          fw_audio_bus_reverb(g->audio, DIRECT_BUS, .50f) &&
          fw_audio_preview_clip(g->audio, 0, "Footstep", g->sounds[S_WOOD_0], DIRECT_BUS) &&
          fw_audio_preview_clip(g->audio, 1, "Pistol", g->sounds[S_M1911], DIRECT_BUS);
}

bool open_audio(App *g)
{
   // Headless asset checks explicitly request a temporary test device.
   g->audio = g->opts.headless ? fw_audio_open(buses, COUNT(buses)) : fw_game_effect_audio(g->game);
   if (!g->audio)
      return false;
   bool complete = true;
   if (!spatial_mode(g, g->headphones))
      spatial_mode(g, false);
   for (int i = 0; i < COUNT(g->sounds); i++)
   {
      const char *path = bank[i].path;
      g->sounds[i] = g->opts.headless ? fw_audio_load(g->audio, path) : fw_game_effect_clip(g->game, sound_id(i));
      if (!g->sounds[i])
      {
         fprintf(stderr, "Could not load %s\n", path);
         complete = false;
      }
   }
   if (!g->opts.characters && !lodge_acoustics(g))
   {
      fprintf(stderr, "Cannot load lodge acoustics. Continuing dry. %s\n", fw_audio_error());
      complete = false;
   }
   return complete;
}

void stop_scene_loops(App *g)
{
   fw_audio_stop_bus(g->audio, AMBIENCE_BUS);
   fw_audio_stop_bus(g->audio, VEHICLE_BUS);
   g->wind = g->bed = g->generator = g->hearth = 0;
   memset(g->flames, 0, sizeof g->flames);
   memset(g->motor, 0, sizeof g->motor);
}

// UI feedback has its own bus and survives scene changes.
void stop_scene_sound(App *g)
{
   if (!g->audio)
      return;
   stop_scene_loops(g);
   fw_audio_stop_bus(g->audio, DIRECT_BUS);
   fw_audio_stop_bus(g->audio, LOCAL_BUS);
   fw_audio_reset_reverb(g->audio);
   g->aimingSound = false;
}

int phase_sound(int phase)
{
   switch (phase)
   {
      case WAVE: return S_WAVE;
      case BREAK: return S_CLEAR;
      case WIN: return S_WIN;
      case LOSS: return S_LOSS;
      default: return -1;
   }
}

void sound_listener(App *g, fw_camera_t c)
{
   V f = fw_camera_forward(c);
   fw_audio_master_gain(g->audio, g->vol);
   fw_audio_bus_gain(g->audio, 0, g->sfx);
   fw_audio_bus_gain(g->audio, DIRECT_BUS, g->sfx);
   fw_audio_bus_gain(g->audio, 1, g->uiVol);
   fw_audio_bus_gain(g->audio, AMBIENCE_BUS, g->ambience);
   fw_audio_bus_gain(g->audio, VEHICLE_BUS, g->sfx);
   fw_audio_bus_gain(g->audio, LOCAL_BUS, g->sfx);
   fw_audio_listener(g->audio, c.eye, f, cross(right(c.yaw), f));
   if (g->reviewAudio.active)
      g->reviewAudio.listener = c.eye;
}

void mix_scene(App *g, App *scene, fw_camera_t c)
{
   sound_listener(g, c);
   if (!g->wind && g->sounds[S_WIND])
      g->wind = fw_audio_play(g->audio, AMBIENCE_BUS, g->sounds[S_WIND], 0, true);
   if (!g->bed && g->sounds[S_BED])
      g->bed = fw_audio_play(g->audio, AMBIENCE_BUS, g->sounds[S_BED], 0, true);
   Player *p = self(scene);
   bool first = playing(scene) && !scene->thirdPerson && p->hp;
   bool aiming = first && p->aim;
   if (aiming != g->aimingSound && first && !p->load && (g == scene || g->reviewAudio.running))
      local_sound(g, S_AIM);
   g->aimingSound = aiming;
   landscape_sound(g, scene, c.eye);
}

bool record_sound(App *g, int sound, V at)
{
   if (g->guest || g->reviewLevel || !g->game || !g->game->engine)
      return false;
   uint32_t id = one_shot_id(sound);
   return id && fw_sound_emit(g->game, id, at);
}

void sound(App *g)
{
   mix_scene(g, g, camera(g->game, 1));
}

static bool audible(const App *g, int id)
{
   return g->audio && !g->scrubbing && (unsigned)id < SOUNDS && g->sounds[id] && bank[id].gain > 0;
}

void ui_sound(App *g, int id)
{
   if (!audible(g, id))
      return;
   // Use the UI clock, which keeps advancing while the game is paused.
   // Let the click take precedence over a brush that just started.
   if (id == S_TICK && g->ui.time_ms < g->nextHighlight)
      return;
   if (g->highlight)
      fw_audio_fade_stop(g->audio, g->highlight, 8);
   fw_audio_playback_t voice = fw_audio_play(g->audio, 1, g->sounds[id], bank[id].gain, false);
   g->highlight = id == S_TICK ? voice : 0;
   g->nextHighlight = g->ui.time_ms + (id == S_TICK ? 72 : 110);
}

void local_sound(App *g, int id)
{
   if (audible(g, id))
   {
      fw_audio_playback_t voice = fw_audio_play(g->audio, LOCAL_BUS, g->sounds[id], bank[id].gain, false);
      if (voice && bank[id].reach)
         fw_audio_voice_pitch(g->audio, voice, .984f + .032f * noise(++g->soundSequence), 0);
   }
}

void world_sound(App *g, int id, V at)
{
   if (!audible(g, id))
      return;
   // Keep the player's own hands and damage centred even with headphones.
   // Reserve their voices so a crowd of nearby robots can't steal a shot.
   V listener = g->reviewAudio.active ? g->reviewAudio.listener : eye(self(g));
   float distance = len(sub(at, listener));
   if (distance > 23 && (id == S_BOT_LEFT || id == S_BOT_RIGHT || id == S_HEAVY))
      return;
   if (distance < 1.4f)
   {
      local_sound(g, id);
      return;
   }
   float reach = bank[id].reach;
   if (!reach)
      return;
   float variation = noise(++g->soundSequence) - .5f;
   fw_audio_play_at(g->audio, DIRECT_BUS, g->sounds[id],
       (fw_audio_source_t){.position = at, .gain = bank[id].gain, .min_distance = reach,
                           .max_distance = fminf(75, 12 * reach), .priority = reach >= 3,
                           .pitch = 1 + .055f * variation});
}

int shot_sound(int gun, unsigned count)
{
   static const int takes[][2] = {
       [EAGLE] = {S_EAGLE, S_EAGLE_B},
       [PISTOL] = {S_M1911, S_M1911_B}, [NINE] = {S_NINE, S_NINE_B}, [SNUB] = {S_SNUB, S_SNUB_B},
       [UZI] = {S_UZI, S_UZI_B}, [AK] = {S_AK, S_AK_B}, [M4] = {S_M4, S_M4_B},
       [SAW] = {S_SAW, S_SAW_B}, [SNIPER] = {S_M107, S_M107_B}, [HUNT] = {S_HUNT, S_HUNT_B},
       [BENELLI] = {S_BENELLI, S_BENELLI_B}, [DOUBLE] = {S_DOUBLE, S_DOUBLE_B}, [FIELD] = {S_FIELD, S_FIELD_B}};
   return is_gun(gun) ? takes[gun][(count - 1) & 1] : -1;
}

// The fixed tick crosses a marker once even when a reload isn't an integral
// number of ticks. Never schedule future markers that an interruption can cancel.
static bool crossed(float remaining, float duration, float progress)
{
   float at = duration * (1 - progress);
   return remaining > at && remaining - DT <= at;
}

int load_sound(const Gear *gear, float remaining)
{
   int gun = gear->type;
   if (gun == APPLE)
      return crossed(remaining, 2, .19f) ? S_BITE : crossed(remaining, 2, .57f) ? S_BITE_B : -1;
   if (!is_gun(gun))
      return -1;
   float duration = item[gun].reload;
   bool rifle = !is_pistol(gun);
   if (is_shotgun(gun))
   {
      // The over/under stays open between shells. Its hinge opens on
      // the initial reload command and closes only after the last feed.
      if (crossed(remaining, duration, .20f))
         return S_SHELL_FETCH;
      if (crossed(remaining, duration, gun == DOUBLE ? .50f : .59f))
         return gun == DOUBLE ? S_BREECH : S_SHELL;
      if (gun == DOUBLE && (gear->ammo + 1 >= item[gun].cap || gear->shells == 1) &&
          crossed(remaining, duration, .90f))
         return S_HINGE_CLOSE;
      return -1;
   }
   if (crossed(remaining, duration, gun == SNUB ? .13f : .20f))
      return gun == SNUB ? S_CYLINDER_OPEN : rifle ? S_RIFLE_OUT : S_PISTOL_OUT;
   if (crossed(remaining, duration, .58f))
      return gun == SNUB ? S_SPEEDLOADER : rifle ? S_RIFLE_IN : S_PISTOL_IN;
   if (gun == SNUB)
      return crossed(remaining, duration, .94f) ? S_CYLINDER_CLOSE : -1;
   if (!gear->ammo && crossed(remaining, duration, .76f))
      return rifle ? S_RIFLE_BOLT : S_PISTOL_SLIDE;
   if (!gear->ammo && crossed(remaining, duration, .86f))
      return rifle ? S_RIFLE_BOLT_RETURN : S_PISTOL_SLIDE_RETURN;
   return -1;
}
