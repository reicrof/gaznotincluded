#include "grenville.h"

// One shared gust drives the snow, wind bed, and drifting banks. No gameplay
// state depends on a particular camera, shader, sound device or random draw.
float gust(float t)
{
   float wave = .5f + .5f * sinf(.41f * t + .78f * sinf(.19f * t));
   return wave * wave * (.72f + .28f * cosf(1.37f * t));
}
static fw_volume_t bank(const App *g, const char *name, V center, V size, float strength)
{
   fw_volume_t fog = fw_volume_fog(center, size);
   const LightSettings *settings = lighting_current(g);
   bool lit = lighting_powered(g);
   fog.shape = FW_VOLUME_BOX;
   fog.shader = g->mist;
   fog.name = name;
   fog.sampling = (fw_volume_sampling_t){3, 8, 1.8f};
   fog.tint = mul(settings->fog[lit], lit ? 1.45f : .64f);
   fog.extinction = strength * settings->density;
   fog.sun_scattering = .011f * settings->density;
   fog.spot_scattering = .36f;
   return fog;
}

void atmosphere(const fw_scene_context_t *ctx, fw_scene_draw_t *scene)
{
   const App *g = ctx->state;
   const Match *m = &g->sim->m;
   float t = (g->sim->now + ctx->alpha) * DT, wind = gust(t);
   // The renderer takes the first FW_MAX_VISIBLE_VOLUMES in view.
   // Give the closest grenade fields priority. Particles remain on every field.
   fw_volume_t *list = fw_alloc_push_struct_array(ctx->frame, fw_volume_t, FIELDS + 18);
   int n = 0;
   V viewer = ctx->view->camera.eye;
   for (int i = 0; i < FIELDS; i++)
   {
      const Field *f = m->area + i;
      if (!f->type || m->phase < PREP || m->phase > BREAK)
         continue;
      bool smoke = f->type == SMOKE;
      fw_volume_t plume =
          fw_volume_smoke(add(f->pos, up(smoke ? 1.15f : 1.7f)), smoke ? v(3.8, 2.75, 3.8) : v(1.31, 2.05, 1.31));
      // The sort below changes as the camera moves. Keep F12 edits with the field.
      char *name = fw_alloc_push_uninit(ctx->frame, 32);
      snprintf(name, 32, "%s %d", smoke ? "Grenade smoke" : "Fire plume", i + 1);
      plume.name = name;
      plume.sampling = (fw_volume_sampling_t){.max_samples = 8};
      plume.extinction = (smoke ? 2.45f : .72f) * clamp(f->time * 1.35f, .02f, 1);
      plume.tint = smoke ? v(.111, .148, .18) : v(.062, .045, .042);
      plume.params[0] = smoke ? .44f : .94f;
      plume.params[2] = .12f;
      plume.params[3] = i * 1.7f;
      plume.spot_scattering = .16f;
      int j = n++;
      float d = len(sub(plume.center, viewer));
      while (j > 0 && len(sub(list[j - 1].center, viewer)) > d)
      {
         list[j] = list[j - 1];
         j--;
      }
      list[j] = plume;
   }
   V moon = scene->environment->sun.direction;
   // The wind moves the density inside the banks. Keep their edges away
   // from the lodge and feather the overlap out in the trees.
   for (int side = -1; side <= 1; side += 2)
   {
      // A little suspended snow above the ground fog catches each moving
      // porch light. Its cone and shadows come from the actual lamp.
      fw_volume_t porch = bank(g, side < 0 ? "North porch" : "South porch",
                               v(0, 1.5f, 21.5f * side), v(19, 3.6f, 6.3f), .068f + .035f * wind);
      // Keep more samples across the moving searchlight cones.
      porch.sampling = (fw_volume_sampling_t){4, 8, 1.5f};
      porch.params[0] = .10f;
      porch.spot_scattering = .65f;
      list[n++] = porch;
      list[n++] = bank(g, side < 0 ? "West bank" : "East bank",
                       v(33 * side, .72f, 0), v(14.9f, 2.45f, 42), .076f + .032f * wind);
      list[n++] = bank(g, side < 0 ? "North bank" : "South bank",
                       v(0, .72f, 35 * side), v(43, 2.45f, 13.5f), .072f + .032f * wind);
   }
   fw_volume_t hearth = fw_volume_smoke(v(-6.10, 1.47, 0), v(.66, 1.46, 1.31));
   hearth.name = "Hearth smoke";
   hearth.extinction = .49;
   hearth.tint = v(.125, .079, .053);
   hearth.emission = v(.049, .016, .001);
   list[n++] = hearth;
   if (lighting_powered(g) && (m->power == POWER_RESTORED || (g->lighting.open && g->lighting.preview == GRID_ON)))
   {
      fw_volume_t steam = fw_volume_steam(v(4.05, 2.19, -22.28), v(.65, 1.46, .66));
      steam.name = "Generator steam";
      steam.extinction = .81;
      steam.tint = v(.38, .48, .63);
      steam.params[2] = .22f;
      list[n++] = steam;
   }
   // Moonlight through the south openings. The sun shadow map blocks
   // the beams beneath solid timbers, eaves, furniture, and shutters.
   for (int i = -1; i <= 1; i++)
   {
      fw_volume_t shaft = fw_volume_shaft(v(i * 12, 3.05, 15.25), moon, 2.99f, i ? 1.91f : 2.42f, 0);
      shaft.name = i < 0 ? "West moonbeam" : i > 0 ? "East moonbeam" : "Center moonbeam";
      shaft.sampling = (fw_volume_sampling_t){.max_samples = 8};
      shaft.sun_scattering = .23f;
      list[n++] = shaft;
   }
   fw_volume_t chimney = fw_volume_smoke(v(-6.5, 10.97, 0), v(1.26, 2.4, 1.46));
   chimney.name = "Chimney smoke";
   chimney.tint = v(.087, .121, .177);
   chimney.params[2] = .4f + .48f * wind;
   list[n++] = chimney;
   scene->volumes = (fw_volume_draw_t){list, n, t};
}

