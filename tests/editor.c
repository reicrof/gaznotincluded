// Only the test executable installs this presented callback. Route synthetic
// input through Fieldwork and inspect what the game actually hands to the renderer.
#include <SDL3/SDL.h>
#include "poses.h"
#include <fieldwork/editor_ragdoll.h>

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
static V pickTarget;
static int step;
static unsigned tick, actors, editorFrames;
// Copy values only. The SDK lends the panel, canvas and camera during the callback.
static struct {
   bool open, selected, dirty;
   unsigned draws;
   float width, height, scale, right;
   V eye;
} panel;

static bool observe_panel(fw_game_t *game, fw_editor_panel_t *e)
{
   App *g = game->state;
   bool handled = !g->opts.characters && lighting_panel(game, e);
   if (e->phase == FW_EDITOR_PANEL_OPEN || e->phase == FW_EDITOR_PANEL_CLOSE)
      panel.open = e->phase == FW_EDITOR_PANEL_OPEN;
   if (e->phase == FW_EDITOR_PANEL_DRAW)
      ++panel.draws;
   if (e->phase == FW_EDITOR_PANEL_OPEN && mode && !strcmp(mode, "volumes"))
      *e->camera = (fw_camera_t){.eye = {4, 6.5f, 33}, .yaw = -.29f, .pitch = -.26f, .vertical_fov = 1.06f};
   if (e->phase == FW_EDITOR_PANEL_OPEN && mode && getenv("GREN_PICK_AT"))
   {
      const char *target = getenv("GREN_PICK_AT");
      REQUIRE(target && sscanf(target, "%f %f %f", &pickTarget.x, &pickTarget.y, &pickTarget.z) == 3);
      // Blank markers spawn four metres down the center ray. Keep the model
      // closer so the test also catches a marker picking through its surface.
      // At the authored rotation the exact center ray goes through a
      // hole in the eye. Aim for the solid rim above its origin.
      float y = 0;
      for (unsigned i = 0; i < g->map->eyeCount; ++i)
         if (len(sub(pickTarget, g->map->eyePose[i].origin)) < .001f)
            y = .10f * len(g->map->eyePose[i].y);
      *e->camera = (fw_camera_t){.eye = add(pickTarget, v(1.8f, y, 1.8f)),
                                 .yaw = -.25f * PI, .vertical_fov = .84f};
   }
   if (e->ui && e->ui->scale > 0)
   {
      panel.width = e->ui->width;
      panel.height = e->ui->height;
      panel.scale = e->ui->scale;
      panel.right = e->right.w;
   }
   panel.selected = e->selected;
   panel.dirty = e->dirty;
   panel.eye = e->camera->eye;
   return handled;
}
static float ambient, density, intensity;

static void presented(fw_game_t *game, fw_frame_info_t info);
static void preview_editor(fw_game_t *game, const fw_view_t *view);
// Collect identities from the submitted batches after sorting by mesh.
// Verify the active map and the IDs F12 actually picks after batching.
static void check_owners(const App *g, const fw_scene_draw_t *scene)
{
   const Simulation *s = g->sim;
   REQUIRE(g->level->lodge.doors == 2 + (step - 1) / 4 && s->m.power == (step - 1) % 4);
   REQUIRE(scene->rigid[0].entities && scene->rigid[0].count == (unsigned)g->level->lodge.n);
   for (int i = 0; i < g->level->lodge.n; ++i)
   {
      Id id = scene->rigid[0].entities[i];
      REQUIRE(id.value && fw_entity_name(g->reg, id) && fw_box_get(g->reg, id));
      REQUIRE(fw_entity_authored(g->reg, id, NULL, NULL));
   }
   for (int i = 0; i < LAMP_COUNT; ++i)
   {
      Id id = s->grid.lamps[i];
      REQUIRE(fw_entity_name(g->reg, id) && fw_box_get(g->reg, id) && body(g, id));
      REQUIRE(len(sub(fw_entity_position(g->reg, id), g->lighting.map.lamps[i].position)) < .001f);
   }
   for (int i = 0; i < FIXTURES; ++i)
   {
      Id id = g->level->fixtures[i];
      fw_light_t light;
      REQUIRE(fw_entity_name(g->reg, id) && fw_box_get(g->reg, id) && body(g, id));
      REQUIRE(fw_entity_authored(g->reg, id, NULL, NULL) && fw_light_output(g->reg, id, &light));
      REQUIRE(len(sub(fw_entity_position(g->reg, id), light.position)) < .001f);
      REQUIRE(light.type == (i <= SOUTH_SEARCH ? FW_LIGHT_SPOT : FW_LIGHT_POINT));
   }
   int scenery = 0;
   bool captured = (s->m.upgrades & EYE_CAPTURED) != 0;
   REQUIRE(scene->probe_count == 2 && scene->probe_lighting && !scene->map_count);
   REQUIRE(scene->probes[0].resolution == 256 && scene->probes[1].resolution == 128);
   REQUIRE(scene->probe_lighting->light_count == LAMP_COUNT);
   REQUIRE(len(sub(scene->probes[0].center, g->map->controls[CONTROL_EYE])) < .01f);
   unsigned eyes = 0, frames = 0, magazines = 0, slides = 0;
   bool props[PROPS] = {0}, players[MAXP] = {0}, robots[ENEMIES] = {0};
   bool atv = false, gun = false, core = false, drone = false;
   fw_component_type_t furniture = fw_component_find(g->reg, "grenville.furniture");
   for (unsigned i = 0; i < scene->model_batch_count; ++i)
   {
      const fw_model_batch_t *batch = scene->models + i;
      REQUIRE(batch->pick_entities);
      for (unsigned j = 0; j < batch->count; ++j)
      {
         Id id = batch->pick_entities[j];
         const PlayerLinks *p = fw_component_read(g->reg, id, s->type[ENTITY_PLAYER]);
         const RobotLinks *r = fw_component_read(g->reg, id, s->type[ENTITY_ROBOT]);
         if (p)
         {
            REQUIRE(p->active && s->pawn[p->slot].value == id.value);
            players[p->slot] = true;
         }
         else
         {
            REQUIRE(r && r->active && r->wave == 1 && s->botId[r->slot].value == id.value);
            robots[r->slot] = true;
         }
      }
   }
   for (unsigned i = 0; i < scene->parts.count + 1; ++i)
   {
      const fw_part_batch_t *batch = i ? scene->parts.batches + i - 1 : NULL;
      const Id *ids = batch ? batch->entities : scene->rigid[1].entities;
      unsigned count = batch ? batch->count : scene->rigid[1].count;
      REQUIRE(ids);
      for (unsigned j = 0; j < count; ++j)
      {
         Id id = ids[j];
         if (batch && batch->part == g->model[GOLD_EYE])
         {
            REQUIRE(id.value && id.value == s->control[CONTROL_EYE].value);
            REQUIRE(len(sub(batch->poses[j].origin, g->map->controls[CONTROL_EYE])) < .001f);
            REQUIRE(fabsf(len(batch->poses[j].x) - 1.5f) < .001f);
            REQUIRE(!(fw_scene_geometry(scene, FW_GEOMETRY_PART, i - 1).enabled & FW_GEOMETRY_CAPTURE));
            ++eyes;
         }
         if (batch && id.value && id.value == s->pool.drops[2].value)
         {
            REQUIRE(!batch || !(fw_scene_geometry(scene, FW_GEOMETRY_PART, i - 1).enabled & FW_GEOMETRY_CAPTURE));
            frames += batch->part == g->model[GOLD_EAGLE];
            magazines += batch->part == g->model[GOLD_MAGAZINE];
            slides += batch->part == g->model[GOLD_SLIDE];
         }
         if (!id.value)
            continue;
         const LodgeProp *prop = fw_component_read(g->reg, id, furniture);
         if (prop)
         {
            REQUIRE(g->level->furn[prop->slot].id.value == id.value && (prop->kind == LOG) == !batch);
            REQUIRE(!strcmp(fw_entity_name(g->reg, id), g->map->propNames[prop->slot]));
            props[prop->slot] = true;
         }
         if (fw_entity_lookup(g->reg, id).kind == ENTITY_SCENERY)
         {
            REQUIRE(batch && fw_entity_name(g->reg, id) && fw_entity_authored(g->reg, id, NULL, NULL));
            REQUIRE(fw_box_get(g->reg, id));
            REQUIRE((body(g, id) != NULL) == (batch->part != g->model[17]));
            ++scenery;
         }
         REQUIRE(fw_entity_lookup(g->reg, id).object);
         atv |= batch && batch->part == g->model[22] && id.value == s->atv.value;
         drone |= batch && batch->part == g->model[80] && id.value == s->botId[1].value;
         gun |= batch && id.value == s->pool.drops[0].value;
         core |= !batch && id.value == s->pool.drops[1].value;
      }
   }
   for (int i = 0; i < PROPS; ++i)
      REQUIRE(props[i]);
   for (int i = 1; i < s->m.count; ++i)
      REQUIRE(players[i]);
   REQUIRE(scenery == g->level->lodge.nm && robots[0] && drone && atv && gun && core);
   REQUIRE(eyes == !captured && frames == captured && magazines == captured && slides == captured);
}

