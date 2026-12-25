// Only the test executable installs this presented callback. Route synthetic
// input through SDL and inspect what the game actually hands to the renderer.
#include <fieldwork/game_internal.h>
#define RELOAD EDITOR_RELOAD
#define GRID EDITOR_GRID
#include <fieldwork/editor_controls.h>
#undef RELOAD
#undef GRID
#include "poses.h"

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
static unsigned tick, actors, editorFrames;
static float ambient, density, intensity;

static void presented(fw_game_t *game, fw_frame_info_t info);
static void preview_editor(fw_game_t *game);
static void verify_layout(const App *g, const fw_scene_draw_t *scene)
{
   bool found[PROPS] = {0}, atv = false;
   int bodies = 0, actors = 0;
   for (unsigned i = 0; i < scene->parts.count + scene->rigid_count; ++i)
   {
      const Id *ids;
      unsigned n;
      if (i < scene->parts.count)
      {
         const fw_part_batch_t *batch = &scene->parts.batches[i];
         ids = batch->entities;
         n = batch->count;
      }
      else
      {
         const fw_rigid_batch_t *batch = &scene->rigid[i - scene->parts.count];
         ids = batch->entities;
         n = batch->count;
      }
      for (unsigned j = 0; ids && j < n; ++j)
      {
         if (!ids[j].value)
            continue;
         fw_entity_ref_t ref = fw_entity_lookup(g->reg, ids[j]);
         REQUIRE(ref.object);
         if (ref.kind == LODGE_ATV)
            atv = true;
         if (ref.kind != LODGE_PROP)
            continue;
         const Carryable *c = fw_component_read(g->reg, ids[j], g->sim->carryType);
         REQUIRE(c && c->slot < PROPS && !found[c->slot] && ref.body);
         REQUIRE(g->sim->furn[c->slot].id.value == ids[j].value);
         found[c->slot] = true;
         ++bodies;
      }
   }
   for (unsigned i = 0; i < scene->model_batch_count; ++i)
   {
      const fw_model_batch_t *batch = scene->models + i;
      for (unsigned j = 0; j < batch->count; ++j)
      {
         REQUIRE(batch->pick_entities && fw_entity_lookup(g->reg, batch->pick_entities[j]).kind == LODGE_PLAYER);
         ++actors;
      }
   }
   REQUIRE(bodies == PROPS && atv && actors == g->sim->m.count - 1);
}

