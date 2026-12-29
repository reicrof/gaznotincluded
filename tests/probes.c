// Exercise the normal lodge, streamed instances, first-person weapon and lighting.
// The cameras are deliberately independent of the player's starting position.
#include "poses.h"
#include <SDL3/SDL.h>

enum { WARM = 30, TOTAL = 600 };
static unsigned frame, refreshes;
static bool off, force, full_hd, inspect;
static const char *output;
static const char *const shots[] = {"eye", "oblique", "drop", "held", "reload", "fade", "outside", "cabin", "blackout"};
static void (*update)(fw_game_t *, bool);
static uint64_t last, times[TOTAL];
static unsigned draws[TOTAL], shadows[TOTAL];

static void check(bool valid, const char *what)
{
   if (!valid)
   {
      fprintf(stderr, "Probe frame %u: %s (%s)\n", frame, what, SDL_GetError());
      exit(1);
   }
}

static unsigned shot(void)
{
   return frame / 30;
}

static void tick(fw_game_t *game, bool paused)
{
   update(game, paused);
   App *g = game->state;
   if (output && frame == 240)
      grid_set_stage(g, POWER_BREAKER);
   // Keep the timed interval on a single effective preset, even through the
   // normal flicker. Then cross both grid boundaries outside that interval.
   if (frame == OUTAGE_TICK - 2)
      grid_set_stage(g, POWER_RESTORED);
   if (frame == WARM + TOTAL)
      grid_set_stage(g, POWER_BREAKER);
   if (frame == WARM + TOTAL + 1)
      grid_set_stage(g, POWER_GENERATOR);
   if (frame == WARM + TOTAL + 2)
      grid_set_stage(g, POWER_RESTORED);
   if (frame == 60)
   {
      g->sim->m.upgrades |= EYE_CAPTURED;
      V p = g->map->controls[CONTROL_EYE];
      p.y = .366f;
      check(drop_item(g, equip(EAGLE), p, ZERO, -1, false), "Eagle drop");
   }
   if (frame == 90)
   {
      set_drop(g, 0, (Drop){0});
      *held(self(g)) = equip(EAGLE);
   }
   if (frame == 120)
   {
      held(self(g))->ammo = 0;
      self(g)->load = item[EAGLE].reload;
   }
}

static fw_camera_t preview(const fw_game_t *game, float alpha)
{
   (void)alpha;
   const App *g = game->state;
   V p = g->map->controls[CONTROL_EYE];
   fw_camera_t c = {.eye = add(p, v(3.35f, .1f, 3.35f)), .yaw = -.25f * PI, .pitch = -.02f, .vertical_fov = .84f};
   if (shot() == 1)
   {
      c.eye = add(p, v(1.7f, -.35f, 4));
      c.yaw = -.40f;
      c.pitch = .08f;
      c.vertical_fov = .87f;
   }
   else if (shot() == 2)
   {
      c.eye = add(p, v(.19f, 0, .31f));
      c.eye.y = .64f;
      c.yaw = -.55f;
      c.pitch = -.80f;
      c.vertical_fov = .68f;
   }
   else if (shot() >= 3)
   {
      c.eye = add(p, v(shot() == 5 ? 2.65f : shot() == 6 ? 4 : .4f, -.3f, 1));
      c.yaw = 2.32f + .12f * sinf(frame * .033f);
      c.pitch = -.1f;
      c.vertical_fov = .96f;
      if (output && (shot() == 7 || shot() == 8))
      {
         c.eye = v(-13, 1.63f, -9);
         c.yaw = 2.32f;
      }
   }
   return c;
}

static void scene(const fw_scene_context_t *ctx, fw_scene_draw_t *s)
{
   draw(ctx, s);
   check(!s->map_count && s->probe_count == 2 && s->probe_lighting, "expected outdoor and cabin probes");
   if (frame == 0 || frame == 30)
   {
      static V first;
      const App *g = ctx->state;
      const Pose3 *eye = NULL;
      for (unsigned i = 0; i < s->parts.count; ++i)
         if (s->parts.batches[i].part == g->model[GOLD_EYE])
            eye = s->parts.batches[i].poses;
      check(eye && fabsf(len(eye->x) - 1.5f) < .001f, "eye scale");
      if (!frame)
         first = unit(eye->x);
      else
         check(fabsf(dot(first, unit(eye->x)) - cosf(PI / 8)) < .01f, "eye rotation");
   }
   if (off)
      s->probe_count = 0;
   else if (force)
   {
      fw_reflection_probe_t *probe = fw_alloc_push_struct_array(ctx->frame, fw_reflection_probe_t, s->probe_count);
      for (unsigned i = 0; i < s->probe_count; ++i)
      {
         probe[i] = s->probes[i];
         probe[i].revision = frame;
      }
      s->probes = probe;
   }
}