static void next_scene(App *g)
{
   if (step == 12)
   {
      if (!strcmp(mode, "entities"))
         puts("Live draw IDs passed for three lodge layouts and four grid stages");
      fw_game_exit(g->game, 0);
      return;
   }
   if (step % 4 == 0)
   {
      lobby(g);
      Match *m = &g->sim->m;
      static const int sizes[] = {1, 4, 10};
      int count = !strcmp(mode, "layout") ? sizes[step / 4] : 3 + step / 4 * 3;
      for (int i = 1; i < count; ++i)
         m->player[i] = (Player){.joined = 1, .in = 1, .avatar = i % 3, .role = SUPPORT};
      start(g);
      begin_wave(g);
      m->enemy[1].kind = DRONE;
      REQUIRE(drop_item(g, equip(M4), v(-1, .5, 1), ZERO, -1, false));
      REQUIRE(drop_item(g, equip(CORE), v(1, .5, 1), ZERO, -1, false));
      sync_actors(g);
   }
   // Check both sides of the capture in every roster layout, including outages.
   if (!strcmp(mode, "entities") && step % 4 == 2)
   {
      g->sim->m.upgrades |= EYE_CAPTURED;
      REQUIRE(drop_item(g, equip(EAGLE), g->map->controls[CONTROL_EYE], ZERO, -1, false));
      sync_actors(g);
   }
   grid_set_stage(g, step++ % 4);
   if (!strcmp(mode, "layout"))
      fw_renderer_capture_next(g->game->renderer, true);
}


static fw_editor_mode_t rendered;
static bool visible_eye;
static float table_x;

static void scene(const fw_scene_context_t *ctx, fw_scene_draw_t *scene)
{
   const App *g = ctx->state;
   REQUIRE(!SDL_GetKeyboardFocus() && !SDL_GetMouseFocus() && !SDL_GetGrabbedWindow());
   REQUIRE(!fw_window_captured(g->game->window));
   if (ctx->editor_mode == FW_EDITOR_MAP && !g->opts.characters)
      draw_map(ctx, scene);
   else
      draw(ctx, scene);
   if (!strcmp(mode, "map-live"))
   {
      rendered = ctx->editor_mode;
      visible_eye = false;
      table_x = -999;
      if (rendered == FW_EDITOR_MAP)
         REQUIRE(!ctx->entities && ctx->editor_map && ctx->editor_data);
      for (unsigned i = 0; i < scene->parts.count; ++i)
      {
         const fw_part_batch_t *batch = scene->parts.batches + i;
         visible_eye |= batch->part == g->model[GOLD_EYE];
         for (unsigned j = 0; batch->entities && j < batch->count; ++j)
            if (batch->entities[j].value == g->level->furn[5].id.value)
               table_x = batch->poses[j].origin.x;
      }
   }
   if (step && !strcmp(mode, "entities"))
   {
      check_owners(g, scene);
      REQUIRE(scene->layer_count == 1 && scene->layers[0].thickness == .08f);
      REQUIRE(scene->layers[0].history == &g->level->tracks.marks);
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
   if (g->opts.characters && g->preview.active)
   {
      fw_editor_ragdoll_terrain_t terrain = g->preview.physics && g->studio ? g->studio->terrain : FW_EDITOR_RAGDOLL_FLAT;
      REQUIRE(scene->rigid_count == 1 && (fw_scene_geometry(scene, FW_GEOMETRY_RIGID, 0).enabled & FW_GEOMETRY_VISIBLE));
      const fw_instance_t *floor = scene->rigid->poses;
      bool flat = terrain == FW_EDITOR_RAGDOLL_FLAT;
      REQUIRE(fabsf(floor->center.y + .5f * floor->size.y - (flat ? 0 : -.5f)) < .0001f);
      if (flat)
         REQUIRE(scene->rigid->count == 1);
      else if (terrain == FW_EDITOR_RAGDOLL_SLOPE)
         REQUIRE(scene->rigid->count > 6 && floor[2].tilt > 0);
      else
      {
         REQUIRE(scene->rigid->count == 6);
         for (unsigned i = 1; i <= 5; ++i)
         {
            float top = floor[i].center.y + .5f * floor[i].size.y;
            REQUIRE(fabsf(top - (.4f - .18f * (i - 1))) < .0001f);
            if (i > 1)
               REQUIRE(floor[i].center.x > floor[i - 1].center.x);
         }
      }
   }
   // Offline F12 suspends the game's presented callback. Dispatch controls
   // between builds so the editor has one full frame to apply each click.
   if (!g->opts.characters && g->input.menu != WARDROBE)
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
         REQUIRE(volume->name && volume->name[0]);
         for (unsigned j = 0; j < i; ++j)
            REQUIRE(strcmp(volume->name, scene->volumes.items[j].name));
         if (volume->shader == g->mist && volume->shape == FW_VOLUME_BOX)
         {
            bool porch = volume->params[0] > 0;
            REQUIRE(volume->sampling.max_samples == 8 && volume->sampling.min_samples == (porch ? 4u : 3u));
            REQUIRE(volume->sampling.step_metres == (porch ? 1.5f : 1.8f));
            banks++;
         }
      }
      for (int i = 0; i < LAMP_COUNT; i++)
         REQUIRE(emitted[i] == (settings->lamps[i].intensity > 0 &&
                                (lighting_powered(g) || !settings->lamps[i].grid)));
      REQUIRE(g->mist && banks == 6 && lamps == (lighting_powered(g) ? 2 : 0));
      REQUIRE(!scene->map_count);
      fw_geometry_info_t lodge = fw_scene_geometry(scene, FW_GEOMETRY_RIGID, 0);
      REQUIRE(lodge.mobility == FW_GEOMETRY_STATIC && (lodge.enabled & FW_GEOMETRY_CAPTURE));
      REQUIRE(!(fw_scene_geometry(scene, FW_GEOMETRY_RIGID, 1).enabled & FW_GEOMETRY_CAPTURE));
   }
   if (g->opts.characters && panel.open && ++tick % 2 == 0)
      preview_editor(g->game, ctx->view);
   ambient = scene->environment->ambient.x;
   density = scene->environment->fog_strength;
   bool tags = mode && !strcmp(mode, "tags");
   bool volumes = mode && !strcmp(mode, "volumes");
   bool modes = mode && !strcmp(mode, "map-live");
   bool mapShot = modes && (step == 4 || (step == 5 && editorFrames % 2 == 0));
   bool graph = mode && !strcmp(mode, "collectible-edit");
   const char *capture = getenv(modes ? (mapShot ? "GREN_MAP_CAPTURE" : "GREN_LIVE_CAPTURE") : graph ? "GREN_GRAPH_CAPTURE" : volumes ? "GREN_VOLUME_CAPTURE" :
                                tags ? "GREN_TAG_CAPTURE" : "GREN_SOUND_CAPTURE");
   bool compact = graph && step >= 6;
   if (compact)
      capture = getenv("GREN_GRAPH_COMPACT_CAPTURE");
   int captureStep = mapShot ? 4 : compact ? 6 : graph ? 4 : volumes ? 8 : 5;
   bool switches = mode && !strcmp(mode, "control-graphs");
   char path[1024];
   if (switches && step >= 5 && step <= 12)
   {
      static const char *const names[] = {"breaker", "generator", "wave"};
      int index = (step - 5) / 3;
      snprintf(path, sizeof path, "%s/%s.png", getenv("GREN_CONTROL_CAPTURES"), names[index]);
      capture = path;
      captureStep = 5 + index * 3;
   }
   if (capture && mode && (modes || switches || graph || tags || volumes || !strcmp(mode, "sound")) && panel.open)
   {
      if (step == captureStep && editorFrames % 2 == 1)
      {
         // Keep drawing after mouse-up so both peaks have reached the UI.
         static uint64_t captureAt;
         if (!captureAt)
            captureAt = SDL_GetTicks() + 180;
         if (SDL_GetTicks() < captureAt)
            return;
         fw_renderer_capture_next(g->game->renderer, true);
      }
      if (step == captureStep + 1 && editorFrames % 2 == 0)
      {
         int w = (int)ctx->view->viewport.width, h = (int)ctx->view->viewport.height;
         SDL_Surface *image = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
         REQUIRE(image && fw_renderer_read_capture(g->game->renderer, w, h, image->pixels, w*h*4));
         REQUIRE(SDL_SavePNG(image, capture));
         SDL_DestroySurface(image);
      }
   }
   if (g->opts.offline && panel.open && panel.scale > 0 && ++editorFrames % 2 == 0)
      presented(g->game, (fw_frame_info_t){0});
}

static void click(fw_game_t *game, float x, float y)
{
   REQUIRE(fw_game_click(game, (panel.width - 288 + x) * panel.scale, y * panel.scale));
}

static void click_world(fw_game_t *game, const fw_view_t *view, V point)
{
   V pixel;
   REQUIRE(fw_view_project(view, point, &pixel));
   REQUIRE(fw_game_click(game, pixel.x, pixel.y));
}

