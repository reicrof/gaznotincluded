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

static void verify_grid(App *g, bool powered)
{
   const PowerGrid *grid = &g->sim->grid;
   fw_placement_id_t lodge = {1};
   REQUIRE(grid->powered == powered);
   REQUIRE(fw_entity_find_authored(g->reg, lodge, g->lighting.rig.skyId).value == grid->sky.value);
   fw_environment_values_t sky;
   REQUIRE(fw_environment_get(g->reg, grid->sky, &sky));
   REQUIRE(sky.effective.ambient.x == (powered ? .132f : .018f) * g->lighting.map.ambient[powered]);
   for (int i = 0; i < LAMP_COUNT; ++i)
   {
      Id id = fw_entity_find_authored(g->reg, lodge, g->lighting.rig.lampIds[i]);
      fw_light_values_t light;
      REQUIRE(id.value == grid->lamps[i].value && fw_has_tag(g->reg, id, grid->tag));
      REQUIRE(fw_light_get(g->reg, id, &light));
      REQUIRE(light.effective.enabled == (powered || !g->lighting.map.lamps[i].grid));
   }
}

static void verify_match(App *g, Id drop, Id shot, Id area)
{
   Simulation *s = g->sim;
   REQUIRE(fw_entity_lookup(g->reg, s->pawn[0]).object == s->m.player);
   REQUIRE(fw_entity_lookup(g->reg, s->botId[0]).object == s->m.enemy);
   REQUIRE(fw_entity_lookup(g->reg, s->atv).object == &s->m.bike);
   REQUIRE(s->pool.drops[0].value == drop.value && fw_entity_lookup(g->reg, drop).object == s->m.loot);
   REQUIRE(s->pool.shots[0].value == shot.value && fw_entity_lookup(g->reg, shot).object == s->round);
   REQUIRE(s->pool.fields[0].value == area.value && fw_entity_lookup(g->reg, area).object == s->m.area);
   REQUIRE(attack_owner(g, drop, ENTITY_LOOT) == 0 && attack_owner(g, shot, ENTITY_SHOT) == 0);
   REQUIRE(attack_owner(g, area, ENTITY_AREA) == 0 && s->pool.live[0] == 1);
}

static void verify_furniture(App *g)
{
   fw_component_type_t type = fw_component_find(g->reg, "grenville.furniture");
   fw_tag_t tag = fw_tag_find(g->reg, "grenville.furniture");
   fw_placement_id_t lodge = {1};
   fw_query_t props = fw_entities_tagged_with(g->reg, lodge, tag, type);
   Id id;
   int count = 0;
   while (fw_query_next(&props, &id))
   {
      const LodgeProp *prop = fw_component_read(g->reg, id, type);
      REQUIRE(prop && prop->slot < PROPS);
      const Furniture *f = &g->sim->furn[prop->slot];
      REQUIRE(id.value == f->id.value && prop->kind == (unsigned)f->kind);
      REQUIRE(fw_entity_find_authored(g->reg, lodge, g->map->propIds[prop->slot]).value == id.value);
      ++count;
   }
   REQUIRE(count == PROPS);
}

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
         verify_furniture(g);
         // Rotate a match before capture. The same registry must be reusable.
         Id sky = s->grid.sky, oldPlayer = s->pawn[0], oldBot = s->botId[0], oldATV = s->atv;
         grid_set_stage(g, POWER_BREAKER);
         verify_grid(g, false);
         lobby(g);
         verify_grid(g, true);
         REQUIRE(g->sim->grid.sky.value == sky.value);
         REQUIRE(!fw_entity_find_authored(g->reg, (fw_placement_id_t){1}, g->map->propIds[0]).value);
         start(g);
         verify_furniture(g);
         REQUIRE(playing(g) && fw_entity_registry_available(g->reg) == ENTITY_CAPACITY - PROPS - ENEMIES - 2 - (LAMP_COUNT + 1));
         REQUIRE(!fw_entity_lookup(g->reg, oldPlayer).object && !fw_entity_lookup(g->reg, oldBot).object);
         REQUIRE(!fw_entity_lookup(g->reg, oldATV).object);
         REQUIRE(drop_item(g, equip(APPLE), v(4, .5, 2), ZERO, 0, false));
         REQUIRE(fire_round(g, (Round){.pos = {0, 1, 1}, .dir = {0, 1, 0}, .left = 1, .gun = PISTOL}));
         set_area(g, 0, (Field){.type = SMOKE, .pos = {5, .4, 2}, .time = 7, .serial = spawn_serial(g)});
         Id drop = s->pool.drops[0], shot = s->pool.shots[0], area = s->pool.fields[0];
         verify_match(g, drop, shot, area);
         s->m.ticks = 315;
         grid_set_stage(g, POWER_BREAKER);
         grid_set_stage(g, POWER_GENERATOR);
         REQUIRE(fw_game_quicksave(game));
         unsigned tick = s->now;
         set_round(g, 0, (Round){0});
         set_drop(g, 0, (Drop){0});
         set_area(g, 0, (Field){0});
         drain_removals(g);
         REQUIRE(!fw_entity_lookup(g->reg, shot).object && !fw_entity_lookup(g->reg, area).object);
         grid_set_stage(g, POWER_RESTORED);
         verify_grid(g, true);
         REQUIRE(fw_game_quickload(game));
         REQUIRE(g->sim->now == tick && g->sim->m.power == POWER_GENERATOR && g->sim->m.powerTick == 315);
         verify_grid(g, false);
         verify_match(g, drop, shot, area);
         fw_alloc_t *old = game->level;
         REQUIRE(fw_game_reallocate_world(game, fw_alloc_reserved(old)) && old != game->level);
         REQUIRE(g->sim == fw_world_root(game->level) && g->reg == game->entities);
         verify_furniture(g);
         verify_grid(g, false);
         verify_match(g, drop, shot, area);
         // Record the real automatic outage and play it through in a fresh process.
         g->sim->m.ticks = 290;
         grid_set_stage(g, POWER_MAINS);
         verify_grid(g, true);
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
         REQUIRE(s->m.powerTick == 300);
         verify_grid(g, false);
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
      {
         REQUIRE(r.state == FW_REPLAY_FINISHED && r.ticks > 25 && s->m.phase == WAVE);
         REQUIRE(s->m.power == POWER_BREAKER && s->m.powerTick == 300);
         REQUIRE(!s->pool.live[0] && !s->pool.shots[0].value);
         REQUIRE(attack_owner(g, s->pool.drops[0], ENTITY_LOOT) == 0);
         REQUIRE(attack_owner(g, s->pool.fields[0], ENTITY_AREA) == 0);
         verify_grid(g, false);
      }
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
