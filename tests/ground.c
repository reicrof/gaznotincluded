#include <SDL3/SDL.h>
#include "grenville.h"

// Same fixed simulation and camera in each pass. Populate the real ring with
// reproducible curved tread and shoe samples so lighting comparisons line up.
static void (*advance)(fw_game_t *, bool);
static unsigned frames, uploads, updates, restored, rebuilding, initialTiles;
static Uint64 firstUpdate, longestUpdate;
static bool seek, capturing;
static Uint64 startTime, previousTime, samples[90];
static fw_surface_history_t busy;
enum { START_TICK = 4096 }; // Keep even the oldest contact within the 90-second recovery window.
static const char *mode;
#define CHECK(e)                                                           \
   do                                                                      \
   {                                                                       \
      if (!(e))                                                            \
      {                                                                    \
         fprintf(stderr, "Ground check failed at %d: %s\n", __LINE__, #e); \
         exit(1);                                                          \
      }                                                                    \
   } while (0)

static void track_sample(fw_game_t *game, bool paused)
{
   advance(game, paused);
   App *g = game->state;
   Simulation *s = g->sim;
   if (s->now != 6)
      return;
   CHECK(g->level->lodge.cover.preset == FW_SURFACE_SNOW && g->level->lodge.cover.material.thickness == .08f);
   CHECK(g->level->lodge.cover.half_opening.x == 20 && g->level->lodge.cover.half_opening.z == 17);
   if (!strcmp(mode, "walk"))
   {
      // Enter the scene once, then use real action input and the physics
      // worker. No test stamps are injected in this pass.
      g->thirdPerson = true;
      self(g)->pos = v(4,.818f,30.2f);
      CHECK(fw_entity_teleport(g->reg, s->pawn[g->input.me], self(g)->pos, &ZERO));
      CHECK(fw_game_press(game, MOVE_AHEAD));
      return;
   }
   if (!strcmp(mode, "mud") || !strcmp(mode, "sand"))
   {
      bool mud = !strcmp(mode, "mud");
      fw_surface_patch_t patch = g->level->lodge.cover;
      patch.preset = mud ? FW_SURFACE_MUD : FW_SURFACE_SAND;
      patch.material = mud ? fw_surface_mud() : fw_surface_sand();
      ground_configure(&g->level->lodge, &patch);
   }
   if (!strcmp(mode, "deep"))
      g->level->lodge.cover.material.thickness = .21f;
   fw_surface_layer_t l = ground_layer(g->level);
   fw_surface_history_t *h = &g->level->tracks.marks;
   bool cluster = !strncmp(mode, "cluster", 7);
   if (!strncmp(mode, "busy", 4) || cluster)
   {
      // Full ring with staggered ages, like a long co-op game. Keep the
      // synthetic clock in the draw fixture, away from game/replay time.
      for (unsigned i = 0; i < FW_SURFACE_MARKS; i++)
      {
         l.tick = (i * START_TICK) / FW_SURFACE_MARKS;
         if (cluster)
         {
            // Concentrate a full journal on a patch of roughly two metres.
            V p = v(3.15f + .001f*((i*31)%2380), l.center.y, 24.4f + .001f*((i*113)%2160));
            if (i%2)
               CHECK(fw_surface_stamp(&busy, &l, SOLE, p, i*.3f, .9f));
            else
               CHECK(fw_surface_stroke(&busy, &l, TREAD, p, add(p,v(0,0,-.2f)), 0, .75f, .26f));
            continue;
         }
         float x = (int)((i * 397) % 850) * .1f - 42.5f;
         float z = 18.f + (i * 191 % 245) * .1f;
         V p = v(x,l.center.y, (i % 2 ? 1 : -1) * z);
         CHECK(fw_surface_stamp(&busy, &l, i%4, p, i * .59f, .92f));
      }
   }
   for (int i = 0; i < 25; i++)
   {
      float side = i % 2 ? -1 : 1, z = 30 - i * .61f;
      V p = v(3.58f + .128f * side + .36f * sinf(z * .64f), l.center.y, z);
      if (fw_surface_contains(&l, p))
         CHECK(fw_surface_stamp(h, &l, SOLE, p, side * .125f - .23f * cosf(z * .64f), .92f));
   }
   for (int side = -1; side <= 1; side += 2)
   {
      V previous = ZERO;
      for (int i = 0; i < 60; i++)
      {
         float z = 31 - i * .2f;
         V p = v(5.28f + .554f * side - .065f * (z - 27) * (z - 27), l.center.y, z);
         if (i)
            CHECK(fw_surface_stroke(h, &l, TREAD, previous, p, atan2f(p.x - previous.x, .2f), .87f, i * .2f / .112f));
         previous = p;
      }
   }
}

static fw_camera_t angle(const fw_game_t *game, float alpha)
{
   (void)game;
   (void)alpha;
   if (!strcmp(mode, "walk"))
      return (fw_camera_t){.eye = {4.47f,1.02f,31.6f}, .yaw = -.08f, .pitch = -.22f, .vertical_fov = .99f};
   if (!strcmp(mode, "low"))
      return (fw_camera_t){.eye = {3.18f,.47f,28.47f}, .yaw = .265f, .pitch = -.245f, .vertical_fov = .92f};
   if (seek || !strncmp(mode, "wide", 4) || !strncmp(mode, "cluster", 7))
      return (fw_camera_t){.eye = {4, 1.44, 29}, .pitch = -.31f, .vertical_fov = 1.09f};
   return (fw_camera_t){.eye = {4, 1.18, 29}, .pitch = -.672f, .vertical_fov = 1.03f};
}

static void ground_scene(const fw_scene_context_t *ctx, fw_scene_draw_t *scene)
{
   draw(ctx, scene);
   if (strstr(mode, "bare"))
      scene->layer_count = 0;
   else if (frames > 8)
   {
      CHECK(scene->layer_count == 1);
      if (busy.serial)
      {
         fw_surface_layer_t *layer = fw_alloc_push_struct(ctx->frame, fw_surface_layer_t);
         *layer = scene->layers[0];
         layer->history = &busy;
         // Seek backwards while the first rebuild is still running, then
         // hold the clock still. Rendering must converge without a game tick.
         layer->tick = seek ? START_TICK + (frames < 11 ? 1000 : 0) : START_TICK + frames;
         if (!strcmp(mode, "clusterdrive"))
         {
            // Force eviction and changing wheel grooves on every frame.
            for (int i = 0; i < 4; i++)
            {
               V p = v(3.75f + (i%2)*.94f, layer->center.y, 41.5f - .2f*frames + 1.5f*(i/2));
               if (p.z < 18)
                  p.z += 30;
               CHECK(fw_surface_stroke(&busy, layer, TREAD, p, add(p,v(0,0,-.2f)), 0, .83f, 1.785714f*frames));
            }
         }
         scene->layers = layer;
      }
   }
}

static int compare_time(const void *a, const void *b)
{
   Uint64 x = *(const Uint64 *)a, y = *(const Uint64 *)b;
   return (x > y) - (x < y);
}

// Deliver an actual walking contact on a guest's independent particle clock.
// Redundant packets and old repairs must never kick up the snow a second time.
static void guest_footstep(fw_game_t *game, const fw_surface_mark_t *boot)
{
   const App *live = game->state;
   App *guest = test_app(game->frame);
   CHECK(guest && boot && boot->brush == SOLE);
   fw_game_t local = {.level = fw_world_create(1u << 20)};
   CHECK(local.level);
   uint64_t *clock = fw_world_new(local.level, uint64_t);
   CHECK(clock && fw_particles_create(local.level, (fw_particle_limits_t){0}, clock));
   guest->game = &local;
   guest->guest = true;
   guest->level->lodge = live->level->lodge;
   guest->sim->m.phase = WAVE;
   guest->sim->m.ticks = boot->tick;
   fw_surface_history_t *h = &guest->level->tracks.marks;
   CHECK(fw_surface_merge(h, 2, boot, 1, PRINT_TYPES));
   ground_spray(guest);
   unsigned count = fw_particles_count(local.level);
   CHECK(count > 4 && count < 20);
   CHECK(fw_surface_merge(h, 2, boot, 1, PRINT_TYPES));
   CHECK(fw_surface_merge(h, 1, boot, 1, PRINT_TYPES));
   ground_spray(guest);
   CHECK(fw_particles_count(local.level) == count);
   guest->sim->m.ticks += FW_TICK_RATE;
   CHECK(fw_surface_merge(h, 3, boot, 1, PRINT_TYPES));
   ground_spray(guest);
   CHECK(fw_particles_count(local.level) == count);
   printf("Guest received %u particles from one boot, none from duplicate or old marks\n", count);
   fw_alloc_release(local.level);
}

static void finish(fw_game_t *game, fw_frame_info_t info)
{
   if (busy.serial && frames >= (seek ? 11u : 9u))
   {
      if (!restored)
      {
         if (!rebuilding)
            firstUpdate = info.layer_update_ns;
         if (longestUpdate < info.layer_update_ns)
            longestUpdate = info.layer_update_ns;
         ++rebuilding;
         if (!info.layer_pending)
         {
            restored = frames;
            printf("Rebuilt %s in %u frames, first surface update %.3f ms, peak %.3f ms\n",
                   mode, rebuilding, firstUpdate / 1.e6, longestUpdate / 1.e6);
         }
      }
      else if (seek)
         CHECK(!info.layer_pending && !info.layer_tiles);
   }
   if (frames < 30)
      initialTiles += info.layer_tiles;
   if (++frames == 30)
      previousTime = startTime = SDL_GetTicksNS();
   if (frames > 30 && frames <= 120)
   {
      Uint64 now = SDL_GetTicksNS();
      samples[frames-31] = now-previousTime;
      previousTime = now;
      uploads += info.layer_bytes;
      updates += info.layer_tiles;
   }
   if (frames == 120)
   {
      if (!strcmp(mode, "walk"))
      {
         App *g = game->state;
         const fw_surface_history_t *h = &g->level->tracks.marks;
         unsigned soles = 0;
         const fw_surface_mark_t *boot = NULL;
         for (unsigned i = 0; i < h->serial && i < FW_SURFACE_MARKS; ++i)
            if (h->marks[i].brush == SOLE)
            {
               boot = h->marks + i;
               ++soles;
            }
         guest_footstep(game, boot);
         printf("Worker walk ended at z %.2f with %u boot contacts\n", self(g)->pos.z, soles);
         CHECK(soles >= 7 && self(g)->pos.z < 26);
      }
      if (!strcmp(mode, "clusterdrive"))
         CHECK(busy.serial > FW_SURFACE_MARKS && updates >= 90);
      else if (seek || !strcmp(mode, "busy") || !strcmp(mode, "cluster"))
         CHECK(busy.serial == FW_SURFACE_MARKS);
      qsort(samples, 90, sizeof *samples, compare_time);
      CHECK(uploads == updates * 16384);
      if (!strcmp(mode, "mud"))
         CHECK(initialTiles && !updates); // The preset keeps impressions until eviction.
      else
         CHECK(strstr(mode, "bare") ? !updates : seek || updates);
      printf(
          "Ground %s %ux%u: %.2f ms/frame, median %.2f, p95 %.2f over 90 frames, %u tile uploads (%u bytes)\n",
          mode,
          info.width,
          info.height,
          (previousTime - startTime) / 90.e6,
          samples[45] / 1.e6, samples[85] / 1.e6,
          updates,
          uploads);
   }
   // Always measure the same 90 frames. Only delay capture if a slow
   // debug build still needs to settle and present one quiet frame.
   if (frames < 120)
      return;
   if (seek && (!restored || frames <= restored + 1))
   {
      CHECK(frames < 1024);
      return;
   }
   if (!capturing)
   {
      fw_renderer_capture_next(game->renderer, true);
      capturing = true;
   }
   else
   {
      SDL_Surface *image = SDL_CreateSurface(info.width, info.height, SDL_PIXELFORMAT_RGBA32);
      CHECK(
          image && fw_renderer_read_capture(
                       game->renderer, info.width, info.height, image->pixels, info.width * info.height * 4));
      CHECK(SDL_SavePNG(image, getenv("GREN_GROUND_CAPTURE")));
      SDL_DestroySurface(image);
      fw_game_exit(game, 0);
   }
}

void ground_test_setup(fw_game_module_t *test)
{
   mode = getenv("GREN_GROUND_TEST");
   CHECK(mode);
   seek = strstr(mode, "seek") != NULL;
   advance = test->fixed_update;
   test->fixed_update = track_sample;
   test->camera = angle;
   test->overlay = NULL;
   test->build_scene = ground_scene;
   test->presented = finish;
}