static void scene(const fw_scene_context_t *ctx, fw_scene_draw_t *scene)
{
   const App *g = ctx->state;
   REQUIRE(!SDL_GetKeyboardFocus() && !SDL_GetMouseFocus() && !SDL_GetGrabbedWindow());
   REQUIRE(!fw_window_captured(g->game->window));
   draw(ctx, scene);
   if (!strcmp(mode, "layout") && g->sim->now >= 8 && g->sim->now <= 11)
   {
      verify_layout(g, scene);
      const fw_environment_t *env = scene->environment;
      printf(
          "lodge %d %d time %a alpha %a eye %a %a %a sky %a %a %a %a %a %a %a %a %a %a %a\n",
          g->sim->m.count,
          g->sim->m.power,
          g->sim->time,
          ctx->alpha,
          ctx->view->camera.eye.x,
          ctx->view->camera.eye.y,
          ctx->view->camera.eye.z,
          env->ambient.x,
          env->ambient.y,
          env->ambient.z,
          env->sun.intensity,
          env->sun.direction.x,
          env->sun.direction.y,
          env->sun.direction.z,
          env->fog_color.x,
          env->fog_color.y,
          env->fog_color.z,
          env->fog_end);
      for (unsigned i = 0; i < scene->light_count; i++)
      {
         const fw_light_t *p = &scene->lights[i];
         printf(
             "lamp %u %a %a %a %a %a %a %a %a\n",
             p->shadow_key,
             p->position.x,
             p->position.y,
             p->position.z,
             p->color.x,
             p->color.y,
             p->color.z,
             p->intensity,
             p->radius);
      }
   }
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
   if (!g->opts.characters && g->sim->menu != WARDROBE)
   {
      intensity = 0;
      unsigned lamps = 0, banks = 0;
      bool emitted[LAMP_COUNT] = {0};
      const LightSettings *settings = lighting_current(g);
      for (unsigned i = 0; i < scene->light_count; i++)
      {
         const fw_light_t *light = scene->lights + i;
         if (light->shadow_key >= 1 && light->shadow_key <= LAMP_COUNT)
         {
            int i = (int)light->shadow_key - 1;
            REQUIRE(!emitted[i] && light->type == FW_LIGHT_POINT);
            REQUIRE(light->cast_shadows == settings->lamps[i].shadows);
            emitted[i] = true;
            if (i == 1)
               intensity = light->intensity;
         }
         if (light->shadow_key == 30 || light->shadow_key == 31)
         {
            REQUIRE(light->type == FW_LIGHT_SPOT && light->volumetric && light->cast_shadows);
            lamps++;
         }
      }
      for (unsigned i = 0; i < scene->volumes.count; i++)
      {
         const fw_volume_t *volume = scene->volumes.items + i;
         if (volume->shader == g->mist && volume->shape == FW_VOLUME_BOX)
            banks++;
      }
      for (int i = 0; i < LAMP_COUNT; i++)
         REQUIRE(emitted[i] == (settings->lamps[i].intensity > 0 &&
                                (lighting_powered(g) || !settings->lamps[i].grid)));
      REQUIRE(g->mist && banks == 6 && lamps == (lighting_powered(g) ? 2 : 0));
      REQUIRE(!scene->map_count);
      REQUIRE(scene->rigid && (scene->rigid[0].flags & FW_RIGID_STATIC));
   }
   if (g->opts.characters && game_runtime(g->game)->editor.open && ++tick % 2 == 0)
      preview_editor(g->game);
   ambient = scene->environment->ambient.x;
   density = scene->environment->fog_strength;
   EditorSession *session = &game_runtime(g->game)->editor;
   if (g->opts.offline && session->open && session->workspace->ui.scale > 0 && ++editorFrames % 2 == 0)
      presented(g->game, (fw_frame_info_t){0});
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

static void click_control(const LevelEditor *e, int command)
{
   for (int i = 0; i < e->control_count; ++i)
      if (e->commands[i] == command)
      {
         fw_ui_rect_t r = e->controls[i];
         click(e, r.x + r.w / 2 - e->ui.width + 288, r.y + r.h / 2);
         return;
      }
   REQUIRE(false);
}

static void preview_editor(fw_game_t *game)
{
   App *g = game->state;
   LevelEditor *e = game_runtime(game)->editor.workspace;
   switch (step++ - ACTORS)
   {
      case 1:
         REQUIRE(e && game_runtime(game)->editor.open);
         click_control(e, GAME_TOOL);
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

// Exercise every first-person item in the real overlay and renderer. Use
// one fixed tick per submitted sample so item timers cannot skip a pose.
static void (*game_update)(fw_game_t *, bool);
enum
{
   GUN_FRAMES = FIELD * 9,
   HAND_FRAMES = GUN_FRAMES + 15
};

// Check only the two viewmodel solves. World actors may intentionally reach
// beyond their arm length during attacks.
static bool checkingHands;
static int wrists;
static float openSpan[FIELD + 1][4];
fw_ik_result_t __real_fw_pose_solve_two_bone(fw_pose_t *, fw_ik_binding_t, fw_ik_target_t);
fw_ik_result_t __wrap_fw_pose_solve_two_bone(fw_pose_t *pose, fw_ik_binding_t chain, fw_ik_target_t target)
{
   fw_ik_result_t result = __real_fw_pose_solve_two_bone(pose, chain, target);
   if (!checkingHands)
      return result;
   REQUIRE(result.status == FW_IK_REACHED && result.error < .001f);
   wrists++;
   int sample = step / FIELD, id = step % FIELD + 1;
   if ((sample == 3 || sample == 5) && chain.tip == (unsigned)fw_rig_joint(chain.rig, "Hand_L"))
   {
      const char *fingers[] = {"IndexFinger", "Finger", "Ring", "Little"};
      for (int d = 0; d < COUNT(fingers); d++)
      {
         char joint[32];
         V base, tip;
         snprintf(joint, sizeof joint, "%s_01_L", fingers[d]);
         REQUIRE(fw_pose_point_world(pose, fw_rig_joint(chain.rig, joint), ZERO, &base));
         snprintf(joint, sizeof joint, "%s_03_L", fingers[d]);
         REQUIRE(fw_pose_point_world(pose, fw_rig_joint(chain.rig, joint), ZERO, &tip));
         float span = len(sub(tip, base));
         if (sample == 3)
            openSpan[id][d] = span;
         else
            REQUIRE(span + .001f < openSpan[id][d]);
      }
   }
   return result;
}

// Capture the actual three roster layouts with identical input in separate processes.
static void layout_update(fw_game_t *game, bool paused)
{
   App *g = game->state;
   if (!g->sim->now)
   {
      g->sim->m.debug = 1;
      g->sim->m.bots = atoi(getenv("GREN_LAYOUT")) - 1;
   }
   if (g->sim->now >= 8 && g->sim->now <= 10)
      g->sim->m.power = g->sim->now - 7;
   game_update(game, paused);
}

static void layout_overlay(fw_game_t *game, const fw_view_t *view, const fw_scene_draw_t *scene, fw_frame_overlay_t *out)
{
   overlay(game, view, scene, out);
   App *g = game->state;
   if (g->sim->now >= 8 && g->sim->now <= 11)
      fw_renderer_capture_next(game->renderer, true);
}

static void hands_update(fw_game_t *game, bool paused)
{
   game_update(game, paused);
   App *g = game->state;
   if (g->sim->now < 8)
      return;
   Player *p = self(g);
   int extra = step - GUN_FRAMES;
   const int other[] = {AXE, AXE, AXE, FRAG, SMOKE, FIRE, APPLE, APPLE, CORE, CORE, EMPTY, EMPTY, EMPTY, M4, HUNT};
   int id = step < GUN_FRAMES ? step % FIELD + 1 : other[extra];
   p->gear[0] = equip(id);
   p->sel = 0;
   p->aim = step >= FIELD && step < 3 * FIELD;
   g->sim->ads = p->aim;
   p->kick = step >= 2 * FIELD && step < 3 * FIELD ? .15f : 0;
   p->load = extra == 7 ? 1 : 0;
   if (step < GUN_FRAMES)
   {
      // Open, extract, seat, cycle, regrip, then reload with a round left.
      const float progress[] = {0, 0, 0, .11f, .37f, .56f, .825f, .93f, .81f};
      int sample = step / FIELD;
      if (sample >= 3)
      {
         p->load = item[id].reload * (1 - progress[sample]);
         p->gear[0].ammo = sample == 8 ? 1 : 0;
      }
      hands_tick(g, false);
      if (p->kick)
         REQUIRE(g->sim->weaponMotion.offset.z > 0);
   }
   p->charge = extra == 1 ? .7f : 0;
   p->swipe = extra == 2 || extra == 11 ? .16f : 0;
   p->cool = extra == 2 ? 1.04f : 0;
   g->sim->hands.toss = extra == 9 ? .4f : 0;
   g->sim->hands.release = extra == 12 ? .27f : 0;
   g->sim->drawTime = extra == 13 ? .14f : 0;
   g->sim->pitch = extra == 14 ? 1.25f : 0;
}
static void hands_overlay(fw_game_t *game, const fw_view_t *view, const fw_scene_draw_t *scene, fw_frame_overlay_t *out)
{
   App *g = game->state;
   checkingHands = g->sim->now >= 8 && step < GUN_FRAMES;
   wrists = 0;
   overlay(game, view, scene, out);
   REQUIRE(!checkingHands || wrists == 2);
   checkingHands = false;
   if (g->sim->now < 8)
      return;
   REQUIRE(out->first_person && out->model_batch_count == 1);
   REQUIRE(out->models->count == 1 && out->models->solved && out->models->solved[0]);
   if (held(self(g))->type)
      REQUIRE(out->parts.count);
   if (self(g)->aim)
   {
      int front = 0, rear = 0;
      for (unsigned i = 0; i < out->parts.count; i++)
      {
         const fw_part_batch_t *batch = out->parts.batches + i;
         if (batch->part == g->model[FRONT_BLADE])
            front++;
         else if (batch->part == g->model[REAR_NOTCH] || batch->part == g->model[REAR_RING])
            rear++;
         else
            continue;
         V pixel;
         REQUIRE(batch->count == 1 && fw_view_project(out->first_person, batch->poses[0].origin, &pixel));
         REQUIRE(hypotf(pixel.x - view->viewport.width * .5f, pixel.y - view->viewport.height * .5f) < .05f);
      }
      REQUIRE(front == 1 && rear == 1);
   }
   int id = held(self(g))->type;
   if (self(g)->load && (id == PISTOL || id == NINE || id == DOUBLE))
   {
      // The sights must stay attached to a moving slide or hinged barrel.
      const Pose3 *base = NULL, *front = NULL, *rear = NULL;
      for (unsigned i = 0; i < out->parts.count; i++)
      {
         const fw_part_batch_t *b = out->parts.batches + i;
         if (b->part == g->model[id + 66])
            base = b->poses;
         if (b->part == g->model[FRONT_BLADE])
            front = b->poses;
         if (b->part == g->model[id == DOUBLE ? REAR_RING : REAR_NOTCH])
            rear = b->poses;
      }
      REQUIRE(base && front && rear);
      REQUIRE(len(add(unit(sub(front->origin, rear->origin)), unit(base->z))) < .0001f);
      float distance = dot(sub(front->origin, base->origin), unit(base->z)) / len(base->z);
      REQUIRE(distance < -.9f && distance > -1);
   }
}

static void presented(fw_game_t *game, fw_frame_info_t info)
{
   (void)info;
   App *g = game->state;
   Lighting *l = &g->lighting;
   LevelEditor *e = game_runtime(game)->editor.workspace;
   if (g->sim->now < 8)
      return;
   if (!strcmp(mode, "layout"))
   {
      unsigned count = atoi(getenv("GREN_LAYOUT"));
      REQUIRE(g->sim->m.count == (int)count && g->sim->lodge.doors == (count > 6 ? 4 : count > 3 ? 3 : 2));
      REQUIRE(g->sim->m.power == (int)g->sim->now - 8);
      char path[4096];
      int n = snprintf(path, sizeof path, "%s/lodge-%u-%d.rgba", getenv("GREN_EDITOR_ROOT"), count, g->sim->m.power);
      REQUIRE(n > 0 && (size_t)n < sizeof path);
      size_t bytes = (size_t)info.width * info.height * 4;
      fw_alloc_tmp_t tmp = fw_alloc_tmp_begin(game->frame);
      void *pixels = fw_alloc_push(game->frame, bytes);
      REQUIRE(fw_renderer_read_capture(game->renderer, info.width, info.height, pixels, bytes));
      REQUIRE(SDL_SaveFile(path, pixels, bytes));
      fw_alloc_tmp_end(&tmp);
      if (g->sim->now == 11)
         fw_game_exit(game, 0);
      return;
   }
   if (!strcmp(mode, "hands"))
   {
      REQUIRE(info.skin_pose_bytes);
      if (++step == HAND_FRAMES)
      {
         puts("Rendered all twelve guns at rest, aimed, firing and reloading, plus melee, items and switching");
         fw_game_exit(game, 0);
      }
      return;
   }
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
      REQUIRE(!l->source[0] && l->mapHash && l->hasLocal == !strcmp(mode, "upgrade"));
      REQUIRE(!l->map.lamps[1].grid && !l->map.lamps[1].shadows && l->map.lamps[1].pulse == .5f);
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
   snprintf(expected, sizeof expected, "%s/build/map-source/grenville.glb", getenv("GREN_EDITOR_ROOT"));
   REQUIRE(!strcmp(expected, l->source));
   if (!strcmp(mode, "conflict") || !strcmp(mode, "merge"))
   {
      char path[4096];
      snprintf(path, sizeof path, "%s/other.glb", getenv("GREN_EDITOR_ROOT"));
      REQUIRE(rename(path, expected) == 0);
      l->draft = l->map;
      l->draft.moon = 3;
      bool merge = !strcmp(mode, "merge");
      REQUIRE(lighting_save_map(l) == merge);
      REQUIRE(l->map.moon == (merge ? 3 : 1));
      fw_game_exit(game, 0);
      return;
   }
   if (!strcmp(mode, "stale"))
   {
      REQUIRE(l->hasLocal && l->local.moon == 2 && l->saved.moon == 1);
      fw_game_exit(game, 0);
      return;
   }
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
            click(e, 236, 146);                // Edit the center lamp on the Power page.
            click(e, 63, 222);
            click(e, 65, 257);
            click(e, 157.5f, 296);
            click(e, 242, 106);                // Preview blackout while publishing.
            click(e, 210, e->ui.height - 54);
            break;
         case 2:
            REQUIRE(l->mapHash && l->saved.ambient[1] == 3 && l->map.moon == 2);
            REQUIRE(!lighting_powered(g) && g->sim->m.power == 0);
            click(e, 50, 146);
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
      REQUIRE(l->status && !memcmp(&l->saved, &l->map, sizeof l->saved));
      puts("Invalid lighting file rejected");
      fw_game_exit(game, 0);
      return;
   }
   if (!strcmp(mode, "restart"))
   {
      REQUIRE(!l->saved.lamps[0].grid && l->saved.lamps[0].pulse == .5f);
      REQUIRE(l->saved.moon == 2 && l->saved.ambient[1] == 2 && l->saved.ambient[0] == 2);
      REQUIRE(l->saved.lamps[1].position.y == 7.5f && l->saved.lamps[1].intensity == 4);
      REQUIRE(l->saved.lamps[1].color.x < .25f && l->saved.fog[0].x > .2f);
      REQUIRE(ambient == .132f * 2 && density == .89f * .5f && intensity > 3);
      puts("Lighting survived restart and reached gameplay");
      fw_game_exit(game, 0);
      return;
   }
   if (!strcmp(mode, "panel"))
   {
      switch (step++)
      {
         case 0:
            key(SDL_SCANCODE_F12, 0);
            break;
         case 1:
         {
            REQUIRE(e && l->open && e->layer && !e->doc->dirty);
            SDL_Event down = {.button = {.type = SDL_EVENT_MOUSE_BUTTON_DOWN, .down = true,
                                         .button = SDL_BUTTON_LEFT, .x = (e->ui.width - 130.5f) * e->ui.scale,
                                         .y = 315 * e->ui.scale}};
            REQUIRE(SDL_PushEvent(&down));
            break;
         }
         case 2:
         {
            REQUIRE(l->drag && e->panel_pressed && l->draft.moon == 2);
            // Continue the slider in the viewport, then lose focus before release.
            SDL_Event move = {.motion = {.type = SDL_EVENT_MOUSE_MOTION,
                                         .x = .5f * e->ui.width * e->ui.scale, .y = 315 * e->ui.scale}};
            SDL_Event lost = {.type = SDL_EVENT_WINDOW_FOCUS_LOST};
            REQUIRE(SDL_PushEvent(&move) && SDL_PushEvent(&lost));
            break;
         }
         case 3:
            REQUIRE(!l->drag && !e->panel_pressed && l->draft.moon == 0 && l->saved.moon == 1);
            click(e, 157.5f, 315);
            click_control(e, NEW); // Fieldwork's Blank marker button.
            break;
         case 4:
            REQUIRE(e->doc->dirty && e->selected >= 0 && l->inspector && l->draft.moon == 2);
            key(SDL_SCANCODE_S, SDL_KMOD_CTRL);
            break;
         case 5:
            REQUIRE(l->saved.moon == 2 && !e->doc->dirty && editor_layer_current(e));
            click(e, 66, 49); // Return from the stock inspector to Lighting.
            click(e, 140, 146);
            click(e, 140, 186); // Frame the current lamp.
            break;
         case 6:
            REQUIRE(l->page == LIGHT_LAMPS && e->camera.pitch == .25f);
            puts("Panel capture, focus loss, inspector, combined Save and lamp framing passed");
            fw_game_exit(game, 0);
            break;
      }
      return;
   }
   REQUIRE(!strcmp(mode, "edit"));
   if (step > 0 && step < 14)
      REQUIRE(e && l->open && g->sim->now == tick && g->sim->m.power == 0);
   float mid = 157.5f;  // Center of a slider in the default 288-unit dock.
   switch (step++)
   {
      case 0:
         REQUIRE(!l->open && ambient == .132f && playing(g));
         tick = g->sim->now;
         key(SDL_SCANCODE_F12, 0);
         break;
      case 1:
         REQUIRE(!l->inspector && lighting_powered(g) && l->mapHash);
         click(e, mid, 215);
         click(e, mid, 315);
         click(e, 128.75f, 347);
         break;
      case 2:
         REQUIRE(l->preview == GRID_ON && ambient == .132f * 2 && l->draft.moon == 2 && density == .89f * .5f);
         click(e, mid, 247);
         break;
      case 3:
         REQUIRE(!lighting_powered(g) && ambient == .018f * 2);
         click(e, mid, 418);
         click(e, 140, 146);
         break;
      case 4:
         REQUIRE(l->page == LIGHT_LAMPS && lighting_powered(g) && l->draft.fog[0].x > .2f);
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
         click(e, 236, 146);  // Power
         click(e, 63, 222);   // Always on
         click(e, 65, 257);   // Shadows
         click(e, 214, 257);  // Disable grid flicker
         click(e, mid, 296);  // Pulse
         click(e, 288 - 120, 18);  // Fieldwork toolbar Save
         break;
      case 12:
         REQUIRE(l->saved.lamps[0].position.x < -20 && l->page == LIGHT_POWER && l->previewTime > 0);
         REQUIRE(!l->saved.lamps[0].grid && l->saved.lamps[0].shadows && !l->saved.lamps[0].flicker);
         REQUIRE(l->saved.lamps[0].pulse == .5f);
         click(e, 34, e->ui.height - 89);
         click(e, 242, 106);
         break;
      case 13:
         REQUIRE(l->draft.moon == 1 && l->saved.moon == 2 && !lighting_powered(g));
         key(SDL_SCANCODE_F12, 0);
         break;
      case 14:
         REQUIRE(!l->open && l->preview == GRID_AUTO && !l->previewTime && lighting_powered(g) && ambient == .132f * 2);
         puts("F12 lighting, grid preview, save, revert and return to play passed");
         fw_game_exit(game, 0);
         break;
   }
}

// Scripted clicks use SDL's event queue. Decline relative mouse mode on
// entering gameplay, including when the editor restores input after F12.
bool __real_fw_window_capture(fw_game_window_t *window, bool enabled);
bool __wrap_fw_window_capture(fw_game_window_t *window, bool enabled)
{
   return !enabled && __real_fw_window_capture(window, false);
}

void replay_test_setup(fw_game_module_t *module, const char *scenario);
int __real_fw_game_run_on_display(fw_game_display_t *, const fw_game_config_t *, const fw_game_module_t *, const void *);
int __wrap_fw_game_run_on_display(fw_game_display_t *display, const fw_game_config_t *config, const fw_game_module_t *module, const void *launch)
{
   mode = getenv("GREN_EDITOR_TEST");
   const char *replay = getenv("GREN_REPLAY_TEST");
   REQUIRE(getenv("XDG_DATA_HOME") && getenv("FW_TEST_OFFSCREEN"));
   REQUIRE(replay || (mode && getenv("GREN_EDITOR_ROOT")));
   fw_game_module_t test = *module;
   test.presented = presented;
   test.build_scene = scene;
   fw_game_config_t options = *config;
   options.offscreen = true;
   // Offscreen presentation has no vsync. Advance one tick per scripted frame.
   options.fixed_frame = true;
   if (replay)
   {
      test = *module;
      replay_test_setup(&test, replay);
   }
   else if (!strcmp(mode, "layout"))
   {
      game_update = module->fixed_update;
      test.fixed_update = layout_update;
      test.overlay = layout_overlay;
   }
   else if (!strcmp(mode, "hands"))
   {
      game_update = module->fixed_update;
      test.fixed_update = hands_update;
      test.overlay = hands_overlay;
   }
   return __real_fw_game_run_on_display(display, &options, &test, launch);
}
