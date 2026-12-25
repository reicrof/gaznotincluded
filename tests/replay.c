// Exercise the actual console parser, worker physics, world restoration and
// fatal signal handler in a disposable offscreen process.
#include "grenville.h"
#include <SDL3/SDL.h>
#include <signal.h>

#define REQUIRE(c)                                                   \
   do                                                                \
   {                                                                 \
      if (!(c))                                                      \
      {                                                              \
         fprintf(stderr, "Replay test line %d: %s\n", __LINE__, #c); \
         exit(1);                                                    \
      }                                                              \
   } while (0)

static const char *mode;
static int frame, transitions;
static void (*update_game)(fw_game_t *, bool);
static void (*present_game)(fw_game_t *, fw_frame_info_t);

static void key(SDL_Scancode code, bool down)
{
   SDL_Event e = {.key = {.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP, .scancode = code, .down = down}};
   REQUIRE(SDL_PushEvent(&e));
}

static void tap(SDL_Scancode code)
{
   key(code, true);
   key(code, false);
}

static void command(const char *line)
{
   tap(SDL_SCANCODE_GRAVE);
   SDL_Event text = {.text = {.type = SDL_EVENT_TEXT_INPUT, .text = line}};
   REQUIRE(SDL_PushEvent(&text));
   tap(SDL_SCANCODE_RETURN);
}

static void click_at(float x, float y)
{
   SDL_Event e = {
       .button = {.type = SDL_EVENT_MOUSE_BUTTON_DOWN, .button = SDL_BUTTON_LEFT, .down = true, .x = x, .y = y}};
   REQUIRE(SDL_PushEvent(&e));
   e.type = SDL_EVENT_MOUSE_BUTTON_UP;
   e.button.down = false;
   REQUIRE(SDL_PushEvent(&e));
}

static void update(fw_game_t *game, bool paused)
{
   // The number of menu ticks depends on worker completion. Interrupt the
   // same gameplay tick regardless of when the queued start was published.
   App *g = game->state;
   if (!strcmp(mode, "crash") && playing(g) && g->sim->m.ticks == 12)
      raise(SIGABRT);
   update_game(game, paused);
}

static void presented(fw_game_t *game, fw_frame_info_t info)
{
   App *g = game->state;
   int before = g->charactersReady;
   if (!frame && g->opts.offline && !g->opts.solo)
      REQUIRE(!before && !g->charactersQueued && info.draws && !info.skinned_visible);
   present_game(game, info);
   REQUIRE(g->charactersReady - before <= 1);
   REQUIRE(g->charactersQueued - g->charactersReady <= 3);
   Simulation *s = g->sim;
   fw_game_replay_info_t r = fw_game_replay_info(game);
   REQUIRE(++frame < 1200);
   if (!strcmp(mode, "switch"))
   {
      // Open the join screen without connecting, then return to a new
      // local session on the same display and start solo from the menu.
      if (frame == 4)
      {
         if (transitions == 1)
         {
            REQUIRE(g->opts.offline && s->menu == HOME);
            tap(SDL_SCANCODE_DOWN);
            tap(SDL_SCANCODE_DOWN);
            tap(SDL_SCANCODE_RETURN);
         }
         else if (transitions == 2)
         {
            REQUIRE(!g->opts.offline && g->opts.joinMenu && s->menu == JOIN);
            tap(SDL_SCANCODE_ESCAPE);
         }
         else
         {
            REQUIRE(transitions == 3 && g->opts.offline && s->menu == HOME);
            tap(SDL_SCANCODE_RETURN);
         }
      }
      if (frame == 5)
      {
         REQUIRE(s->menu == ROOM);
         tap(SDL_SCANCODE_RETURN);
      }
      if (frame == 6)
      {
         REQUIRE(g->startWhenReady && !playing(g));
         tap(SDL_SCANCODE_ESCAPE);
      }
      if (frame == 7)
      {
         REQUIRE(s->menu == HOME && !g->startWhenReady);
         tap(SDL_SCANCODE_RETURN);
      }
      if (frame == 8)
         click_at(900, 300);
      if (frame == 10)
      {
         REQUIRE(s->menu == WARDROBE && g->charactersReady < CHARACTER_COUNT);
         tap(SDL_SCANCODE_ESCAPE);
      }
      if (frame == 11)
      {
         REQUIRE(s->menu == ROOM);
         tap(SDL_SCANCODE_RETURN);
      }
      if (playing(g))
      {
         REQUIRE(s->menu == GAME && g->charactersReady == CHARACTER_COUNT && !g->startWhenReady);
         fw_game_exit(game, 0);
      }
      return;
   }
   if (!strcmp(mode, "crash"))
   {
      REQUIRE(r.state == FW_REPLAY_RECORDING && r.memory_limit);
      if (frame == 2 || frame == 5)
         tap(SDL_SCANCODE_RETURN);
      if (playing(g) && s->m.ticks == 3)
      {
         REQUIRE(s->menu == GAME && g->charactersReady == CHARACTER_COUNT);
         click_at(640, 345);
      }
      return;
   }
   if (frame == 7)
   {
      if (!strcmp(mode, "record"))
      {
         REQUIRE(playing(g));
         // Match objects retire, while authored control and light IDs survive.
         unsigned available = fw_entity_registry_available(g->reg);
         Id oldPawn = s->pawn[0], button = s->controls[WAVE_BUTTON], sky = s->sky;
         lobby(g);
         start(g);
         REQUIRE(playing(g) && fw_entity_registry_available(g->reg) == available);
         REQUIRE(!fw_entity_lookup(g->reg, oldPawn).object && fw_entity_lookup(g->reg, s->pawn[0]).object == self(g));
         REQUIRE(lodge_point(g, button)->slot == WAVE_BUTTON && fw_has_tag(g->reg, sky, s->grid));
         REQUIRE(fw_game_quicksave(game));
         unsigned tick = s->now;
         set_power(&s->m, 1);
         REQUIRE(lighting_sync(g) && !s->powered);
         REQUIRE(fw_game_quickload(game));
         REQUIRE(g->sim->now == tick && !g->sim->m.power);
         fw_alloc_t *old = game->level;
         REQUIRE(fw_game_reallocate_world(game, fw_alloc_reserved(old)) && old != game->level);
         REQUIRE(g->sim == fw_world_root(game->level) && g->reg == game->entities);
         REQUIRE(g->sim->powered && g->sim->sky.value == sky.value && lodge_point(g, button)->slot == WAVE_BUTTON);
         REQUIRE(fw_entity_lookup(g->reg, g->sim->pawn[0]).object == self(g));
         begin_wave(g);
         command("replay record");
      }
      else
         command(!strcmp(mode, "recover") ? "replay crash" : "replay play");
      return;
   }
   if (frame < 8)
      return;
   if (!strcmp(mode, "reject"))
   {
      REQUIRE(r.state == FW_REPLAY_ERROR && s->m.phase == PREP && playing(g));
      fw_game_exit(game, 0);
      return;
   }
   REQUIRE(r.state != FW_REPLAY_ERROR && r.state != FW_REPLAY_DESYNC);
   if (!strcmp(mode, "record"))
   {
      if (frame < 46)
         REQUIRE(r.state == FW_REPLAY_RECORDING);
      if (frame == 10)
         key(SDL_SCANCODE_W, true);
      if (frame == 12)
         click_at(640, 345);
      if (frame == 16)
         key(SDL_SCANCODE_W, false);
      if (frame == 18)
         tap(SDL_SCANCODE_ESCAPE);
      if (frame == 21)
      {
         REQUIRE(s->menu == PAUSE);
         click_at(640, 345);
      }
      if (frame == 24)
      {
         REQUIRE(s->menu == GAME);
         tap(SDL_SCANCODE_R);
      }
      if (frame == 45)
         command("replay stop");
      if (frame == 47)
      {
         REQUIRE(r.state == FW_REPLAY_IDLE && r.ticks > 25 && self(g)->shots == 1);
         fw_game_exit(game, 0);
      }
      return;
   }
   if (r.state == FW_REPLAY_FINISHED || r.state == FW_REPLAY_RETRIED)
   {
      REQUIRE(playing(g) && s->menu == GAME && self(g)->shots == 1);
      if (!strcmp(mode, "recover"))
         REQUIRE(r.state == FW_REPLAY_RETRIED && r.ticks == s->now && s->m.ticks == 13);
      else
         REQUIRE(r.state == FW_REPLAY_FINISHED && r.ticks > 25 && s->m.phase == WAVE);
      fw_game_exit(game, 0);
   }
}

void replay_test_setup(fw_game_module_t *module, const char *scenario)
{
   transitions++;
   frame = 0;
   mode = scenario;
   update_game = module->fixed_update;
   present_game = module->presented;
   module->fixed_update = update;
   module->presented = presented;
}
