#include "grenville.h"

static float gust(float t)
{
   float wave = .5f + .5f * sinf(.41f * t + .78f * sinf(.19f * t));
   return wave * wave * (.72f + .28f * cosf(1.37f * t));
}

// Keep a layer's playback phase across volume changes. An inactive
// layer can resume during its release, or acquire a new slot afterwards.
static void layer(App *g, fw_audio_playback_t *id, int clip, V position, float reach,
                  bool active, float gain, unsigned fade)
{
   if (!active)
   {
      if (*id && !fw_audio_fade_stop(g->audio, *id, fade))
         *id = 0;
      return;
   }
   if (*id && fw_audio_position(g->audio, *id, position) && fw_audio_voice_gain(g->audio, *id, gain, fade))
      return;
   if (g->sounds[clip])
   {
      *id = fw_audio_play_at(g->audio, AMBIENCE_BUS, g->sounds[clip],
                             (fw_audio_source_t){.position = position, .min_distance = reach, .loop = true});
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
   Cmd driver = q->seats[0] ? g->cmd[q->seats[0] - 1] : (Cmd){0};
   float load = driver.move * q->speed > 0 && !(driver.actions & JUMP);
   float slip = q->grounded && driver.strafe ? clamp((fabsf(q->speed) - 4) / 8, 0, 1) : 0;
   const int clips[] = {10, 31, 32, 33, 34};
   const float targets[] = {
       gain * load * (1 - rpm),
       gain * (1 - load) * (1 - rpm),
       gain * load * rpm,
       gain * (1 - load) * rpm,
       .38f * slip};
   _Static_assert(COUNT(clips) == MOTOR_LAYERS && COUNT(targets) == MOTOR_LAYERS, "One loop per motor layer");
   for (int i = 0; i < MOTOR_LAYERS; i++)
      layer(g, &g->motor[i], clips[i], q->pos, 3, active, targets[i], active ? 110 : 280);
}

void landscape_sound(App *g, V listener)
{
   motor_sound(g);
   int room = sound_room(listener);
   float wind = (room ? .18f : .49f) * (.59f + gust(g->time) * .41f);
   fw_audio_voice_gain(g->audio, g->wind, .78f * wind, 420);
   layer(g, &g->hearth, 12, v(-6, .98f, 0), 1, true, room == 1 ? .47f : .27f, 260);

   // The front of the generator is a fixed collider. Emit just in front
   // of it so the casing doesn't occlude the motor from the entrance.
   bool powered = g->m.power == 0 || g->m.power == 3;
   layer(g, &g->generator, 31, add(GENERATOR, v(0, .25f, .75f)), 4, playing(g),
         powered ? (room ? .28f : .52f) : 0, powered ? 900 : 450);

   for (int i = 0; i < FIELDS; i++)
   {
      const Field *fire = &g->m.area[i];
      bool burning = playing(g) && fire->type == FIRE;
      float level = sound_room(fire->pos) == room ? .5f : .32f;
      // Burn down over the final two seconds. A despawn or state change
      // still gets a short release even when no final timer arrived.
      layer(g, &g->flames[i], 12, add(fire->pos, up(.3f)), 2, burning,
            level * clamp(fire->time * .5f, 0, 1), burning ? 100 : 180);
   }
}