static void preview_editor(fw_game_t *game, const fw_view_t *view)
{
   App *g = game->state;
   fw_editor_ragdoll_state_t *p = g->studio;
   static float released;
   fw_joint_state_t joint;
   fw_debris_shape_t shapes[LIMBS];
   float left = 288 - panel.width;
   float bar = panel.height - 26 - FW_UI_TIME_HEIGHT;
   switch (step++ - ACTORS)
   {
      case 1:
         REQUIRE(panel.open && panel.scale > 0);
         click(game, 208, panel.height - 13);  // Animation
         break;
      case 2:
         REQUIRE(g->preview.active);
         click(game, 288 - panel.width + 205, 16);
         break;
      case 3:
         REQUIRE(g->preview.clip == 1);
         REQUIRE(fw_game_tap_key(game, FW_KEY_SPACE));
         break;
      case 4:
         REQUIRE(g->preview.playing);
         click(game, 140, 168);
         break;
      case 5:
         REQUIRE(g->inspected == 1);
         click(game, 205, 252);
         break;
      case 6:
         REQUIRE(g->previewAngle > 0);
         click(game, 140, 280);
         break;
      case 7:
         REQUIRE(g->previewAngle == 0);
         click(game, 140, 196);  // Previous model.
         break;
      case 8:
         REQUIRE(!g->inspected);
         click(game, 140, 196);
         break;
      case 9:
      {
         static bool sought;
         REQUIRE(g->inspected == AVATARS);
         if (!sought)
         {
            REQUIRE(g->preview.playing);
            click(game, left + 256 + (panel.width - 552) * .25f, bar + 38);  // Walk, tick 12.
            sought = true;
            --step;
            break;
         }
         REQUIRE(!g->preview.playing && fabsf(g->preview.time - .2f) < .00001f);
         click(game, 212, 16);  // Physics tab.
         break;
      }
      case 10:
         REQUIRE(g->preview.physics && !g->preview.playing && p && p->scene && !p->ticks);
         REQUIRE(!g->preview.advanced_physics && fabsf(g->preview.time - .2f) < .00001f);
         if (!strcmp(mode, "characters-reload"))
         {
            REQUIRE(p->parts[4].joint.limits.soft_zone > .5f && p->parts[4].joint.drive.stiffness > 1);
            REQUIRE(p->parts[4].joint.drive.max_torque > 1.5f);
            REQUIRE(p->parts[12].density > 1000);
         }
         released = g->preview.time;
         if (!p->view.show_all)
         {
            REQUIRE(!p->view.hide_shapes);
            click(game, -30, 56);  // All overlays for pivot picking.
            --step;
            break;
         }
         click(game, left + 232 + 120, bar + 73);  // Single step.
         break;
      case 11:
         REQUIRE(p->ticks == 1 && !p->view.running);
         REQUIRE(p->view.pick_pivots && fw_ragdoll_joint(p->scene, p->id, 4, &joint));
         click_world(game, view, joint.b);  // Right elbow marker.
         break;
      case 12:
         REQUIRE(p->view.part == 4 && p->ticks == 1);
         click(game, -174, 56);  // Clean view.
         break;
      case 13:
         REQUIRE(p->view.hide_shapes);
         click(game, left + 232 + 76, bar + 73);  // Run.
         break;
      case 14:
         REQUIRE(p->view.running && g->preview.time == released);
         if (p->ticks < 3)
         {
            --step;
            break;
         }
         click(game, left + 232 + 76, bar + 73);  // Pause.
         break;
      case 15:
      {
         // Exercise the shared F12 ruler, transport buttons, keys and paused
         // edits through real input. The animation release must never drift.
         static unsigned phase;
         static V before, locked;
         static fw_joint_desc_t edited;
         REQUIRE(g->preview.time == released && p->scene);
         if (p->replay.scene || p->ticks != p->target)
         {
            --step;
            break;
         }
         REQUIRE(fw_ragdoll_shapes(p->scene, p->id, shapes, LIMBS) == LIMBS);
         switch (phase++)
         {
            case 0:
               REQUIRE(!p->view.running && p->ticks >= 3);
               click(game, left + 256 + (panel.width - 552) * 24 / 300, bar + 38);
               break;
            case 1:
               REQUIRE(p->ticks == 24 && !p->view.running);
               before = shapes[4].shape.center;
               click(game, left + 232 + 32, bar + 73);  // Previous tick.
               break;
            case 2:
               REQUIRE(p->ticks == 23);
               click(game, left + 232 + 120, bar + 73);  // Next tick.
               break;
            case 3:
               REQUIRE(p->ticks == 24 && len(sub(before, shapes[4].shape.center)) < .00001f);
               REQUIRE(fw_game_tap_key(game, FW_KEY_LEFT));
               break;
            case 4:
               REQUIRE(p->ticks == 23);
               REQUIRE(fw_game_tap_key(game, FW_KEY_RIGHT));
               break;
            case 5:
               REQUIRE(p->ticks == 24 && p->view.part == 4);
               REQUIRE(!g->preview.advanced_physics);
               click(game, 224, 308);  // Lock the elbow at maximum bend in degrees.
               break;
            case 6:
               REQUIRE(p->ticks == 24 && !p->view.running && !p->status);
               REQUIRE(len(sub(before, shapes[4].shape.center)) > .005f);
               memcpy(&edited, &p->parts[4].joint, sizeof edited);
               REQUIRE(edited.limits.lower == edited.limits.upper);
               locked = shapes[4].shape.center;
               click(game, 60, 196);  // Advanced edits the same draft.
               break;
            case 7:
               REQUIRE(g->preview.advanced_physics && p->ticks == 24 && !p->view.running);
               REQUIRE(!memcmp(&edited, &p->parts[4].joint, sizeof edited));
               REQUIRE(!len(sub(locked, shapes[4].shape.center)));
               REQUIRE(character_dirty(game));
               click(game, left + 190, 16);  // Undo the edit, skipping the mode switch.
               break;
            case 8:
               REQUIRE(!character_dirty(game) && p->ticks == 24 && g->preview.advanced_physics);
               REQUIRE(len(sub(before, shapes[4].shape.center)) < .00001f);
               click(game, left + 300, 16);  // Redo at the same frame.
               break;
            case 9:
               REQUIRE(character_dirty(game) && !p->view.running && p->ticks == 24);
               REQUIRE(len(sub(locked, shapes[4].shape.center)) < .00001f);
               click(game, 208, 196);  // Reset the elbow at this exact frame.
               break;
            case 10:
               REQUIRE(p->ticks == 24 && len(sub(before, shapes[4].shape.center)) < .00001f);
               click(game, left + 232 + 76, bar + 73);  // Play.
               break;
            case 11:
               REQUIRE(p->view.running && p->ticks > 24);
               REQUIRE(fw_game_tap_key(game, FW_KEY_SPACE));
               break;
            case 12:
               REQUIRE(!p->view.running && p->ticks > 24);
               click(game, left + 414, 16);  // Reset to the captured pose.
               break;
         }
         if (phase < 13)
            --step;
         break;
      }
      case 16:
         REQUIRE(!p->ticks && p->scene && !p->view.running && p->view.part == 4);
         REQUIRE(p->terrain == FW_EDITOR_RAGDOLL_FLAT && fw_ragdoll_joint(p->scene, p->id, 4, &joint));
         REQUIRE(joint.limits.soft_zone > 0 && joint.drive.max_torque > 0);
         click(game, 200, 84);  // Open Scene.
         break;
      case 17:
         REQUIRE(!p->ticks && p->terrain == FW_EDITOR_RAGDOLL_FLAT);
         click(game, 200, 153);  // Stairs.
         break;
      case 18:
         REQUIRE(p->terrain == FW_EDITOR_RAGDOLL_STAIRS && fw_ragdoll_stats(p->scene).statics == 6 && p->release_speed > 0);
         click(game, left + 232 + 76, bar + 73);  // Run from the landing.
         break;
      case 19:
         REQUIRE(p->view.running && p->terrain == FW_EDITOR_RAGDOLL_STAIRS);
         click(game, 200, 84);  // Change scene while playing.
         break;
      case 20:
         click(game, 200, 185);  // Slope.
         break;
      case 21:
         REQUIRE(p->terrain == FW_EDITOR_RAGDOLL_SLOPE && p->view.running && p->view.part == 4);
         REQUIRE(g->preview.time == released && fw_ragdoll_stats(p->scene).statics > 6);
         REQUIRE(fw_ragdoll_joint(p->scene, p->id, 4, &joint) && joint.limits.soft_zone > 0 && joint.drive.max_torque > 0);
         click(game, left + 414, 16);
         break;
      case 22:
      {
         static unsigned phase;
         REQUIRE(!p->view.running && !p->ticks && p->terrain == FW_EDITOR_RAGDOLL_SLOPE);
         if (phase == 0)
            click(game, 180, 112);  // Change release speed without advancing the clip.
         else
         {
            REQUIRE(p->release_speed != 2.3f);
            click(game, 200, phase == 1 ? 84 : 121);  // Open Scene and choose Flat.
         }
         if (++phase < 3)
            --step;
         break;
      }
      case 23:
         REQUIRE(p->terrain == FW_EDITOR_RAGDOLL_FLAT && fw_ragdoll_stats(p->scene).statics == 1);
         click(game, 148, 476);  // Right elbow soft zone with shapes hidden.
         break;
      case 24:
         REQUIRE(fw_ragdoll_joint(p->scene, p->id, 4, &joint) && joint.limits.soft_zone > .5f);
         if (g->preview.advanced_physics)
         {
            click(game, 60, 196);  // Keep the Advanced stop setting.
            --step;
            break;
         }
         click(game, 180, 392);  // Edit return stiffness with Advanced off before saving.
         break;
      case 25:
      {
         static bool strength;
         REQUIRE(fw_ragdoll_joint(p->scene, p->id, 4, &joint) && joint.drive.stiffness > 1);
         if (!strength)
         {
            strength = true;
            click(game, 224, 448);  // Strength edits the elbow's existing torque cap.
            --step;
            break;
         }
         REQUIRE(joint.drive.max_torque > 1.5f);
         click(game, -60, 16);  // Save only this actor to its isolated source GLB.
         break;
      }
      case 26:
         REQUIRE(p->status && !strcmp(p->status, "Saved to character GLB"));
         click(game, 80, 16);  // Animation tab.
         break;
      case 27:
         REQUIRE(!g->preview.physics && !p->scene && !g->preview.playing);
         REQUIRE(g->preview.clip == 1 && g->preview.time == released && released > 0);
         click(game, 212, 16);
         break;
      case 28:
         REQUIRE(p->scene && !p->ticks);
         REQUIRE(fw_ragdoll_joint(p->scene, p->id, 4, &joint) && joint.limits.soft_zone > .5f &&
                 joint.drive.stiffness > 1 && joint.drive.max_torque > 1.5f);
         REQUIRE(p->view.hide_shapes && p->view.pick_pivots && fw_ragdoll_shapes(p->scene, p->id, shapes, LIMBS) == LIMBS);
         if (p->view.part == 4)
         {
            click_world(game, view, shapes[0].shape.center);  // Pick the pelvis through the mesh alone.
            --step;
            break;
         }
         REQUIRE(p->view.part == 0 && !strcmp(p->parts[0].bone, "Hips"));
         click_world(game, view, shapes[2].shape.center);
         break;
      case 29:
         REQUIRE(p->view.part == 2 && !p->ticks && !p->view.running);
         // Check the head's tilt in degrees, including an exact upper limit
         // and a round trip through Advanced with no implicit edits.
         {
            static unsigned phase;
            switch (phase++)
            {
               case 0:
                  REQUIRE(!g->preview.advanced_physics);
                  click(game, 208, 196);  // Restore the saved head with Advanced off.
                  break;
               case 1:
                  REQUIRE(!g->preview.advanced_physics && p->parts[2].joint.limits.cone == .44f);
                  click(game, 224, 364);
                  break;
               case 2:
                  REQUIRE(!p->status && p->parts[2].joint.limits.cone == PI);
                  click(game, 60, 196);
                  break;
               case 3:
                  REQUIRE(g->preview.advanced_physics && p->parts[2].joint.limits.cone == PI);
                  click(game, 208, 196);
                  break;
            }
            if (phase < 4)
               --step;
         }
         break;
      case 30:
         REQUIRE(p->parts[2].joint.limits.lower == -.52f && p->parts[2].joint.limits.cone == .44f);
         click(game, 224, 308);  // Max out Min against the original upper bound.
         break;
      case 31:
         REQUIRE(!p->status && fw_ragdoll_joint(p->scene, p->id, 2, &joint) &&
                 joint.limits.lower == .52f && joint.limits.upper == .52f);
         click(game, 208, 196);
         break;
      case 32:
      {
         // Max and Rest first, with the negative lower bound that previously rounded past pi.
         // Collapse Motion after setting the limits to expose all Resistance sliders.
         static const int rows[] = {336, 588, 308, 364, 224, 280, 308, 336, 392, 420, 448, 476, 504};
         static unsigned row;
         REQUIRE(p->scene && !p->status);
         if (row < sizeof rows / sizeof rows[0])
         {
            click(game, 224, rows[row++]);
            --step;
         }
         else
            click(game, left + 414, 16);  // Restart with all sliders at their limits.
         break;
      }
      case 33:
         REQUIRE(p->scene && !p->status && fw_ragdoll_joint(p->scene, p->id, 2, &joint));
         REQUIRE(joint.limits.lower == PI && joint.limits.upper == PI && joint.limits.cone == PI &&
                 joint.limits.soft_zone == PI && joint.limits.stop_stiffness > p->source->parts[2].joint.limits.stop_stiffness &&
                 joint.limits.stop_damping > p->source->parts[2].joint.limits.stop_damping);
         REQUIRE(joint.drive.target == PI && joint.drive.swing_y > 0 && joint.drive.swing_z > 0 &&
                 joint.drive.stiffness > p->source->parts[2].joint.drive.stiffness &&
                 joint.drive.damping > p->source->parts[2].joint.drive.damping &&
                 joint.drive.max_torque > p->source->parts[2].joint.drive.max_torque);
         click(game, 208, 196);  // Reset selected joint.
         break;
      case 34:
         REQUIRE(fw_ragdoll_joint(p->scene, p->id, 2, &joint) && joint.limits.upper == .52f &&
                 joint.limits.lower == -.52f && joint.limits.cone == .44f &&
                 joint.drive.max_torque == 3 && joint.drive.damping == 1);
         // Inject invalid tuning on a different joint to exercise the no-scene recovery path.
         p->parts[3].joint.drive.max_torque = -1;
         click(game, left + 414, 16);
         break;
      case 35:
         REQUIRE(!p->scene && !p->view.running && p->invalid_part == 3);
         click(game, 140, 140);  // Reset Shoulder_R and retry.
         break;
      case 36:
         REQUIRE(p->scene && !p->invalid_part && !p->status && p->view.part == 2);
         REQUIRE(fw_ragdoll_joint(p->scene, p->id, 3, &joint) && joint.drive.max_torque == 1.5f);
         REQUIRE(fw_ragdoll_joint(p->scene, p->id, 4, &joint) && joint.limits.soft_zone > .5f &&
                 joint.drive.stiffness > 1);
         click(game, left + 392, 56);  // Opt in to pushing.
         break;
      case 37:
         REQUIRE(!p->view.pick_pivots && p->view.hide_shapes && fw_ragdoll_shapes(p->scene, p->id, shapes, LIMBS) == LIMBS);
         click_world(game, view, shapes[1].shape.center);
         break;
      case 38:
         REQUIRE(p->view.part == 2 && !p->view.pick_pivots && p->push_count == 1);
         click(game, left + 292, 56);
         break;
      case 39:
         REQUIRE(p->view.pick_pivots && !p->view.hide_shapes && !p->view.show_all &&
                 fw_ragdoll_shapes(p->scene, p->id, shapes, LIMBS) == LIMBS);
         if (p->view.part == 2)
         {
            click(game, left + 80, 173);  // First row of the body hierarchy.
            --step;
            break;
         }
         REQUIRE(!p->view.part && !p->expanded.motion && p->next_push == 1);
         click_world(game, view, shapes[12].shape.center);  // Select the left foot through the mesh.
         break;
      case 40:
         REQUIRE(p->view.part == 12 && !strcmp(p->parts[p->view.part].bone, "Ankle_L"));
         click(game, 80, 252);  // Collapse Resistance.
         break;
      case 41:
         REQUIRE(!p->expanded.motion && !p->expanded.resistance && p->expanded.properties);
         click(game, 180, 308);  // Density. Rebind the collision bodies.
         break;
      case 42:
         REQUIRE(p->scene && p->parts[12].density > 1000 && !p->ticks && p->next_push == 1);
         click(game, -60, 16);
         break;
      case 43:
         REQUIRE(p->status && !strcmp(p->status, "Saved to character GLB"));
         REQUIRE(p->source->parts[12].density == p->parts[12].density);
         if (!p->expanded.shape)
         {
            click(game, 80, 364);  // Expand Collision shape.
            --step;
            break;
         }
         click(game, 150, 392);  // Unsaved change to the foot width.
         break;
      case 44:
         REQUIRE(p->scene && p->parts[12].shape.size.x != p->source->parts[12].shape.size.x);
         click(game, 80, 16);  // Animation.
         break;
      case 45:
         REQUIRE(!g->preview.physics && !p->scene);
         click(game, 140, 168);  // Wrap around to the first survivor.
         break;
      case 46:
         REQUIRE(!g->inspected);
         click(game, 212, 16);
         break;
      case 47:
         REQUIRE(p && p->scene && !p->expanded.shape && p->parts[12].density == 525);
         REQUIRE(p->parts[4].joint.limits.soft_zone == p->source->parts[4].joint.limits.soft_zone);
         REQUIRE(character_dirty(game) && !fw_editor_ragdoll_dirty(p) && g->preview.advanced_physics);
         click(game, 80, 16);
         break;
      case 48:
         click(game, 140, 196);  // Back to the robot.
         break;
      case 49:
         REQUIRE(g->inspected == AVATARS);
         click(game, 212, 16);
         break;
      case 50:
         REQUIRE(p && p->scene && p->expanded.shape && p->view.part == 12);
         REQUIRE(p->parts[12].shape.size.x != p->source->parts[12].shape.size.x);
         click(game, 208, 196);  // Reset the foot to the last save.
         break;
      case 51:
         REQUIRE(p->scene && p->parts[12].shape.size.x == p->source->parts[12].shape.size.x);
         REQUIRE(p->parts[12].density > 1000 && !character_dirty(game));
         REQUIRE(fw_game_tap_key(game, FW_KEY_F12));
         break;
   }
}

