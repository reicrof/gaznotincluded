#include "grenville.h"
#include <fieldwork/features.h>
#if FW_HAS_COLLABORATION
#include <fieldwork/collaboration.h>
#include <SDL3/SDL_timer.h>
#include <inttypes.h>

// Only the offscreen integration driver consumes these commands.
static bool (*initialize)(fw_game_t *);
static void (*frame)(fw_game_t *, fw_frame_info_t);
static void (*update)(fw_game_t *, bool);

static bool hold_load, wrong_map;
static void check_motion(fw_game_t *game, bool paused)
{
   App *g = game->state;
   // Make one client slow or incompatible only at the guest admission check.
   int assets = g->charactersReady;
   if (hold_load)
      g->charactersReady = 0;
   if (wrong_map)
      g->mapRevision ^= 1;
   update(game, paused);
   if (wrong_map)
      g->mapRevision ^= 1;
   g->charactersReady = assets;
   const Simulation *s = g->sim;
   static unsigned pending, cancelled;
   if (loading(g))
   {
      if (s->m.ticks || s->m.clock != 3600 || playing(g) || g->input.menu == GAME)
      {
         fprintf(stderr, "Round advanced while waiting for a guest\n");
         fw_game_exit(game, 3);
      }
      if (g->input.flow.load.required == 6 && g->input.flow.load.loaded == 2 && pending != s->m.run)
      {
         pending = s->m.run;
         printf("LOADING %u waiting for slot 2\n", pending);
      }
   }
   if (g->connected && s->m.phase == LOBBY && s->m.loadFailure && cancelled != s->m.run)
   {
      cancelled = s->m.run;
      printf("CANCELLED %u\n", cancelled);
   }
   if (!getenv("FW_SHARED_F12") || paused || !g->connected || !playing(g) || s->m.run != 1 || s->m.ticks < 30)
      return;
   static int ticks, samples, between;
   static V origin;
   static float last;
   V eye = camera(game, .5f).eye;
   if (!ticks++)
      origin = eye;
   if (s->m.count != 2 || s->m.player[0].joined || len(sub(origin, eye)) > .0001f)
   {
      fprintf(stderr, "Unexpected roster or stationary drift %.6f at tick %d\n", len(sub(origin, eye)), ticks);
      fw_game_exit(game, 3);
      return;
   }
   if (g->input.me == 1 && ((ticks == 5 && !fw_game_tap(game, FIRE_GUN)) ||
                      (ticks == 30 && !fw_game_tap(game, RELOAD_GUN))))
      fw_game_exit(game, 3);
   const Player *raw = &s->m.player[1];
   if (raw->load > 0)
   {
      float load = display_player(g, 1, .5f).load;
      if (samples && load > last + .00001f)
      {
         fprintf(stderr, "Reload went backwards from %.5f to %.5f\n", last, load);
         fw_game_exit(game, 3);
      }
      between += samples && load < last && load != raw->load;
      last = load;
      ++samples;
   }
   else if (samples && between >= 10)
   {
      printf("STEADY player %d reload %d interpolated ticks\n", g->input.me, between);
      between = 0;
   }
}

static bool moving_lamp;

static void poll_key(fw_game_t *game)
{
   char command[1024];
   snprintf(command, sizeof command, "%s/key", getenv("GREN_SHARED_TEST"));
   FILE *f = fopen(command, "rb");
   if (!f)
      return;
   int key = fgetc(f);
   fclose(f);
   remove(command);
   if (key == 'q')
      fw_game_exit(game, 0);
   else if (key == 'h')
      hold_load = !hold_load;
   else if (key == 'x')
      wrong_map = !wrong_map;
   else if (key == 'v')
   {
      if (!fw_game_click(game, 162, 17))
         fw_game_exit(game, 2);
   }
   else if (key == 'm')
   {
      // The live lamp has the same display name. Restrict the hierarchy
      // to authored markers so the edit goes to the shared map.
      if (!fw_game_click(game, 86, 103) ||
          !fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_KEY_F, .ctrl = true}) ||
          !fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = "Hall north light"}) ||
          !fw_game_tap_key(game, FW_KEY_RETURN))
         fw_game_exit(game, 2);
   }
   else if (key == 'n')
   {
      // Second row in the 1280x720 test view. Leave the group at the origin.
      moving_lamp = true;
      if (!fw_game_click(game, 120, 148) || !fw_game_tap_key(game, FW_KEY_RIGHT))
         fw_game_exit(game, 2);
   }
   else if (!fw_game_tap_key(game, key == 'p' ? FW_KEY_P : key == 's' ? FW_KEY_S :
                              key == 'u' ? FW_KEY_R :
                              key == 'c' ? FW_KEY_ESCAPE : key == 'r' ? FW_KEY_RETURN : FW_KEY_F12))
      fw_game_exit(game, 2);
}

static void test_view(const fw_scene_context_t *ctx, fw_scene_draw_t *scene)
{
   const App *g = ctx->state;
   static fw_editor_mode_t previous;
   if (ctx->editor_mode != previous)
   {
      previous = ctx->editor_mode;
      printf("VIEW %d run %u map %016" PRIx64 "\n", previous, g->sim->m.run, g->mapRevision);
   }
   if (ctx->editor_mode == FW_EDITOR_MAP)
      draw_map(ctx, scene);
   else
      draw(ctx, scene);
}

static void editing(fw_game_t *game, bool restarted)
{
   maintain_session(game, restarted);
   static bool active;
   fw_shared_editor_status_t status = fw_game_editor_status(game);
   if (status.editing && !active)
      puts("EDITING");
   active = status.editing;
   if (restarted)
      return;
   if (moving_lamp && status.revision)
   {
      moving_lamp = false;
      puts("DRAFT UPDATED");
   }
   poll_key(game);
}

static bool init(fw_game_t *game)
{
   if (!initialize(game))
      return false;
   fw_game_set_editor_maintenance(game, editing);
   return true;
}

static void playing_frame(fw_game_t *game, fw_frame_info_t info)
{
   frame(game, info);
   App *g = game->state;
   const Simulation *s = g->sim;
   static unsigned last = UINT32_MAX;
   static bool ready;
   if (!ready && g->connected && s->m.phase == LOBBY && self(g)->ready)
   {
      ready = true;
      printf("READY player %d\n", g->input.me);
   }
   if (g->connected && s->now > 1 && g->mp.lastFrame && last != s->m.run &&
       (!s->m.run || (playing(g) && s->pawn[g->input.me].value && g->input.menu == GAME)))
   {
      last = s->m.run;
      printf("PLAY %u player %d frame %" PRIu64 " lamp %.2f table %.2f map %016" PRIx64 "\n",
              last, g->input.me, g->mp.lastFrame, g->lighting.map.lamps[0].position.x,
              g->level->furn[5].pos.x, g->mapRevision);
   }
   poll_key(game);
   SDL_Delay(5);
}

void shared_test_setup(fw_game_module_t *module)
{
   initialize = module->init;
   frame = module->presented;
   update = module->fixed_update;
   module->fixed_update = check_motion;
   module->init = init;
   module->presented = playing_frame;
   module->build_scene = module->editor_build_map = test_view;
}

#else
void shared_test_setup(fw_game_module_t *module)
{
   (void)module;
   fprintf(stderr, "Shared F12 requires a collaboration build.\n");
   exit(1);
}
#endif
