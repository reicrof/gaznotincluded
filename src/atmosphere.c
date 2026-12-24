#include "grenville.h"

// One shared gust drives the snow, wind bed, and drifting banks. No gameplay
// state depends on a particular camera, shader, sound device or random draw.
float gust(float t)
{
   float wave = .5f + .5f * sinf(.41f * t + .78f * sinf(.19f * t));
   return wave * wave * (.72f + .28f * cosf(1.37f * t));
}
static fw_volume_t bank(const App *g, V center, V size, float strength)
{
   fw_volume_t fog = fw_volume_fog(center, size);
   const LightSettings *settings = lighting_current(g);
   int lit = lighting_powered(g);
   V delta = sub(settings->fog[lit], lighting_defaults.fog[lit]);
   fog.tint = add(v(.122f, .205f, .322f), delta);
   fog.extinction = strength * settings->density;
   fog.sun_scattering = .036f * settings->density;
   return fog;
}

void atmosphere(const fw_scene_context_t *ctx, fw_scene_draw_t *scene)
{
   const App *g = ctx->state;
   const Match *m = &g->m;
   float t = (g->now + ctx->alpha) * DT, wind = gust(t);
   // The renderer culls to ten visible volumes in submission order.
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
      plume.extinction = (smoke ? 2.45f : .72f) * clamp(f->time * 1.35f, .02f, 1);
      plume.tint = smoke ? v(.111, .148, .18) : v(.062, .045, .042);
      plume.params[0] = smoke ? .44f : .94f;
      plume.params[2] = .12f;
      plume.params[3] = i * 1.7f;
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
   for (int j = -1; j <= 1; j += 2)
   {
      fw_volume_t fog = bank(g, v(1.8f * sinf(.23f * t + j), .49f, j * 19.3f), v(9, .96, 3.8), .10f + .045f * wind);
      fog.shader = FW_VOLUME_PLUME;
      fog.params[0] = .085f;
      fog.params[1] = 1.18f;
      fog.params[2] = .41f;
      fog.params[3] = j * 3.f;
      fog.extinction *= 1.85f;
      list[n++] = fog;
   }
   fw_volume_t hearth = fw_volume_smoke(v(-6.10, 1.47, 0), v(.66, 1.46, 1.31));
   hearth.extinction = .49;
   hearth.tint = v(.125, .079, .053);
   hearth.emission = v(.049, .016, .001);
   list[n++] = hearth;
   if (lighting_powered(g) && (m->power == 3 || (g->lighting.open && g->lighting.preview == GRID_ON)))
   {
      fw_volume_t steam = fw_volume_steam(v(4.05, 2.19, -22.28), v(.65, 1.46, .66));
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
      shaft.sun_scattering = .23f;
      list[n++] = shaft;
   }
   for (int side = -1; side <= 1; side += 2)
   {
      float drift = 2.7f * sinf(.17f * t + side);
      list[n++] = bank(g, v(27 * side, .6f, drift), v(7.5, 1.75, 29), .077f + .038f * wind);
      list[n++] = bank(g, v(drift, 1.16f, 31 * side), v(32, 2.36, 8), .086f + .036f * wind);
   }
   fw_volume_t chimney = fw_volume_smoke(v(-6.5, 10.97, 0), v(1.26, 2.4, 1.46));
   chimney.tint = v(.087, .121, .177);
   chimney.params[2] = .4f + .48f * wind;
   list[n++] = chimney;
   for (int i = -1; i <= 1; i += 2)
   {
      fw_volume_t shaft = fw_volume_shaft(v(i * 9.3, 9, 26.0), moon, 8.94, 2.9f, 0);
      shaft.sun_scattering = .25f;
      list[n++] = shaft;
   }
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
      fw_alloc_release(g->acousticArena);
      g->acousticWorld = NULL;
      g->acousticArena = NULL;
   }
   if (!active || !g->audio)
      return;
   g->acousticArena = fw_alloc_create("Lodge audio", 32u << 20, 0);
   g->acousticWorld = fw_physics_create(g->acousticArena);
   for (int i = 0; i < g->lodge.ns; i++)
   {
      Wall w = g->lodge.solid[i];
      fw_physics_box(g->acousticWorld, w.p, w.sz, w.tilt, false);
   }
   fw_audio_configure_occlusion(g->audio, g->acousticWorld, NULL);
}