// Exercise every first-person item in the real overlay and renderer. Use
// one fixed tick per submitted sample so item timers cannot skip a pose.
static void (*game_update)(fw_game_t *, bool);
enum
{
   GUN_COUNT = FIELD + 1,
   GUN_FRAMES = GUN_COUNT * 9,
   HAND_FRAMES = GUN_FRAMES + 15
};

// Check only the two viewmodel solves. World actors may intentionally reach
// beyond their arm length during attacks.
static bool checkingHands;
static int wrists;
static float openSpan[ITEMS][4];

static int sample_gun(int frame)
{
   int id = frame % GUN_COUNT + 1;
   return id <= FIELD ? id : EAGLE;
}

fw_ik_result_t test_solve_two_bone(fw_pose_t *pose, fw_ik_binding_t chain, fw_ik_target_t target)
{
   fw_ik_result_t result = fw_pose_solve_two_bone(pose, chain, target);
   if (!checkingHands)
      return result;
   REQUIRE(result.status == FW_IK_REACHED && result.error < .001f);
   wrists++;
   int sample = step / GUN_COUNT, id = sample_gun(step);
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

static unsigned emittedSounds;
static uint32_t lastSound;

fw_effect_id_t test_sound_emit(fw_game_t *game, uint32_t sound, fw_vec3_t position)
{
   fw_effect_id_t cue = fw_sound_emit(game, sound, position);
   if (cue)
   {
      ++emittedSounds;
      lastSound = sound;
   }
   return cue;
}

static void collectible_update(fw_game_t *game, bool paused)
{
   game_update(game, paused);
   App *g = game->state;
   if (g->sim->now < 8)
      return;
   Match *m = &g->sim->m;
   Id eye = g->sim->control[CONTROL_EYE];
   fw_interaction_event_t hit = {.source = FW_INTERACT_HIT, .actor = g->sim->pawn[0],
                                 .target = eye, .hit_source = FW_HIT_HITSCAN, .damage = 1};
   REQUIRE(!fw_game_interaction_event(game, hit) && !(m->upgrades & EYE_CAPTURED));
   hit.damage = 5;
   unsigned cues = emittedSounds;
   g->guest = true;
   REQUIRE(!fw_game_interaction_event(game, hit) && !(m->upgrades & EYE_CAPTURED));
   g->guest = false;
   REQUIRE(fw_game_interaction_event(game, hit) == 1 && (m->upgrades & EYE_CAPTURED));
   REQUIRE(emittedSounds == cues + 1 && lastSound == one_shot_id(S_PICKUP));
   const Drop *drop = m->loot;
   REQUIRE(drop->gear.type == M4 && drop->gear.ammo == item[M4].cap);
   REQUIRE(len(sub(drop->vel, v(.5f, 1, -.25f))) < .001f);
   REQUIRE(len(sub(drop->pos, g->map->controls[CONTROL_EYE])) < .001f);
   REQUIRE(!fw_game_interaction_event(game, hit) && !m->loot[1].gear.type);
   REQUIRE(emittedSounds == cues + 1);
   REQUIRE(g->map->eyeCount == 2 && g->map->eyeModel[1] == M4);
   Id copy = control_id(g, CONTROL_EYE + 1);
   REQUIRE(copy.value && copy.value != eye.value && !fw_interaction_read(g->reg, copy, 0)->fired);
   REQUIRE(!(m->upgrades & capture_bit(CONTROL_EYE + 1)));
   hit.target = copy;
   hit.damage = 1;
   REQUIRE(fw_game_interaction_event(game, hit) == 1);
   REQUIRE(m->loot[1].gear.type == EAGLE && (m->upgrades & capture_bit(CONTROL_EYE + 1)));
   REQUIRE(len(sub(m->loot[1].pos, g->map->controls[CONTROL_EYE + 1])) < .001f);
   REQUIRE(emittedSounds == cues + 2 && lastSound == one_shot_id(S_BUY));
   REQUIRE(!fw_game_interaction_event(game, hit) && !m->loot[2].gear.type);
   REQUIRE(fw_flow_channel(g->reg, eye, 1)->by.value == hit.actor.value);
   REQUIRE(fw_flow_channel(g->reg, copy, 1)->by.value == hit.actor.value);
   int balance = m->balance;
   grid_set_stage(g, POWER_BREAKER);
   hit.target = g->sim->control[CONTROL_BREAKER];
   REQUIRE(fw_game_interaction_event(game, hit) == 1 && m->power == POWER_GENERATOR);
   hit.target = g->sim->control[CONTROL_GENERATOR];
   cues = emittedSounds;
   REQUIRE(fw_game_interaction_event(game, hit) == 1 && m->power == POWER_RESTORED);
   REQUIRE(!fw_game_interaction_event(game, hit));
   if (!strcmp(mode, "control-no-reward"))
   {
      REQUIRE(m->balance == balance && emittedSounds == cues);
      puts("Generator in slot two restored power without a reward or cue");
   }
   else
   {
      REQUIRE(m->balance == balance + 7 && emittedSounds == cues + 1);
      REQUIRE(lastSound == one_shot_id(S_HEAL));
      puts("Independent F12 collectibles, one-shot dispatch, authored power reward and cues passed");
   }
   // A headless producer must admit landing sounds to Fieldwork without
   // retaining a second sound history in Simulation.
   App *host = test_app(game->frame);
   REQUIRE(host);
   host->game = game;
   host->opts.headless = true;
   Gait *stride = host->sim->gait;
   self(host)->in = self(host)->hp = 1;
   static const int land[] = {S_LAND_WOOD, S_LAND_WOOD_B, S_LAND_SNOW, S_LAND_SNOW_B};
   cues = emittedSounds;
   for (int i = 0; i < COUNT(land); ++i)
   {
      self(host)->pos = v(0, 1, i < 2 ? 0 : 26);
      *stride = (Gait){.landing = .24f, .weight = 1, .stride = PI};
      movement_sound(host, host);
      REQUIRE(emittedSounds == cues + (unsigned)i + 1 && lastSound == one_shot_id(land[i]));
      stride->stride = 0;
      stride->landing -= DT;
      movement_sound(host, host);
      REQUIRE(emittedSounds == cues + (unsigned)i + 1);
   }
   puts("Headless landing sounds use the reflected Fieldwork stream");
   fw_game_exit(game, 0);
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
   int id = step < GUN_FRAMES ? sample_gun(step) : other[extra];
   p->gear[0] = equip(id);
   p->sel = 0;
   p->aim = step >= GUN_COUNT && step < 3 * GUN_COUNT;
   p->kick = step >= 2 * GUN_COUNT && step < 3 * GUN_COUNT ? .15f : 0;
   p->load = extra == 7 ? 1 : 0;
   if (step < GUN_FRAMES)
   {
      // Open, extract, seat, cycle, regrip, then reload with a round left.
      const float progress[] = {0, 0, 0, .11f, .37f, .56f, .825f, .93f, .81f};
      int sample = step / GUN_COUNT;
      if (sample >= 3)
      {
         p->load = item[id].reload * (1 - progress[sample]);
         p->gear[0].ammo = sample == 8 ? 1 : 0;
      }
      cameras_tick(g, false);
      if (p->kick)
         REQUIRE(camera_motion(g)->view.weaponMotion.offset.z > 0);
   }
   // Sample the fully aimed pose after resetting and advancing its camera.
   camera_motion(g)->ads = p->aim;
   p->charge = extra == 1 ? .7f : 0;
   p->swipe = extra == 2 || extra == 11 ? .16f : 0;
   p->cool = extra == 2 ? 1.04f : 0;
   camera_motion(g)->view.hands.toss = extra == 9 ? .4f : 0;
   camera_motion(g)->view.hands.release = extra == 12 ? .27f : 0;
   camera_motion(g)->view.drawTime = extra == 13 ? .14f : 0;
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
   Id player = g->sim->pawn[g->input.me];
   REQUIRE(player.value && out->models->pick_entities && out->models->pick_entities[0].value == player.value);
   for (unsigned i = 0; i < out->parts.count; ++i)
   {
      const fw_part_batch_t *batch = out->parts.batches + i;
      for (unsigned j = 0; j < batch->count; ++j)
         REQUIRE(batch->entities && batch->entities[j].value == player.value);
   }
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
   if (self(g)->load && (id == PISTOL || id == NINE || id == DOUBLE || id == EAGLE))
   {
      // Only the rear sight of the Eagle rides the slide.
      WeaponParts parts = weapon_parts(id);
      const Pose3 *slide = NULL, *mag = NULL;
      const Pose3 *base = NULL, *front = NULL, *rear = NULL;
      for (unsigned i = 0; i < out->parts.count; i++)
      {
         const fw_part_batch_t *b = out->parts.batches + i;
         if (b->part == g->model[parts.magazine])
            mag = b->poses;
         if (b->part == g->model[parts.slide])
            slide = b->poses;
         if (b->part == g->model[id == EAGLE ? parts.frame : parts.slide])
            base = b->poses;
         if (b->part == g->model[FRONT_BLADE])
            front = b->poses;
         if (b->part == g->model[id == DOUBLE ? REAR_RING : REAR_NOTCH])
            rear = b->poses;
      }
      REQUIRE(base && front && rear && slide);
      if (id == EAGLE)
      {
         REQUIRE(mag);
         float depth = dot(sub(rear->origin, slide->origin), unit(slide->z)) / len(slide->z);
         REQUIRE(fabsf(depth + .19f) < .001f);
      }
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
   if (g->sim->now < 8)
      return;
   if (!strcmp(mode, "map-live"))
   {
      static Simulation *paused;
      static unsigned run;
      static float start;
      float left = 288 - panel.width;
      if (step > 0 && step <= 7)
         REQUIRE(g->sim == paused && g->sim->now == tick && g->sim->m.run == run &&
                 (g->sim->m.upgrades & EYE_CAPTURED) && g->level->furn[5].pos.x == start);
      switch (step++)
      {
         case 0:
            paused = g->sim;
            tick = paused->now;
            run = paused->m.run;
            start = g->level->furn[5].pos.x;
            paused->m.upgrades |= EYE_CAPTURED;
            REQUIRE(fw_game_tap_key(game, FW_KEY_F12));
            break;
         case 1:
            REQUIRE(rendered == FW_EDITOR_MAP && visible_eye && fabsf(table_x - start) < .001f);
            click(game, left + 80, 76);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = "Table 02"}));
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
            break;
         case 2: click(game, left + 100, 148); break;
         case 3:
            REQUIRE(panel.selected);
            REQUIRE(fw_game_tap_key(game, FW_KEY_RIGHT));
            break;
         case 4:
            REQUIRE(panel.dirty && fabsf(table_x - start - .25f) < .001f);
            click(game, left + 165, 17);
            break;
         case 5:
            REQUIRE(rendered == FW_EDITOR_LIVE && !visible_eye && !actors && fabsf(table_x - start) < .01f);
            click(game, left + 78, 17);
            break;
         case 6:
            REQUIRE(rendered == FW_EDITOR_MAP && visible_eye && fabsf(table_x - start - .25f) < .001f);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_KEY_RETURN, .ctrl = true}));
            break;
         case 7: REQUIRE(fw_game_tap_key(game, FW_KEY_R)); break;
         case 8:
            REQUIRE(!panel.open && g->sim != paused && g->sim->m.run == run + 1);
            REQUIRE(!(g->sim->m.upgrades & EYE_CAPTURED) && fabsf(g->level->furn[5].pos.x - start - .25f) < .001f);
            REQUIRE(fw_game_tap_key(game, FW_KEY_F12));
            break;
         case 9:
            REQUIRE(panel.dirty && rendered == FW_EDITOR_MAP && visible_eye);
            puts("F12 preserved a captured eye, restarted from a moved table and kept the draft unsaved");
            fw_game_exit(game, 0);
            break;
      }
      return;
   }
   if (!strcmp(mode, "layout") || !strcmp(mode, "entities"))
   {
      if (step && !strcmp(mode, "layout"))
      {
         const Match *m = &g->sim->m;
         REQUIRE(g->level->lodge.doors == 2 + (step - 1) / 4 && m->power == (step - 1) % 4);
         char path[4096];
         int n = snprintf(path, sizeof path, "%s/lodge-%d-%d.rgba", getenv("GREN_EDITOR_ROOT"), m->count, m->power);
         REQUIRE(n > 0 && (size_t)n < sizeof path);
         size_t bytes = (size_t)info.width * info.height * 4;
         fw_alloc_tmp_t tmp = fw_alloc_tmp_begin(game->frame);
         void *pixels = fw_alloc_push(game->frame, bytes);
         REQUIRE(pixels && fw_renderer_read_capture(game->renderer, info.width, info.height, pixels, bytes));
         REQUIRE(SDL_SaveFile(path, pixels, bytes));
         fw_alloc_tmp_end(&tmp);
      }
      next_scene(g);
      return;
   }
   if (!strcmp(mode, "hands"))
   {
      REQUIRE(info.skin_pose_bytes);
      if (++step == HAND_FRAMES)
      {
         puts("Rendered all guns at rest, aimed, firing and reloading, plus melee, items and switching");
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
         REQUIRE(fw_game_tap_key(game, FW_KEY_D));
         step++;
         return;
      }
      switch (step++ - ACTORS)
      {
         case 0:
            REQUIRE(g->inspected == 0);
            REQUIRE(fw_game_tap_key(game, FW_KEY_F12));
            break;
         case 52:
            REQUIRE(!g->preview.active && !g->preview.physics && !g->studio->scene && !panel.open);
            puts("Eleven rigs, shared timeline, unified limb inspector, pelvis picking, paused edits, pushes, scene dropdown, GLB saves and recovery passed");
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
      REQUIRE(density == .89f * .5f);
      // The published center lamp is always on. Run the power cut through
      // the game update, allowing for frames between simulation ticks.
      if (!step++)
      {
         REQUIRE(ambient == .132f * 3 && intensity > 3);
         REQUIRE(!lighting_save_map(l));
         g->sim->m.ticks = 299;
         return;
      }
      if (g->sim->m.ticks == 299)
         return;
      REQUIRE(!g->sim->grid.powered && g->sim->m.powerTick == 300 && intensity > 0);
      REQUIRE(ambient == .018f * l->map.ambient[0]);
      puts("Shipped map lighting and always-on circuit reached gameplay");
      fw_game_exit(game, 0);
      return;
   }
   // Never run save actions on a developer's actual map.
   char expected[4096];
   snprintf(expected, sizeof expected, "%s/build/map-source/grenville.glb", getenv("GREN_EDITOR_ROOT"));
   REQUIRE(!strcmp(expected, l->source));
   if (!strcmp(mode, "volumes"))
   {
      static unsigned draws;
      switch (step++)
      {
         case 0: REQUIRE(fw_game_tap_key(game, FW_KEY_F12)); break;
         case 1: click(game, -100, 17); break; // View
         case 2: click(game, -50, 261); break; // Volume sampling
         case 3:
            draws = panel.draws;
            REQUIRE(fw_game_tap_key(game, FW_KEY_B));
            click(game, 231, 86);
            break;
         case 4:
         case 5: click(game, 231, 86); break; // South porch
         case 6: click(game, 264, 239); break; // Raise the minimum
         case 7: click(game, 140, 395); break; // Show heatmap
         case 8: break;
         case 9:
            REQUIRE(panel.draws == draws);
            click(game, 63, 540); // Reset
            break;
         case 10: click(game, 264, 47); break; // Restore the lighting panel
         case 11:
            REQUIRE(panel.draws > draws && !panel.dirty);
            REQUIRE(fw_game_tap_key(game, FW_KEY_F12));
            break;
         case 12:
            REQUIRE(!panel.open);
            puts("F12 volume sampling restored the Grenville lighting panel without editing the map");
            fw_game_exit(game, 0);
            break;
      }
      return;
   }
   if (!strcmp(mode, "tags"))
   {
      float left = 288 - panel.width;
      switch (step++)
      {
         case 0: REQUIRE(fw_game_tap_key(game, FW_KEY_F12)); break;
         case 1: click(game, left + 78, 17); break; // Map is active
         case 2: click(game, left + 72, 103); break; // Authored markers only.
         case 3:
            click(game, left + 80, 76);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = "tag=Furniture"}));
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
            break;
         case 4: click(game, left + 82, 148); break; // Props, then first piece.
         case 5:
            REQUIRE(l->inspector && panel.selected && !panel.dirty);
            break;
         case 6:
            puts("F12 filtered authored furniture by tag and selected it without changing the map");
            fw_game_exit(game, 0);
            break;
      }
      return;
   }
   if (!strcmp(mode, "sound") || !strcmp(mode, "sound-reload"))
   {
      const fw_acoustics_t *rooms = fw_audio_acoustics(g->audio);
      REQUIRE(rooms);
      if (!strcmp(mode, "sound-reload"))
      {
         REQUIRE(rooms->count == 6 && !strcmp(rooms->volumes[5].name, "Test booth"));
         REQUIRE(rooms->volumes[5].size.x == 9 && rooms->volumes[5].reverb.decay == 1.55f);
         puts("F12 acoustic volumes survived a Grenville restart");
         fw_game_exit(game, 0);
         return;
      }
      float left = 288 - panel.width;
      if (step > 0 && step < 36)
         REQUIRE(panel.open && g->sim->now == tick);
      switch (step++)
      {
         case 0:
            REQUIRE(rooms->count == 5 && fw_acoustics_at(rooms, v(0, 1, 0)) == 0);
            REQUIRE(fw_acoustics_at(rooms, v(0, 1, 19)) == -1 && fw_acoustics_at(rooms, v(-10, 1, -8)) == 1);
            tick = g->sim->now;
            REQUIRE(fw_game_tap_key(game, FW_KEY_F12));
            break;
         case 1: click(game, left + 142, 49); break; // Hierarchy > Tags
         case 2: click(game, left + 65, 102); break; // Sound
         case 3: click(game, left + 90, 128); break; // Main hall
         case 4:
            REQUIRE(l->inspector && panel.selected && !panel.dirty);
            click(game, 204, 401); // Pistol
            break;
         case 5: click(game, left + 90, 75); break; // Filter within Sound
         case 6:
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = "west"}));
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
            break;
         case 7: click(game, left + 85, 148); break; // Southwest
         case 8:
            REQUIRE(fw_audio_listener_room(g->audio) == 2); // Preview follows selection.
            click(game, 50, 374); // Camera is in the hall.
            break;
         case 9:
            REQUIRE(fw_audio_listener_room(g->audio) == 0);
            click(game, 144, 374); // Audition selected
            click(game, left + 807, 17); // Add menu
            break;
         case 10: click(game, left + 821, 114); break; // Acoustic volume
         case 11:
            REQUIRE(rooms->count == 6 && panel.dirty);
            click(game, 100, 102);
            break;
         case 12:
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = "Test booth"}));
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
            break;
         case 13:
            REQUIRE(!strcmp(rooms->volumes[5].name, "Test booth"));
            click(game, 96, 182); // Standard X size
            break;
         case 14:
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = "9"}));
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
            break;
         case 15:
            REQUIRE(rooms->volumes[5].size.x == 9);
            click(game, 110, 266); // Hall
            break;
         case 16:
            REQUIRE(rooms->volumes[5].reverb.decay == 1.55f && fw_audio_listener_room(g->audio) == 5);
            click(game, 136, 293); // Amount
            break;
         case 17:
         {
            fw_reverb_t p = rooms->volumes[5].reverb;
            REQUIRE(p.tail > 0 && p.tail < .61f && fabsf(p.reflections * .61f - p.tail * .41f) < .00001f);
            REQUIRE(p.decay == 1.55f && p.damping == .29f);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_KEY_Z, .ctrl = true})); // One undo restores both levels.
            break;
         }
         case 18:
            REQUIRE(rooms->volumes[5].reverb.reflections == .41f && rooms->volumes[5].reverb.tail == .61f);
            click(game, 75, 482); // Advanced
            break;
         case 19: click(game, 175, 563); break; // Reflections alone
         case 20:
            REQUIRE(rooms->volumes[5].reverb.reflections != .41f && rooms->volumes[5].reverb.tail == .61f);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_KEY_Z, .ctrl = true}));
            break;
         case 21: click(game, 75, 482); break; // Close Advanced
         case 22:
            REQUIRE(rooms->volumes[5].reverb.reflections == .41f);
            click(game, 152, 293); // Amount still works
            break;
         case 23:
            REQUIRE(rooms->volumes[5].reverb.reflections != .41f);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_KEY_Z, .ctrl = true})); // Shared undo
            break;
         case 24:
            REQUIRE(rooms->volumes[5].reverb.reflections == .41f);
            click(game, 72, 401); // Footstep
            break;
         case 25: click(game, 230, 374); break; // Dry
         case 26:
            REQUIRE(fw_audio_listener_room(g->audio) == -1);
            click(game, 231, panel.height - 43); // Remove
            break;
         case 27:
            REQUIRE(rooms->count == 5);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_KEY_Z, .ctrl = true}));
            break;
         case 28:
            REQUIRE(rooms->count == 6);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_KEY_Y, .ctrl = true})); // Redo
            break;
         case 29:
            REQUIRE(rooms->count == 5);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_KEY_Z, .ctrl = true}));
            break;
         case 30:
            REQUIRE(rooms->count == 6);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_KEY_S, .ctrl = true}));
            break;
         case 31:
            REQUIRE(!panel.dirty);
            click(game, left + 92, 74);
            break;
         case 32:
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = "Test booth"}));
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
            break;
         case 33: click(game, left + 92, 128); break;
         case 34: click(game, 146, 374); break;
         case 35:
            REQUIRE(fw_audio_listener_room(g->audio) == 5);
            REQUIRE(fw_game_tap_key(game, FW_KEY_F12));
            break;
         case 36:
            REQUIRE(!panel.open && !l->open);
            puts("F12 tags, filtered acoustic entities, inspector, preview, shared history and save passed");
            fw_game_exit(game, 0);
            break;
      }
      return;
   }
   if (!strcmp(mode, "control-graphs"))
   {
      float center = 288 - .5f * panel.width;
      switch (step++)
      {
         case 0: REQUIRE(fw_game_tap_key(game, FW_KEY_F12)); break;
         case 1: click(game, center, .5f * panel.height); break;
         case 2: REQUIRE(panel.selected && fw_game_tap_key(game, FW_KEY_G)); break;
         case 3: case 6: case 9: click(game, 288 - panel.width + 277, 54); break;
         case 4: case 10: click(game, center, 350); break;
         case 7: click(game, center, 460); break;
         case 12: REQUIRE(!panel.dirty); fw_game_exit(game, 0); break;
      }
      return;
   }
   if (!strcmp(mode, "collectible-edit"))
   {
      float center = 288 - .5f * panel.width;
      switch (step++)
      {
         case 0: REQUIRE(fw_game_tap_key(game, FW_KEY_F12)); break;
         case 1: click(game, center, .5f * panel.height); break;
         case 2:
            REQUIRE(l->inspector && panel.selected && !panel.dirty);
            REQUIRE(fw_game_tap_key(game, FW_KEY_G));
            break;
         case 3: click(game, center, 235); break; // Spawn Item card
         case 4: click(game, 288 - panel.width + 490, 54); break; // Compact
         case 5: click(game, center, 175); break; // Same card in compact view
         case 6: click(game, 200, 362); break; // grenville.reward velocity
         case 7:
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = "0.5 1 -0.25"}));
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
            break;
         // Return to World, select the owner and duplicate its entire graph.
         case 8: REQUIRE(fw_game_tap_key(game, FW_KEY_G)); break;
         case 9: click(game, center, .5f * panel.height); break;
         case 10: click(game, 64, panel.height - 42); break;
         case 11:
            REQUIRE(panel.dirty);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_KEY_S, .ctrl = true}));
            break;
         case 12:
            REQUIRE(!panel.dirty);
            fw_game_exit(game, 0);
            break;
      }
      return;
   }
   if (!strcmp(mode, "marker-pick"))
   {
      float left = 288 - panel.width;
      float center = 288 - .5f * panel.width;
      switch (step++)
      {
         case 0: REQUIRE(fw_game_tap_key(game, FW_KEY_F12)); break;
         case 1:
            click(game, left + 244, 17); // Open the personal layer.
            break;
         case 2:
            click(game, left + 49, panel.height - 43); // Unsaved local marker
            break;
         case 3:
            REQUIRE(panel.selected && panel.dirty);
            click(game, 269, 76); // Clear selection so the gizmo cannot claim the click
            break;
         case 4:
            REQUIRE(!panel.selected && panel.dirty);
            click(game, center, .5f * panel.height);
            break;
         case 5:
            REQUIRE(!panel.selected && panel.dirty);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_KEY_Z, .ctrl = true}));
            break;
         case 6:
            REQUIRE(!panel.dirty);
            click(game, center, .5f * panel.height);
            break;
         case 7:
            REQUIRE(l->inspector && panel.selected && !panel.dirty);
            click(game, 64, 130); // Entity tab if the interaction inspector is open
            break;
         case 8: click(game, 96, 156); break; // Position X
         case 9:
         {
            char x[32];
            snprintf(x, sizeof x, "%.5f", pickTarget.x + .125f);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = x}));
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
            break;
         }
         case 10:
            REQUIRE(panel.dirty);
            click(game, 269, 76); // Clear selection and try again in the open GLB
            break;
         case 11:
            REQUIRE(!panel.selected && panel.dirty);
            click(game, center, .5f * panel.height);
            break;
         case 12:
            REQUIRE(panel.selected && panel.dirty);
            click(game, 100, 102); // Name
            break;
         case 13:
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = "Picked marker"}));
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
            break;
         case 14:
            REQUIRE(panel.dirty);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_KEY_S, .ctrl = true}));
            break;
         case 15:
            REQUIRE(!panel.dirty);
            fw_game_exit(game, 0);
            break;
      }
      return;
   }
   if (!strcmp(mode, "scenery-edit"))
   {
      float left = 288 - panel.width;
      switch (step++)
      {
         case 0: REQUIRE(fw_game_tap_key(game, FW_KEY_F12)); break;
         case 1: click(game, left + 78, 17); break; // Map is active
         case 2: click(game, left + 72, 103); break; // Markers
         case 3:
            click(game, left + 80, 76);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = "Pine tree 01"}));
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
            break;
         case 4: click(game, left + 100, 148); break;
         case 5:
            REQUIRE(panel.selected);
            click(game, 96, 156); // Position X
            break;
         case 6:
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = "23.25"}));
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
            break;
         case 7:
            REQUIRE(panel.dirty);
            click(game, 100, 102);
            break;
         case 8:
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = "Trail pine"}));
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
            break;
         case 9: REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_KEY_S, .ctrl = true})); break;
         case 10:
            REQUIRE(!panel.dirty);
            fw_game_exit(game, 0);
            break;
      }
      return;
   }
   if (!strcmp(mode, "scenery-reload"))
   {
      int found = 0;
      for (int i = 0; i < g->level->lodge.nm; ++i)
      {
         Id id = g->level->fixed[g->level->lodge.meshNode[i]];
         REQUIRE(fw_entity_name(g->reg, id));
         if (!strcmp(fw_entity_name(g->reg, id), "Trail pine"))
         {
            REQUIRE(g->level->lodge.xyz[i].x == 23.25f && fw_box_get(g->reg, id)->center.x == 23.25f);
            REQUIRE(body(g, id) && fw_entity_position(g->reg, id).x == 23.25f);
            ++found;
         }
      }
      REQUIRE(found == 1);
      REQUIRE(!body(g, g->sim->grid.lamps[LAMP_HALL + 1]));
      int checked = 0;
      for (unsigned i = 1; i <= g->map->count; ++i)
      {
         Id id = g->level->fixed[i];
         const char *name = fw_entity_name(g->reg, id);
         if (!name || (strcmp(name, "Fern bush 01") && strcmp(name, "Floorboard 01")))
            continue;
         bool solid = !strcmp(name, "Fern bush 01");
         V origin = v(solid ? 37 : 38, 16, 0);
         fw_ray_hit_t hit = fw_physics_ray_fixed(g->level->world, origin, up(-1), 2);
         REQUIRE(body(g, id) && hit.body == (solid ? body(g, id) : NULL));
         ++checked;
      }
      REQUIRE(checked == 2);
      puts("F12 pine edits survived restart and map bodies respected solid, sensor and none");
      fw_game_exit(game, 0);
      return;
   }
   if (!strcmp(mode, "interaction-edit"))
   {
      switch (step++)
      {
         case 0: REQUIRE(fw_game_tap_key(game, FW_KEY_F12)); break;
         case 1: click(game, 211, 48); break; // Inspector
         case 2:
            REQUIRE(l->inspector);
            click(game, 288 - panel.width + 80, 76);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = "action=Start wave"}));
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
            break;
         case 3: click(game, 288 - panel.width + 100, 148); break; // Controls → button
         case 4:
            REQUIRE(panel.selected);
            click(game, 265, 417); // Enable Hit alongside Input.
            break;
         case 5:
            REQUIRE(panel.dirty);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_KEY_S, .ctrl = true}));
            break;
         case 6:
            REQUIRE(!panel.dirty && !g->map->actions[CONTROL_BUTTON][0].hit);
            click(game, 288 - panel.width + 244, 17); // Return to local markers.
            break;
         case 7:
            REQUIRE(!panel.selected && !panel.dirty);
            REQUIRE(fw_game_tap_key(game, FW_KEY_F12));
            break;
         case 8: fw_game_exit(game, 0); break;
      }
      return;
   }
   if (!strcmp(mode, "interaction-hit"))
   {
      // The private map places the first spawn in front of the button's solid.
      if (!step++)
      {
         REQUIRE(g->sim->m.phase == PREP && g->map->actions[CONTROL_BUTTON][0].hit);
         g->sim->yaw = PI / 2;
         g->sim->pitch = -.55f;
         REQUIRE(fw_game_tap(game, FIRE_GUN));
      }
      else if (g->sim->m.phase == WAVE)
      {
         REQUIRE(self(g)->shots == 1 && g->sim->m.wave == 1);
         puts("The F12 Hit trigger started a wave on a confirmed shot");
         fw_game_exit(game, 0);
      }
      else
         REQUIRE(step < 30);
      return;
   }
   if (!strcmp(mode, "panel"))
   {
      switch (step++)
      {
         case 0:
            REQUIRE(fw_game_tap_key(game, FW_KEY_F12));
            break;
         case 1:
            click(game, 288 - panel.width + 244, 17); // Personal marker layer
            break;
         case 2:
         {
            REQUIRE(l->open && !l->inspector && panel.open);
            float x = (panel.width - panel.right + 157.5f) * panel.scale;
            float y = 315 * panel.scale;
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){
                .kind = FW_INPUT_DOWN, .key = FW_MOUSE_LEFT, .x = x, .y = y}));
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_MOVE, .x = x / 2, .y = y}));
            break;
         }
         case 3:
         {
            REQUIRE(l->drag && l->draft.moon == 0);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_FOCUS_LOST}));
            break;
         }
         case 4:
            REQUIRE(!l->drag);
            click(game, 288 - panel.width + 49, panel.height - 43);  // Blank marker
            break;
         case 5:
            REQUIRE(l->inspector && panel.selected && panel.dirty);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_KEY_S, .ctrl = true}));
            break;
         case 6:
            REQUIRE(!panel.dirty && l->hasLocal && l->saved.moon == 0);
            click(game, 66, 49);
            click(game, 140, 146);
            click(game, 130, 184);
            break;
         case 7:
            REQUIRE(!l->inspector && l->page == LIGHT_LAMPS);
            REQUIRE(fabsf(len(sub(panel.eye, l->draft.lamps[l->selected].position)) - 3) < .001f);
            REQUIRE(fw_game_tap_key(game, FW_KEY_F12));
            break;
         case 8:
            REQUIRE(!l->open && !l->releaseInput);
            puts("Lighting drag, focus loss, marker selection, joint save and lamp framing passed");
            fw_game_exit(game, 0);
            break;
      }
      return;
   }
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
            REQUIRE(fw_game_tap_key(game, FW_KEY_F12));
            break;
         case 1:
            REQUIRE(l->open && panel.open);
            click(game, 215, panel.height - 89);  // Load a legacy personal save.
            click(game, 186.25f, 215);            // Set powered brightness to 3.
            click(game, 236, 146);                // Edit the center lamp on the Power page.
            click(game, 63, 222);
            click(game, 65, 257);
            click(game, 157.5f, 296);
            click(game, 242, 106);                // Preview blackout while publishing.
            click(game, 210, panel.height - 54);
            break;
         case 2:
            REQUIRE(l->mapHash && l->saved.ambient[1] == 3 && l->map.moon == 2);
            REQUIRE(!lighting_powered(g) && g->sim->m.power == 0);
            click(game, 50, 146);
            click(game, 157.5f, 315);
            click(game, 100, 215);
            click(game, 40, panel.height - 89);  // Defaults restores the published map.
            REQUIRE(fw_game_tap_key(game, FW_KEY_F12));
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
   REQUIRE(!strcmp(mode, "edit"));
   if (step > 0 && step < 14)
      REQUIRE(panel.open && l->open && g->sim->now == tick && g->sim->m.power == 0);
   float mid = 157.5f;  // Center of a slider in the default 288-unit dock.
   switch (step++)
   {
      case 0:
         REQUIRE(!l->open && ambient == .132f && playing(g));
         tick = g->sim->now;
         REQUIRE(fw_game_tap_key(game, FW_KEY_F12));
         break;
      case 1:
         REQUIRE(!l->inspector && lighting_powered(g) && l->mapHash);
         click(game, mid, 215);
         click(game, mid, 315);
         click(game, 128.75f, 347);
         break;
      case 2:
         REQUIRE(l->preview == GRID_ON && ambient == .132f * 2 && l->draft.moon == 2 && density == .89f * .5f);
         click(game, mid, 247);
         break;
      case 3:
         REQUIRE(!lighting_powered(g) && ambient == .018f * 2);
         fw_light_values_t light;
         REQUIRE(g->sim->grid.powered && fw_light_get(g->reg, g->sim->grid.lamps[1], &light));
         REQUIRE(light.effective.enabled && light.effective.light.intensity == l->map.lamps[1].intensity);
         click(game, mid, 418);
         click(game, 140, 146);
         break;
      case 4:
         REQUIRE(l->page == LIGHT_LAMPS && lighting_powered(g) && l->draft.fog[0].x > .2f);
         click(game, mid, 224);
         click(game, mid, 314);
         click(game, mid, 418);
         break;
      case 5:
         REQUIRE(l->draft.lamps[1].position.y == 7.5f && intensity > 3 && l->saved.moon == 1);
         REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_KEY_S, .ctrl = true}));
         break;
      case 6:
         REQUIRE(l->saved.moon == 2 && l->saved.lamps[1].intensity == 4);
         click(game, 34, panel.height - 89);  // Defaults
         break;
      case 7:
         REQUIRE(l->draft.moon == 1 && l->saved.moon == 2);
         click(game, 140, panel.height - 89);  // Revert
         click(game, 213, 49);
         break;
      case 8:
         REQUIRE(l->draft.moon == 2 && l->inspector);
         click(game, 66, 49);
         click(game, 242, 106);
         break;
      case 9:
         REQUIRE(!l->inspector && !lighting_powered(g));
         click(game, 115, 106);                    // Power on
         click(game, 288 - panel.width + 60, 76);  // First entry in the lamp list
         break;
      case 10:
         REQUIRE(l->selected == 0 && lighting_powered(g));
         click(game, mid, 254);               // Radius
         click(game, 55, panel.height - 54);  // Save locally
         break;
      case 11:
         REQUIRE(l->saved.lamps[0].radius >= 16);
         click(game, 129, 284);
         click(game, 236, 146);  // Power
         click(game, 63, 222);   // Always on
         click(game, 65, 257);   // Shadows
         click(game, 214, 257);  // Disable grid flicker
         click(game, mid, 296);  // Pulse
         REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_KEY_S, .ctrl = true}));
         break;
      case 12:
         REQUIRE(l->saved.lamps[0].position.x < -20 && l->page == LIGHT_POWER && l->previewTime > 0);
         REQUIRE(!l->saved.lamps[0].grid && l->saved.lamps[0].shadows && !l->saved.lamps[0].flicker);
         REQUIRE(l->saved.lamps[0].pulse == .5f);
         click(game, 34, panel.height - 89);
         click(game, 242, 106);
         break;
      case 13:
         REQUIRE(l->draft.moon == 1 && l->saved.moon == 2 && !lighting_powered(g));
         REQUIRE(fw_game_tap_key(game, FW_KEY_F12));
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
bool test_window_capture(fw_game_window_t *window, bool enabled)
{
   return !enabled && fw_window_capture(window, false);
}