// Guests do not simulate the host world. Bind only its static architecture
// so the spatial mixer can still muffle sounds across doors and floors.
void guest_acoustics(App *g, bool active)
{
   if (g->acousticWorld)
   {
      fw_audio_configure_occlusion(g->audio, NULL, NULL);
      fw_physics_destroy(g->acousticWorld);
      fw_alloc_tmp_end(&g->acousticScope);
      g->acousticWorld = NULL;
   }
   if (!active || !g->audio)
      return;
   g->acousticScope = fw_alloc_tmp_begin(g->game->level);
   g->acousticWorld = fw_physics_create(g->game->level);
   for (int i = 0; i < g->level->lodge.ns; i++)
   {
      Wall w = g->level->lodge.solid[i];
      fw_physics_box(g->acousticWorld, w.p, w.sz, w.tilt, false);
   }
   fw_audio_configure_occlusion(g->audio, g->acousticWorld, NULL);
}

// Keep playback phase through volume and pitch changes. An inactive
// layer can resume during its release, or acquire a new slot afterwards.
static void layer(App *g, fw_audio_playback_t *id, int bus, int clip, V position, float reach,
                  bool active, float gain, unsigned fade, float pitch)
{
   if (!active)
   {
      if (*id && !fw_audio_fade_stop(g->audio, *id, fade))
         *id = 0;
      return;
   }
   if (*id && fw_audio_position(g->audio, *id, position) && fw_audio_voice_gain(g->audio, *id, gain, fade))
   {
      if (pitch)
         fw_audio_voice_pitch(g->audio, *id, pitch, fade);
      return;
   }
   if (g->sounds[clip])
   {
      *id = fw_audio_play_at(g->audio, bus, g->sounds[clip],
                             (fw_audio_source_t){.position = position, .min_distance = reach, .loop = true, .pitch = pitch});
      if (*id)
         fw_audio_voice_gain(g->audio, *id, gain, fade);
   }
}

// Match the lodge's exterior, central hall and four side rooms. Distance
// attenuation and obstruction by the actual walls remain the mixer's job.
static int lodge_room(V p)
{
   if (fabsf(p.x) > 18 || fabsf(p.z) > 15)
      return 0;
   if (fabsf(p.x) <= 7.4f)
      return 1;
   return 2 + (p.x > 0) * 2 + (p.z > 0);
}

// Choose the volume buffer for the submitted camera, including review.
// A console override takes precedence until the automatic setting is restored.
void atmosphere_resolution(fw_game_t *game, const fw_view_t *view)
{
   App *g = game->state;
   bool reduce = view->viewport.width * view->viewport.height >= 1920.f * 1080.f && !lodge_room(view->camera.eye);
   if (reduce == g->exteriorVolumes)
      return;
   fw_volume_resolution_t previous = g->exteriorVolumes ? FW_VOLUME_QUARTER : FW_VOLUME_HALF;
   if (fw_renderer_volume_resolution(game->renderer) == previous &&
       fw_renderer_set_volume_resolution(game->renderer, reduce ? FW_VOLUME_QUARTER : FW_VOLUME_HALF))
      g->exteriorVolumes = reduce;
}