static void footfall(App *g, int id, V pos, float gain, float reach)
{
   if (g->sounds[id])
      fw_audio_play_at(
          g->audio,
          0,
          g->sounds[id],
          (fw_audio_source_t){.position = pos, .gain = gain, .min_distance = reach, .max_distance = 23});
}

// Keep playback phase through volume and pitch changes. An inactive
// layer can resume during its release, or acquire a new slot afterwards.
static void layer(App *g, fw_audio_playback_t *id, int clip, V position, float reach,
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
      *id = fw_audio_play_at(g->audio, AMBIENCE_BUS, g->sounds[clip],
                             (fw_audio_source_t){.position = position, .min_distance = reach, .loop = true, .pitch = pitch});
      if (*id)
         fw_audio_voice_gain(g->audio, *id, gain, fade);
   }
}

// Match the lodge's exterior, central hall and four side rooms. Distance
// attenuation and obstruction by the actual walls remain the mixer's job.
static int sound_room(V p)
{
   if (fabsf(p.x) > 18 || fabsf(p.z) > 15)
      return 0;
   if (fabsf(p.x) <= 7.4f)
      return 1;
   return 2 + (p.x > 0) * 2 + (p.z > 0);
}

static void motor_sound(App *g)
{
   const Quad *q = &g->m.bike;
   bool active = playing(g) && (q->seats[0] || fabsf(q->speed) > .5f);
   float rpm = clamp((fabsf(q->speed) - 1.f) / 10.f, 0, 1);
   float gain = (q->seats[0] ? .29f : .08f) + .27f * rpm;
   float load = q->powering ? 1 : 0;
   const int clips[] = {10, 31, 32, 33, 34};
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
      layer(g, &g->motor[i], clips[i], q->pos, 3, active, targets[i], active ? 110 : 280,
            i == MOTOR_LAYERS - 1 ? 0 : pitch);
}

void landscape_sound(App *g, V listener)
{
   motor_sound(g);
   int room = sound_room(listener);
   float wind = (room ? .18f : .49f) * (.59f + gust(g->time) * .41f);
   fw_audio_voice_gain(g->audio, g->wind, .78f * wind, 420);
   layer(g, &g->hearth, 12, v(-6, .98f, 0), 1, true, room == 1 ? .47f : .27f, 260, 0);

   // The front of the generator is a fixed collider. Emit just in front
   // of it so the casing doesn't occlude the motor from the entrance.
   bool powered = g->m.power == 0 || g->m.power == 3;
   layer(g, &g->generator, 31, add(GENERATOR, v(0, .25f, .75f)), 4, playing(g),
         powered ? (room ? .28f : .52f) : 0, powered ? 900 : 850, powered ? 1.f : .5f);

   for (int i = 0; i < FIELDS; i++)
   {
      const Field *fire = &g->m.area[i];
      bool burning = playing(g) && fire->type == FIRE;
      float level = sound_room(fire->pos) == room ? .5f : .32f;
      // Burn down over the final two seconds. A despawn or state change
      // still gets a short release even when no final timer arrived.
      layer(g, &g->flames[i], 12, add(fire->pos, up(.3f)), 2, burning,
            level * clamp(fire->time * .5f, 0, 1), burning ? 100 : 180, 0);
   }
   if (!playing(g))
      return;
   for (int i = 0; i < MAXP + ENEMIES; i++)
   {
      Gait *stride = g->gait + i;
      int phase = stride->stride >= PI;
      if (phase == stride->foot)
         continue;
      stride->foot = phase;
      if (stride->weight < .23f || stride->air > .3f)
         continue;
      if (i < MAXP)
      {
         Player *p = g->m.player + i;
         if (!p->in || !p->hp || p->seat)
            continue;
         if (i == g->me && g->sounds[18 + phase])
            fw_audio_play(g->audio, 0, g->sounds[18 + phase], .19f, false);
         else
            footfall(g, 18 + phase, add(p->pos, up(-.73f)), .37f, 2.2f);
      }
      else
      {
         Robot *r = g->m.enemy + i - MAXP;
         if (!r->hp || r->kind == DRONE || len(sub(r->pos, listener)) > 22)
            continue;
         bool heavy = r->kind == HEAVY;
         footfall(
             g,
             heavy ? 16 : 14 + phase,
             add(r->pos, up(.22f - botHeight(r->kind) * .5f)),
             heavy ? .78f : .32f,
             heavy ? 4 : 2.3f);
      }
   }
}