int check_probes(fw_game_display_t *, const fw_game_config_t *, const fw_game_module_t *, const void *);
int bench_gtao(fw_game_display_t *, const fw_game_config_t *, const fw_game_module_t *, const void *);
void shared_test_setup(fw_game_module_t *module);
void replay_test_setup(fw_game_module_t *module, const char *scenario);
int test_run_on_display(fw_game_display_t *display, const fw_game_config_t *config, const fw_game_module_t *module, const void *launch)
{
   mode = getenv("GREN_EDITOR_TEST");
   const char *replay = getenv("GREN_REPLAY_TEST");
   REQUIRE(getenv("XDG_DATA_HOME") && getenv("FW_TEST_OFFSCREEN"));
   if (getenv("GREN_PROBES"))
      return check_probes(display, config, module, launch);
   if (getenv("GREN_GTAO_BENCH"))
      return bench_gtao(display, config, module, launch);
   if (getenv("GREN_GROUND_TEST"))
   {
      void ground_test_setup(fw_game_module_t *);
      fw_game_module_t test = *module;
      fw_game_config_t options = *config;
      options.offscreen = options.fixed_frame = true;
      ground_test_setup(&test);
      return fw_game_run_on_display(display, &options, &test, launch);
   }
   if (getenv("GREN_SHARED_TEST"))
   {
      fw_game_module_t shared = *module;
      shared_test_setup(&shared);
      return fw_game_run_on_display(display, config, &shared, launch);
   }
   REQUIRE(replay || (mode && getenv("GREN_EDITOR_ROOT")));
   fw_game_module_t test = *module;
   test.editor_panel = observe_panel;
   test.presented = presented;
   test.build_scene = scene;
   if (module->editor_build_map)
      test.editor_build_map = scene;
   fw_game_config_t options = *config;
   options.offscreen = true;
   // Offscreen presentation has no vsync. Advance one tick per scripted frame.
   options.fixed_frame = true;
   if (replay)
   {
      test = *module;
      replay_test_setup(&test, replay);
      if (!strcmp(replay, "host-live"))
         options.recording.checkpoint_seconds = 1;
   }
   else if (!strcmp(mode, "collectible") || !strcmp(mode, "control-no-reward"))
   {
      game_update = module->fixed_update;
      test.fixed_update = collectible_update;
      test.presented = NULL;
   }
   else if (!strcmp(mode, "hands"))
   {
      game_update = module->fixed_update;
      test.fixed_update = hands_update;
      test.overlay = hands_overlay;
   }
   return fw_game_run_on_display(display, &options, &test, launch);
}
