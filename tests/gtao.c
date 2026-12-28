// Same game, worker physics, world rendering, view model and HUD as play.
// Sample successive submissions. The offscreen target waits for the preceding
// GPU frame before reuse. No screenshots, logging or file I/O during timing.
#include "grenville.h"
#include <SDL3/SDL.h>
#include <math.h>

enum { WARMUP = 60, PAIRED = 240, SAMPLES = 600, BLOCK = 12 };
static void (*present)(fw_game_t *, fw_frame_info_t);
static unsigned frame;
static uint64_t last, times[SAMPLES];
static unsigned draws[SAMPLES], volumes[SAMPLES];
static const char *capture;
static bool first_on, continuous, sweeping, full_hd;
static bool enabled[SAMPLES];

// Look across both long banks and the porch without changing simulation input.
static fw_camera_t sweep(const fw_game_t *game, float alpha)
{
   fw_camera_t view = camera(game, alpha);
   if (frame >= WARMUP)
   {
      float turn = 2.f * PI * (frame - WARMUP) / SAMPLES;
      view.yaw += turn;
      view.pitch -= .15f * (1.f - cosf(turn));
   }
   return view;
}

static bool mode(unsigned i)
{
   return first_on != (bool)((i / BLOCK) & 1);
}

static void measure(fw_game_t *game, fw_frame_info_t info)
{
   uint64_t now = SDL_GetTicksNS();
   present(game, info);
   ++frame;
   if (!info.draws || info.volumes_dropped)
      exit(1);
   if (frame == 1)
   {
      if (full_hd && !fw_window_set_mode(game->window, (fw_window_size_t){1920, 1080}, false))
      {
         fprintf(stderr, "Could not resize the offscreen target to 1920x1080\n");
         exit(1);
      }
      // Continuous runs must exercise the game's own GTAO defaults.
      if (!fw_renderer_gtao_strength(game->renderer) ||
          (!continuous && !fw_renderer_set_feature(game->renderer, FW_RENDER_GTAO, first_on)))
         exit(1);
   }
   if (frame >= WARMUP && (info.width != (full_hd ? 1920u : 1280u) || info.height != (full_hd ? 1080u : 720u)))
   {
      fprintf(stderr, "Unexpected offscreen size %ux%u\n", info.width, info.height);
      exit(1);
   }
   if (continuous && frame >= WARMUP &&
       fw_renderer_volume_resolution(game->renderer) != (full_hd ? FW_VOLUME_QUARTER : FW_VOLUME_HALF))
   {
      fprintf(stderr, "Unexpected exterior volume resolution\n");
      exit(1);
   }
   if (capture)
   {
      unsigned target = WARMUP + (sweeping ? SAMPLES / 4 : 0);
      if (frame == target - 1)
         fw_renderer_capture_next(game->renderer, false);
      if (frame == target)
      {
         SDL_Surface *image = SDL_CreateSurface(info.width, info.height, SDL_PIXELFORMAT_RGBA32);
         if (!image || !fw_renderer_read_capture(game->renderer, info.width, info.height, image->pixels,
                                                info.width * info.height * 4) || !SDL_SavePNG(image, capture))
            exit(1);
         SDL_DestroySurface(image);
         fw_game_exit(game, 0);
      }
      return;
   }
   if (frame > WARMUP)
   {
      unsigned i = frame - WARMUP - 1;
      enabled[i] = fw_renderer_feature(game->renderer, FW_RENDER_GTAO);
      times[i] = now - last;
      if (!continuous && (i + 1) % BLOCK == 0 && !fw_renderer_set_feature(game->renderer, FW_RENDER_GTAO, mode(i + 1)))
         exit(1);
      draws[i] = info.draws;
      volumes[i] = info.volumes_drawn;
      if (i + 1 == (continuous ? SAMPLES : PAIRED))
      {
         for (unsigned j = 0; j <= i; ++j)
            // The first interval after a switch still includes the previous GPU submission.
            if (continuous || j % BLOCK >= 2)
               printf("GTAO,%u,%u,%u,%u,%u,%u,%" SDL_PRIu64 "\n",
                      enabled[j], info.width, info.height, WARMUP + j + 1, draws[j], volumes[j], times[j]);
         fw_game_exit(game, 0);
      }
   }
   last = now;
}

int bench_gtao(fw_game_display_t *display, const fw_game_config_t *config, const fw_game_module_t *module, const void *launch)
{
   fw_game_module_t test = *module;
   fw_game_config_t options = *config;
   options.offscreen = true;
   options.fixed_frame = true;
   present = test.presented;
   test.presented = measure;
   const char *setting = getenv("GREN_GTAO_BENCH");
   if (!setting)
      return 2;
   sweeping = !strcmp(setting, "sweep");
   if (sweeping)
      test.camera = sweep;
   continuous = sweeping || !strcmp(setting, "exterior");
   first_on = !strcmp(setting, "on");
   full_hd = getenv("GREN_GTAO_1080") != NULL;
   capture = getenv("GREN_GTAO_CAPTURE");
   return fw_game_run_on_display(display, &options, &test, launch);
}