static void hands(fw_game_t *game, const fw_view_t *view, const fw_scene_draw_t *s, fw_frame_overlay_t *out)
{
   (void)s;
   atmosphere_resolution(game, view);
   if (shot() >= 3)
   {
      viewmodel(game->state, view, fw_game_alpha(game), out);
      check(out->first_person && out->parts.count, "missing first-person parts");
      if (frame == 144 || frame == 264)
      {
         const App *g = game->state;
         const Pose3 *body = NULL, *slide = NULL;
         for (unsigned i = 0; i < out->parts.count; ++i)
         {
            const fw_part_batch_t *b = out->parts.batches + i;
            if (b->part == g->model[GOLD_EAGLE])
               body = b->poses;
            if (b->part == g->model[GOLD_SLIDE])
               slide = b->poses;
         }
         check(body && slide, "Eagle parts");
         float travel = dot(sub(slide->origin, body->origin), unit(body->z));
         check(fabsf(travel - (frame == 144 ? .0396f : 0)) < .001f, "empty reload slide travel");
      }
   }
}

// Compare only the prize or slide region. Tiny channel rounding differences
// between ordinary and probe shaders are expected beyond the volume.
static void compare(const SDL_Surface *image)
{
   char path[4096];
   snprintf(path, sizeof path, "%s/%s-off.png", output, shots[shot()]);
   SDL_Surface *reference = SDL_LoadPNG(path);
   check(reference && reference->w == image->w && reference->h == image->h, "reference frame");
   SDL_Rect region = shot() < 2 ? (SDL_Rect){515, 281, 250, 158} :
                     shot() == 2 ? (SDL_Rect){405, 198, 473, 302} : (SDL_Rect){690, 422, 232, 192};
   unsigned changed = 0, samples = 0, brightness = 0;
   for (int y = region.y; y < region.y + region.h; y += 4)
      for (int x = region.x; x < region.x + region.w; x += 4)
      {
         Uint8 r, g, b;
         check(SDL_ReadSurfacePixel(reference, x, y, &r, &g, &b, NULL), "reference pixel");
         const Uint8 *p = (const Uint8 *)image->pixels + image->pitch * y + x * 4;
         changed += abs(r - p[0]) + abs(g - p[1]) + abs(b - p[2]) > 15;
         // Same patch on the slide in the three stationary first-person views.
         if (x >= 788 && x < 836 && y >= 500 && y < 540)
            brightness += p[0] + 2 * p[1] + p[2];
         ++samples;
      }
   SDL_DestroySurface(reference);
   printf("%s changed %.1f%% of samples\n", shots[shot()], 100. * changed / samples);
   check(shot() == 6 ? changed * 20 < samples : changed * 10 > samples,
         "unexpected probe influence at the prize or first-person weapon");
   static unsigned outside, cabin;
   if (shot() == 3)
      outside = brightness;
   if (shot() == 7)
      cabin = brightness;
   if (shot() == 8)
      check(outside > 2 * cabin && cabin > 2 * brightness, "gold does not follow cabin lighting and power");
}

static void capture(fw_renderer_t *renderer, fw_frame_info_t result, const fw_probe_info_t *info)
{
   char path[4096];
   snprintf(path, sizeof path, "%s/%s-%s.png", output, shots[shot()], off ? "off" : "on");
   check(result.width == 1280 && result.height == 720, "preview size");
   SDL_Surface *image = SDL_CreateSurface(result.width, result.height, SDL_PIXELFORMAT_RGBA32);
   check(image && fw_renderer_read_capture(renderer, result.width, result.height, image->pixels,
                                            result.width * result.height * 4) && SDL_SavePNG(image, path), "readback");
   if (!off)
      compare(image);
   SDL_DestroySurface(image);
   if (off || shot())
      return;
   unsigned side = info->probe.resolution;
   SDL_Surface *cube = SDL_CreateSurface(side, side, SDL_PIXELFORMAT_RGBA32);
   for (unsigned face = 0; face < 6; ++face)
   {
      snprintf(path, sizeof path, "%s/face-%u.png", output, face);
      check(cube && fw_renderer_read_probe_face(renderer, 0, face, cube->pixels, side * side * 4) &&
            SDL_SavePNG(cube, path), "cube readback");
   }
   SDL_DestroySurface(cube);
}

// Exercise F12 through the normal input stack after all image comparisons.
static void inspector(fw_game_t *game, fw_frame_info_t result)
{
   switch (COUNT(shots) * 30 - frame)
   {
      case 5:
         check(fw_game_tap_key(game, FW_KEY_F12), "open editor");
         break;
      case 4:
         check(fw_game_tap_key(game, (fw_game_key_t)SDL_SCANCODE_F8), "inspect geometry");
         check(fw_game_tap_key(game, FW_KEY_C) && fw_game_tap_key(game, FW_KEY_T), "preview and read faces");
         fw_renderer_capture_next(game->renderer, true);
         break;
      case 3:
      {
         char path[4096];
         snprintf(path, sizeof path, "%s/inspector.png", output);
         SDL_Surface *image = SDL_CreateSurface(result.width, result.height, SDL_PIXELFORMAT_RGBA32);
         check(image && fw_renderer_read_capture(game->renderer, result.width, result.height, image->pixels,
                                                  result.width * result.height * 4) && SDL_SavePNG(image, path),
               "inspector image");
         SDL_DestroySurface(image);
         check(!result.skinned_visible && !result.parts_visible && !result.visible_entity_count, "capture preview");
         check(fw_game_tap_key(game, (fw_game_key_t)SDL_SCANCODE_F8), "close inspector");
         break;
      }
      case 2:
         check(fw_game_tap_key(game, FW_KEY_F12), "close editor");
         break;
   }
}

