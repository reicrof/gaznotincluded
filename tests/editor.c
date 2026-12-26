// Only the test executable installs this presented callback. Route synthetic
// input through Fieldwork and inspect what the game actually hands to the renderer.
#include <SDL3/SDL.h>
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
// Copy values only. The SDK lends the panel, canvas and camera during the callback.
static struct {
   bool open, selected, dirty;
   float width, height, scale, right;
   V eye;
} panel;

static bool observe_panel(fw_game_t *game, fw_editor_panel_t *e)
{
   App *g = game->state;
   bool handled = !g->opts.characters && lighting_panel(game, e);
   if (e->phase == FW_EDITOR_PANEL_OPEN || e->phase == FW_EDITOR_PANEL_CLOSE)
      panel.open = e->phase == FW_EDITOR_PANEL_OPEN;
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
static void preview_editor(fw_game_t *game);
// Collect identities from the submitted batches after sorting by mesh.
// Unowned scenery and purely visual effects deliberately carry zero.
static void check_owners(const App *g, const fw_scene_draw_t *scene)
{
   const Simulation *s = g->sim;
   REQUIRE(s->lodge.doors == 2 + (step - 1) / 4 && s->m.power == (step - 1) % 4);
   REQUIRE(!scene->rigid[0].entities);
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
         if (!id.value)
            continue;
         const LodgeProp *prop = fw_component_read(g->reg, id, furniture);
         if (prop)
         {
            REQUIRE(s->furn[prop->slot].id.value == id.value && (prop->kind == LOG) == !batch);
            props[prop->slot] = true;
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
   REQUIRE(robots[0] && drone && atv && gun && core);
}

static void next_scene(App *g)
{
   if (step == 12)
   {
      puts("Live draw IDs passed for three lodge layouts and four grid stages");
      fw_game_exit(g->game, 0);
      return;
   }
   if (step % 4 == 0)
   {
      lobby(g);
      Match *m = &g->sim->m;
      int count = 3 + step / 4 * 3;
      for (int i = 1; i < count; ++i)
         m->player[i] = (Player){.joined = 1, .in = 1, .avatar = i % 3, .role = SUPPORT};
      start(g);
      begin_wave(g);
      m->enemy[1].kind = DRONE;
      REQUIRE(drop_item(g, equip(M4), v(-1, .5, 1), ZERO, -1, false));
      REQUIRE(drop_item(g, equip(CORE), v(1, .5, 1), ZERO, -1, false));
      sync_actors(g);
   }
   grid_set_stage(g, step++ % 4);
}


static void scene(const fw_scene_context_t *ctx, fw_scene_draw_t *scene)
{
   const App *g = ctx->state;
   REQUIRE(!SDL_GetKeyboardFocus() && !SDL_GetMouseFocus() && !SDL_GetGrabbedWindow());
   REQUIRE(!fw_window_captured(g->game->window));
   draw(ctx, scene);
   if (step && !strcmp(mode, "entities"))
      check_owners(g, scene);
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
   if (g->opts.characters && panel.open && ++tick % 2 == 0)
      preview_editor(g->game);
   ambient = scene->environment->ambient.x;
   density = scene->environment->fog_strength;
   if (g->opts.offline && panel.open && panel.scale > 0 && ++editorFrames % 2 == 0)
      presented(g->game, (fw_frame_info_t){0});
}

static void click(fw_game_t *game, float x, float y)
{
   REQUIRE(fw_game_click(game, (panel.width - 288 + x) * panel.scale, y * panel.scale));
}

static void preview_editor(fw_game_t *game)
{
   App *g = game->state;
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
         click(game, 288 - panel.width + 505, 16);
         break;
      case 4:
         REQUIRE(g->preview.playing);
         click(game, 140, 55);
         break;
      case 5:
         REQUIRE(g->inspected == 1);
         click(game, 205, 110);
         break;
      case 6:
         REQUIRE(g->previewAngle > 0);
         click(game, 140, 140);
         break;
      case 7:
         REQUIRE(g->previewAngle == 0);
         break;
      case 12:
         REQUIRE(g->preview.time > 0);
         REQUIRE(fw_game_tap_key(game, FW_KEY_F12));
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
fw_ik_result_t test_solve_two_bone(fw_pose_t *pose, fw_ik_binding_t chain, fw_ik_target_t target)
{
   fw_ik_result_t result = fw_pose_solve_two_bone(pose, chain, target);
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
   Id player = g->sim->pawn[g->sim->me];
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
   if (g->sim->now < 8)
      return;
   if (!strcmp(mode, "entities"))
   {
      next_scene(g);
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
         case 13:
            REQUIRE(!g->preview.active && !panel.open);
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
   if (!strcmp(mode, "interaction-edit"))
   {
      switch (step++)
      {
         case 0: REQUIRE(fw_game_tap_key(game, FW_KEY_F12)); break;
         case 1: click(game, 288 - panel.width + 100, 17); break; // Local layer → Edit GLB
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
            click(game, 168, 17);
            break;
         case 6:
            REQUIRE(!panel.dirty && !g->map->actions[CONTROL_BUTTON][0].hit);
            click(game, 288 - panel.width + 100, 17); // Return to local markers.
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
         {
            REQUIRE(l->open && !l->inspector && panel.open);
            float x = (panel.width - panel.right + 157.5f) * panel.scale;
            float y = 315 * panel.scale;
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){
                .kind = FW_INPUT_DOWN, .key = FW_MOUSE_LEFT, .x = x, .y = y}));
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_MOVE, .x = x / 2, .y = y}));
            break;
         }
         case 2:
         {
            REQUIRE(l->drag && l->draft.moon == 0);
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_FOCUS_LOST}));
            break;
         }
         case 3:
            REQUIRE(!l->drag);
            click(game, 288 - panel.width + 49, panel.height - 43);  // Blank marker
            break;
         case 4:
            REQUIRE(l->inspector && panel.selected && panel.dirty);
            click(game, 168, 17);  // Toolbar Save
            break;
         case 5:
            REQUIRE(!panel.dirty && l->hasLocal && l->saved.moon == 0);
            click(game, 66, 49);
            click(game, 140, 146);
            click(game, 130, 184);
            break;
         case 6:
            REQUIRE(!l->inspector && l->page == LIGHT_LAMPS);
            REQUIRE(fabsf(len(sub(panel.eye, l->draft.lamps[l->selected].position)) - 3) < .001f);
            REQUIRE(fw_game_tap_key(game, FW_KEY_F12));
            break;
         case 7:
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
         click(game, 168, 17);  // Toolbar Save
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

void replay_test_setup(fw_game_module_t *module, const char *scenario);
int test_run_on_display(fw_game_display_t *display, const fw_game_config_t *config, const fw_game_module_t *module, const void *launch)
{
   mode = getenv("GREN_EDITOR_TEST");
   const char *replay = getenv("GREN_REPLAY_TEST");
   REQUIRE(getenv("XDG_DATA_HOME") && getenv("FW_TEST_OFFSCREEN"));
   REQUIRE(replay || (mode && getenv("GREN_EDITOR_ROOT")));
   fw_game_module_t test = *module;
   test.editor_panel = observe_panel;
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
      if (!strcmp(replay, "host-live"))
         options.recording.checkpoint_seconds = 1;
   }
   else if (!strcmp(mode, "hands"))
   {
      game_update = module->fixed_update;
      test.fixed_update = hands_update;
      test.overlay = hands_overlay;
   }
   return fw_game_run_on_display(display, &options, &test, launch);
}
