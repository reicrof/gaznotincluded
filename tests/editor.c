// Only the test executable installs this presented callback. Route synthetic
// input through SDL and inspect what the game actually hands to the renderer.
#include <fieldwork/game_internal.h>
#include <fieldwork/editor_internal.h>
#include "grenville.h"

#define REQUIRE(cond)                                                   \
   do                                                                   \
   {                                                                    \
      if (!(cond))                                                      \
      {                                                                 \
         fprintf(stderr, "Editor test line %d: %s\n", __LINE__, #cond); \
         exit(1);                                                       \
      }                                                                 \
   } while (0)
static const char *mode;
static int step;
static unsigned tick, actors;
static float ambient, density, intensity;

static void preview_editor(fw_game_t *game);
static void scene(const fw_scene_context_t *ctx, fw_scene_draw_t *scene)
{
   draw(ctx, scene);
   actors = 0;
   for (unsigned i = 0; i < scene->model_batch_count; i++)
   {
      const fw_model_batch_t *batch = &scene->models[i];
      REQUIRE(batch->pick_skin && batch->solved);
      for (unsigned j = 0; j < batch->count; j++)
         REQUIRE(batch->solved[j]);
      actors += batch->count;
   }
   // Offline F12 suspends the game's presented callback. Dispatch controls
   // between builds so the editor has one full frame to apply each click.
   const App *g = ctx->state;
   if (g->opts.characters && game_runtime(g->game)->editor.open && ++tick % 2 == 0)
      preview_editor(g->game);
   ambient = scene->environment->ambient.x;
   density = scene->environment->fog_strength;
   intensity = scene->light_count > 1 ? scene->lights[1].intensity : 0;
}

static void key(SDL_Scancode code, SDL_Keymod mod)
{
   SDL_Event ev = {.key = {.type = SDL_EVENT_KEY_DOWN, .down = true, .scancode = code, .mod = mod}};
   REQUIRE(SDL_PushEvent(&ev));
   ev.type = SDL_EVENT_KEY_UP;
   ev.key.down = false;
   REQUIRE(SDL_PushEvent(&ev));
}

static void click(const LevelEditor *e, float x, float y)
{
   SDL_Event ev = {
       .button = {
           .type = SDL_EVENT_MOUSE_BUTTON_DOWN,
           .button = SDL_BUTTON_LEFT,
           .down = true,
           .x = (e->ui.width - 288 + x) * e->ui.scale,
           .y = y * e->ui.scale}};
   REQUIRE(SDL_PushEvent(&ev));
   ev.type = SDL_EVENT_MOUSE_BUTTON_UP;
   ev.button.down = false;
   REQUIRE(SDL_PushEvent(&ev));
}

static void preview_editor(fw_game_t *game)
{
   App *g = game->state;
   LevelEditor *e = game_runtime(game)->editor.workspace;
   switch (step++ - ACTORS)
   {
      case 1:
         REQUIRE(e && game_runtime(game)->editor.open);
         click(e, 52 - (e->live_ids ? 162 : 0), e->ui.height - 14);
         break;
      case 2:
         REQUIRE(e->extra.open && g->preview.active);
         click(e, 288 - e->ui.width + 205, 16);
         break;
      case 3:
         REQUIRE(g->preview.clip == 1);
         click(e, 288 - e->ui.width + 505, 16);
         break;
      case 4:
         REQUIRE(g->preview.playing);
         click(e, 140, 55);
         break;
      case 5:
         REQUIRE(g->inspected == 1);
         click(e, 205, 110);
         break;
      case 6:
         REQUIRE(g->previewAngle > 0);
         click(e, 140, 140);
         break;
      case 7:
         REQUIRE(g->previewAngle == 0);
         break;
      case 12:
         REQUIRE(g->preview.time > 0);
         key(SDL_SCANCODE_F12, 0);
         break;
   }
}

static void presented(fw_game_t *game, fw_frame_info_t info)
{
   (void)info;
   App *g = game->state;
   Lighting *l = &g->lighting;
   LevelEditor *e = game_runtime(game)->editor.workspace;
   if (g->now < 8)
      return;
   if (g->opts.style)
   {
      unsigned expected = g->opts.style == 9 ? 2 : 3;
      REQUIRE(actors == expected && info.skin_pose_bytes && info.skinned_visible);
      printf("Rendered %u solved characters in preview %d\n", actors, g->opts.style);
      fw_game_exit(game, 0);
      return;
   }
   if (g->opts.characters)
   {
      REQUIRE(actors == 1 && info.skin_pose_bytes && info.skinned_visible);
      if (step < ACTORS)
      {
         REQUIRE(g->inspected == step);
         key(SDL_SCANCODE_D, 0);
         step++;
         return;
      }
      switch (step++ - ACTORS)
      {
         case 0:
            REQUIRE(g->inspected == 0);
            key(SDL_SCANCODE_F12, 0);
            break;
         case 13:
            REQUIRE(!g->preview.active && !game_runtime(game)->editor.open);
            puts("Eleven rigs, F12 animation selection, playback and model switching passed");
            fw_game_exit(game, 0);
            break;
      }
      return;
   }
   if (!strcmp(mode, "fresh") || !strcmp(mode, "upgrade"))
   {
      REQUIRE(!l->source[0] && l->revision == 2 && l->hasLocal == !strcmp(mode, "upgrade"));
      REQUIRE(l->map.ambient[1] == 3 && !memcmp(&l->saved, &l->map, sizeof l->map));
      REQUIRE(l->saved.lamps[1].position.y == 7.5f && l->saved.lamps[0].position.x < -20);
      REQUIRE(ambient == .132f * 3 && density == .89f * .5f && intensity > 3);
      REQUIRE(!lighting_save_map(l));
      puts("Shipped map lighting reached gameplay");
      fw_game_exit(game, 0);
      return;
   }
   // Never run save actions on a developer's actual map.
   char expected[4096];
   snprintf(expected, sizeof expected, "%s/build/map-source/grenville.lighting", getenv("GREN_EDITOR_ROOT"));
   REQUIRE(!strcmp(expected, l->source));
   if (!strcmp(mode, "publish"))
   {
      switch (step++)
      {
         case 0:
            REQUIRE(l->hasLocal && l->local.moon == 2 && l->saved.moon == 1);
            key(SDL_SCANCODE_F12, 0);
            break;
         case 1:
            REQUIRE(l->open && e);
            click(e, 215, e->ui.height - 89);  // Load a legacy personal save.
            click(e, 186.25f, 215);            // Set powered brightness to 3.
            click(e, 242, 106);                // Preview blackout while publishing.
            click(e, 210, e->ui.height - 54);
            break;
         case 2:
            REQUIRE(l->revision == 2 && l->saved.ambient[1] == 3 && l->map.moon == 2);
            REQUIRE(!lighting_powered(g) && g->m.power == 0);
            click(e, 157.5f, 315);
            click(e, 100, 215);
            click(e, 40, e->ui.height - 89);  // Defaults restores the published map.
            key(SDL_SCANCODE_F12, 0);
            break;
         case 3:
            REQUIRE(!l->open && l->draft.ambient[1] == 3 && ambient == .132f * 3);
            puts("Imported the old local save and published the edited map");
            fw_game_exit(game, 0);
            break;
      }
      return;
   }
   if (!strcmp(mode, "invalid"))
   {
      REQUIRE(l->status && !memcmp(&l->saved, &lighting_defaults, sizeof l->saved));
      puts("Invalid lighting file rejected");
      fw_game_exit(game, 0);
      return;
   }
   if (!strcmp(mode, "restart"))
   {
      REQUIRE(l->saved.moon == 2 && l->saved.ambient[1] == 2 && l->saved.ambient[0] == 2);
      REQUIRE(l->saved.lamps[1].position.y == 7.5f && l->saved.lamps[1].intensity == 4);
      REQUIRE(l->saved.lamps[1].color.x < .25f && l->saved.fog[0].x > .2f);
      REQUIRE(ambient == .132f * 2 && density == .89f * .5f && intensity > 3);
      puts("Lighting survived restart and reached gameplay");
      fw_game_exit(game, 0);
      return;
   }
   REQUIRE(!strcmp(mode, "edit"));
   if (step > 0 && step < 14)
      REQUIRE(e && l->open && g->now == tick && g->m.power == 0);
   float mid = 157.5f;  // Center of a slider in the default 288-unit dock.
   switch (step++)
   {
      case 0:
         REQUIRE(!l->open && ambient == .132f && playing(g));
         tick = g->now;
         key(SDL_SCANCODE_F12, 0);
         break;
      case 1:
         REQUIRE(!l->inspector && lighting_powered(g) && !l->revision);
         click(e, 210, e->ui.height - 54);  // Seed the temporary map with the built-in lighting.
         click(e, mid, 215);
         click(e, mid, 315);
         click(e, 128.75f, 347);
         break;
      case 2:
         REQUIRE(l->preview == GRID_ON && ambient == .132f * 2 && l->draft.moon == 2 && density == .89f * .5f);
         click(e, mid, 247);
         break;
      case 3:
         REQUIRE(!lighting_powered(g) && ambient == .028f * 2);
         click(e, mid, 418);
         click(e, 210, 146);
         break;
      case 4:
         REQUIRE(l->lamps && lighting_powered(g) && l->draft.fog[0].x > .2f);
         click(e, mid, 224);
         click(e, mid, 314);
         click(e, mid, 418);
         break;
      case 5:
         REQUIRE(l->draft.lamps[1].position.y == 7.5f && intensity > 3 && l->saved.moon == 1);
         key(SDL_SCANCODE_S, SDL_KMOD_CTRL);
         break;
      case 6:
         REQUIRE(l->saved.moon == 2 && l->saved.lamps[1].intensity == 4);
         click(e, 34, e->ui.height - 89);  // Defaults
         break;
      case 7:
         REQUIRE(l->draft.moon == 1 && l->saved.moon == 2);
         click(e, 140, e->ui.height - 89);  // Revert
         click(e, 213, 49);
         break;
      case 8:
         REQUIRE(l->draft.moon == 2 && l->inspector);
         click(e, 66, 49);
         click(e, 242, 106);
         break;
      case 9:
         REQUIRE(!l->inspector && !lighting_powered(g));
         click(e, 115, 106);                    // Power on
         click(e, 288 - e->ui.width + 60, 76);  // First entry in the lamp list
         break;
      case 10:
         REQUIRE(l->selected == 0 && lighting_powered(g));
         click(e, mid, 254);               // Radius
         click(e, 55, e->ui.height - 54);  // Save locally
         break;
      case 11:
         REQUIRE(l->saved.lamps[0].radius >= 16);
         click(e, 129, 284);
         click(e, 288 - 120, 18);  // Fieldwork toolbar Save
         break;
      case 12:
         REQUIRE(l->saved.lamps[0].position.x < -20);
         click(e, 34, e->ui.height - 89);
         click(e, 242, 106);
         break;
      case 13:
         REQUIRE(l->draft.moon == 1 && l->saved.moon == 2 && !lighting_powered(g));
         key(SDL_SCANCODE_F12, 0);
         break;
      case 14:
         REQUIRE(!l->open && l->preview == GRID_AUTO && lighting_powered(g) && ambient == .132f * 2);
         puts("F12 lighting, grid preview, save, revert and return to play passed");
         fw_game_exit(game, 0);
         break;
   }
}

int __real_fw_game_run(const fw_game_config_t *, const fw_game_module_t *, const void *);
int __wrap_fw_game_run(const fw_game_config_t *config, const fw_game_module_t *module, const void *launch)
{
   mode = getenv("GREN_EDITOR_TEST");
   REQUIRE(mode && getenv("XDG_DATA_HOME") && getenv("GREN_EDITOR_ROOT"));
   fw_game_module_t test = *module;
   test.presented = presented;
   test.build_scene = scene;
   return __real_fw_game_run(config, &test, launch);
}