static void motor_sound(App *g, App *scene)
{
   const Quad *q = &scene->sim->m.bike;
   bool active = playing(scene) && (q->seats[0] || fabsf(q->speed) > .5f);
   float rpm = clamp((fabsf(q->speed) - 1.f) / 10.f, 0, 1);
   float gain = (q->seats[0] ? .29f : .08f) + .27f * rpm;
   float load = q->powering ? 1 : 0;
   const int clips[] = {S_MOTOR, S_IDLE, S_REV, S_COAST, S_TIRES};
   const float targets[] = {
       gain * load * (1 - rpm),
       gain * (1 - load) * (1 - rpm),
       gain * load * rpm,
       gain * (1 - load) * rpm,
       .38f * q->slip};
   _Static_assert(COUNT(clips) == MOTOR_LAYERS && COUNT(targets) == MOTOR_LAYERS, "One loop per motor layer");
   // Let the two motor recordings crossfade as they rev. Tire slip is
   // independent of engine speed and keeps its recorded pitch.
   float pitch = .85f + rpm * .45f;
   for (int i = 0; i < MOTOR_LAYERS; i++)
      layer(g, &g->motor[i], VEHICLE_BUS, clips[i], q->pos, 3, active, targets[i], active ? 110 : 280,
            i == MOTOR_LAYERS - 1 ? 0 : pitch);
}

void landscape_sound(App *g, App *scene, V listener)
{
   motor_sound(g, scene);
   int room = lodge_room(listener);
   float wind = (room ? .027f : .29f) * (.72f + gust(scene->sim->time) * .28f);
   fw_audio_voice_gain(g->audio, g->wind, wind, 620);
   fw_audio_voice_gain(g->audio, g->bed, room ? .15f : .035f, 580);
   layer(g, &g->hearth, AMBIENCE_BUS, S_FIRE, v(-6, .98f, 0), 1, true, room == 1 ? .26f : .12f, 260, 0);

   // The front of the generator is a fixed collider. Emit just in front
   // of it so the casing doesn't occlude the motor from the entrance.
   bool powered = scene->sim->grid.powered;
   layer(g, &g->generator, AMBIENCE_BUS, S_IDLE, add(g->map->controls[CONTROL_GENERATOR], v(0, .25f, .75f)), 3, playing(scene),
         powered ? (room ? .14f : .31f) : 0, powered ? 900 : 850, powered ? 1.f : .5f);

   for (int i = 0; i < FIELDS; i++)
   {
      const Field *fire = &scene->sim->m.area[i];
      bool burning = playing(scene) && fire->type == FIRE;
      float level = lodge_room(fire->pos) == room ? .5f : .32f;
      // Burn down over the final two seconds. A despawn or state change
      // still gets a short release even when no final timer arrived.
      layer(g, &g->flames[i], AMBIENCE_BUS, S_FIRE, add(fire->pos, up(.3f)), 2, burning,
            level * clamp(fire->time * .5f, 0, 1), burning ? 100 : 180, 0);
   }
}

static void step_sound(App *g, App *scene, int id, V pos, int player)
{
   if (g == scene)
   {
      record_sound(g, id, pos);
      if (g->reviewAudio.active)
         return;
   }
   if (player == scene->input.me && !scene->thirdPerson)
      local_sound(g, id);
   else
      world_sound(g, id, pos);
}

static bool wood_floor(const Level *level, V p)
{
   if (!level->lodge.coverNode)
      return lodge_room(p) != 0;
   fw_surface_layer_t layer = ground_layer(level);
   return !fw_surface_contains(&layer, p);
}

void movement_sound(App *g, App *scene)
{
   Simulation *s = scene->sim;
   for (int i = 0; i < MAXP + ENEMIES; i++)
   {
      Gait *stride = s->gait + i;
      if (i < MAXP && stride->landing == .24f)
      {
         V pos = s->m.player[i].pos;
         bool second = scene->landings[i]++ & 1;
         int id = wood_floor(scene->level, pos) ? (second ? S_LAND_WOOD_B : S_LAND_WOOD)
                                     : (second ? S_LAND_SNOW_B : S_LAND_SNOW);
         step_sound(g, scene, id, add(pos, up(-.73f)), i);
      }
      int phase = stride->stride >= PI;
      if (phase == stride->foot)
         continue;
      stride->foot = phase;
      // The landing already supplies both foot contacts on touchdown.
      if (stride->weight < .23f || stride->air > .3f || stride->landing > .12f)
         continue;
      if (i < MAXP)
      {
         Player *p = s->m.player + i;
         if (!p->in || !p->hp || p->seat)
            continue;
         static const int wood[] = {S_WOOD_0, S_WOOD_1, S_WOOD_2, S_WOOD_3};
         static const int snow[] = {S_SNOW_0, S_SNOW_1, S_SNOW_2, S_SNOW_3};
         int take = scene->steps[i]++ % 4;
         int id = wood_floor(scene->level, p->pos) ? wood[take] : snow[take];
         step_sound(g, scene, id, add(p->pos, up(-.73f)), i);
      }
      else
      {
         Robot *r = s->m.enemy + i - MAXP;
         if (!r->hp || r->kind == DRONE)
            continue;
         int id = r->kind == HEAVY ? S_HEAVY : phase ? S_BOT_RIGHT : S_BOT_LEFT;
         step_sound(g, scene, id, add(r->pos, up(.22f - botHeight(r->kind) * .5f)), -1);
      }
   }
}