static void measure(fw_game_t *game, fw_frame_info_t result)
{
   uint64_t now = SDL_GetTicksNS();
   if (!frame && full_hd)
      check(fw_window_set_mode(game->window, (fw_window_size_t){1920, 1080}, false), "resize offscreen target");
   if (frame >= WARM)
   {
      check(result.width == (full_hd ? 1920u : 1280u) && result.height == (full_hd ? 1080u : 720u) &&
                result.draws, "unexpected offscreen frame");
      // Generator steam can put all twelve volumes in view. The renderer
      // keeps the first eleven by design. Reject any other lost work.
      unsigned capacity = FW_MAX_VISIBLE_VOLUMES;
      unsigned drawn = result.volumes_visible < capacity ? result.volumes_visible : capacity;
      check(result.volumes_drawn == drawn && result.volumes_dropped == result.volumes_visible - drawn,
            "unexpected volume loss");
   }
   fw_render_asset_stats_t stats = fw_renderer_asset_stats(game->renderer);
   fw_probe_info_t info = {0};
   if (!off)
   {
      check(fw_renderer_probe_info(game->renderer, 0, &info), "probe unavailable");
      check(info.contributors[FW_GEOMETRY_RIGID] && info.contributors[FW_GEOMETRY_PART], "missing static scenery");
      fw_probe_info_t cabin;
      check(fw_renderer_probe_info(game->renderer, 1, &cabin), "missing cabin probe");
      check(info.bytes == 4194288 && cabin.bytes == 1048560 && stats.probe_bytes == info.bytes + cabin.bytes,
            "unexpected cube memory");
      check(cabin.faces == info.faces && (cabin.faces || (!cabin.upload_bytes && !cabin.draws)), "cabin cache");
      if (info.faces)
      {
         ++refreshes;
         if (!force)
            printf("Refresh %u at frame %u (%s), %u draws, %llu upload bytes, %llu scratch bytes\n",
                   refreshes, frame, info.reason, info.draws, (unsigned long long)info.upload_bytes,
                   (unsigned long long)info.scratch_bytes);
      }
      else
         check(!info.upload_bytes && !info.draws, "capture work on cache hit");
   }
   bool dirty = !frame || (output && frame == 240) || frame == WARM + TOTAL || frame == WARM + TOTAL + 2;
   check(stats.probe_faces == (!off && (force || dirty) ? 12 : 0), "unexpected capture count");
   if (output && shot() < COUNT(shots) && frame % 30 == 24)
      capture(game->renderer, result, &info);
   if (inspect)
      inspector(game, result);
   if (frame >= WARM && frame < WARM + TOTAL)
   {
      times[frame - WARM] = now - last;
      draws[frame - WARM] = result.draws;
      shadows[frame - WARM] = stats.shadow_draws;
   }
   last = now;
   ++frame;
   if (output && shot() < COUNT(shots) && frame % 30 == 24)
      fw_renderer_capture_next(game->renderer, false);
   if (frame == (output ? COUNT(shots) * 30 : TOTAL + WARM + 4))
   {
      if (!output)
         for (unsigned i = 0; i < TOTAL; ++i)
            printf("PROBE,%u,%llu,%u,%u\n", i, (unsigned long long)times[i], draws[i], shadows[i]);
      printf("PASS %u frames, %u refreshes, %u final draws, %u cached shadow faces\n",
             frame, refreshes, result.draws, stats.cached_faces);
      fw_game_exit(game, 0);
   }
}

int check_probes(fw_game_display_t *display, const fw_game_config_t *config, const fw_game_module_t *module, const void *launch)
{
   fw_game_module_t test = *module;
   fw_game_config_t options = *config;
   options.offscreen = true;
   options.fixed_frame = true;
   const char *mode = getenv("GREN_PROBES");
   off = mode && !strcmp(mode, "off");
   force = mode && !strcmp(mode, "force");
   output = getenv("GREN_PROBE_OUTPUT");
   const char *live_tools = getenv("GREN_PROBE_INSPECTOR");
   inspect = output && !off && live_tools && !strcmp(live_tools, "1");
   full_hd = !output && getenv("GREN_PROBE_1080");
   update = test.fixed_update;
   test.fixed_update = tick;
   test.camera = preview;
   test.build_scene = scene;
   test.overlay = hands;
   test.presented = measure;
   return fw_game_run_on_display(display, &options, &test, launch);
}
