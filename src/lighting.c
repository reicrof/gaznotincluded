#include "grenville.h"
#include <inttypes.h>

// Stable names keep personal saves independent of the GLB node order.
const char *const lamp_names[LAMP_COUNT] = {
    "Hall north",
    "Hall center",
    "Hall south",
    "West wing north",
    "West wing south",
    "East wing north",
    "East wing south",
    "North porch W2",
    "South porch W2",
    "North porch W1",
    "South porch W1",
    "North porch E1",
    "South porch E1",
    "North porch E2",
    "South porch E2",
    "Dispenser",
    "Wave button",
    "Generator shed"};

bool lighting_powered(const App *g)
{
   if (g->lighting.open && g->lighting.preview != GRID_AUTO)
      return g->lighting.preview == GRID_ON;
   return g->sim->m.power == 0 || g->sim->m.power == 3;
}

const LightSettings *lighting_current(const App *g)
{
   return g->lighting.open ? &g->lighting.draft : &g->lighting.saved;
}

bool lighting_sync(App *g)
{
   Simulation *s = g->sim;
   bool powered = s->m.power == 0 || s->m.power == 3;
   if (s->powered == powered)
      return true;
   fw_state_result_t result = fw_entities_set_state(g->reg, (fw_placement_id_t){0}, s->grid,
                                                     powered ? "powered" : "blackout", s->now, 0);
   if (result.missing || result.rejected || result.matched != LAMP_COUNT + 1)
      return false;
   s->powered = powered;
   return true;
}

// Preferences and F12 previews are local presentation layers. Never change
// the match, recording, shared GLB or another screen's state during extraction.
void lighting_sky(const App *g, fw_environment_t *sky, float *density)
{
   const Simulation *s = g->sim;
   const Lighting *l = &g->lighting;
   bool lit = lighting_powered(g);
   const Weather *weather = fw_component_read(g->reg, s->sky, s->weatherType);
   fw_environment_values_t env;
   fw_light_values_t moon;
   if (!weather || !fw_environment_get(g->reg, s->sky, &env) || !fw_light_get(g->reg, s->sky, &moon))
   {
      *density = 0;
      return;
   }
   bool preview = l->open && l->preview != GRID_AUTO;
   fw_environment_apply(sky, preview ? &l->rig.room[lit] : &env.effective, ZERO);
   sky->sun = moon.effective.light;
   float gain = preview && !moon.gain_override ? l->rig.moonGain[lit] : moon.effective.gain;
   float brightness = weather->brightness;
   *density = weather->density;
   if (l->open || l->personal)
   {
      const LightSettings *settings = lighting_current(g);
      brightness = settings->ambient[lit];
      sky->fog_color = settings->fog[lit];
      sky->sun.intensity = settings->moon;
      *density = settings->density;
   }
   sky->ambient = mul(sky->ambient, brightness);
   sky->sun.intensity *= moon.effective.enabled ? gain : 0;
}

void lighting_frame(const App *g, LampFrame *frame, float flicker)
{
   const Simulation *s = g->sim;
   const Lighting *l = &g->lighting;
   float time = s->time + l->previewTime;
   fw_query_t q = fw_entities_tagged_with(g->reg, (fw_placement_id_t){0}, s->lamps, s->fixtureType);
   Id id;
   while (fw_query_next(&q, &id))
   {
      const Fixture *drive = fw_component_read(g->reg, id, s->fixtureType);
      fw_light_values_t value;
      if (!drive || drive->slot >= LAMP_COUNT || !fw_light_get(g->reg, id, &value))
         continue;
      unsigned i = drive->slot;
      fw_light_t light = value.effective.light;
      bool active = value.effective.enabled;
      Fixture motion = *drive;
      if (l->open || l->personal)
      {
         const Lamp *p = &lighting_current(g)->lamps[i];
         if (!value.enabled_override)
            active = lighting_powered(g) || !p->grid;
         light.position = p->position;
         light.color = p->color;
         light.intensity = p->intensity;
         light.radius = p->radius;
         light.cast_shadows = p->shadows;
         motion = (Fixture){i, p->pulse, p->frequency, p->phase, p->sway, p->swayFrequency, p->flicker};
      }
      light.intensity *= value.effective.gain;
      if (!active || light.intensity <= 0)
         continue;
      frame->glass[i] = mul(light.color, light.intensity);
      const LampAxes *axes = &l->rig.lamps[i];
      light.direction = axes->direction;
      light.position = add(light.position, mul(axes->right, motion.sway * sinf(time * motion.swayFrequency + motion.phase)));
      light.intensity *= 1 + motion.pulse * sinf(time * motion.frequency + motion.phase);
      if (motion.flicker)
         light.intensity *= flicker;
      light.shadow_key = i + 1;
      frame->lamp[i] = light;
   }
}

void lighting_glass(const LampFrame *frame, fw_instance_t *glass, int source, bool lit)
{
   if (source < 0 && lit)
      return; // Breaker indicator.
   if (source >= 0 && frame->lamp[source].shadow_key)
   {
      V t = glass->tint, c = frame->glass[source];
      glass->tint = v(t.x * c.x, t.y * c.y, t.z * c.z);
      return;
   }
   glass->tint = v(.19, .19, .17);
   glass->tile = FW_CONCRETE;
}

static bool between(float value, float low, float high)
{
   return value >= low && value <= high;
}

static bool color_valid(V c)
{
   return between(c.x, 0, 1) && between(c.y, 0, 1) && between(c.z, 0, 1);
}

static bool lighting_valid(const LightSettings *s)
{
   for (int i = 0; i < 2; i++)
      if (!between(s->ambient[i], 0, 4) || !color_valid(s->fog[i]))
         return false;
   if (!between(s->moon, 0, 4) || !between(s->density, 0, 2))
      return false;
   for (int i = 0; i < LAMP_COUNT; i++)
   {
      const Lamp *p = &s->lamps[i];
      V a = p->position;
      if (!color_valid(p->color) || !between(p->intensity, 0, 8) || !between(p->radius, .1f, 32) ||
          !between(p->pulse, 0, 1) || !between(p->frequency, 0, 20) || !between(p->phase, -12, 12) ||
          !between(p->sway, 0, 2) || !between(p->swayFrequency, 0, 20) ||
          !between(a.x, -45, 45) || !between(a.y, 0, 15) || !between(a.z, -45, 45))
         return false;
   }
   return true;
}

#define FORMAT "Grenville lighting v3\n"
#define LEGACY "Grenville lighting v1\n"
static bool parse(const char *text, LightSettings *s, bool rules)
{
   int n = 0;
   if (sscanf(
           text, "ambient %f %f\nmoon %f\ndensity %f\n%n", &s->ambient[0], &s->ambient[1], &s->moon, &s->density, &n) !=
       4)
      return false;
   text += n;
   for (int i = 0; i < 2; i++)
   {
      V *c = &s->fog[i];
      if (sscanf(text, "fog %f %f %f\n%n", &c->x, &c->y, &c->z, &n) != 3)
         return false;
      text += n;
   }
   for (int i = 0; i < LAMP_COUNT; i++)
   {
      Lamp *p = &s->lamps[i];
      V *a = &p->position, *c = &p->color;
      if (strncmp(text, lamp_names[i], strlen(lamp_names[i])))
         return false;
      text += strlen(lamp_names[i]);
      if (sscanf(
              text,
              " = %f %f %f %f %f %f %f %f\n%n",
              &a->x,
              &a->y,
              &a->z,
              &c->x,
              &c->y,
              &c->z,
              &p->intensity,
              &p->radius,
              &n) != 8)
         return false;
      text += n;
      if (rules)
      {
         int grid, flicker, shadows;
         if (sscanf(text, "drive %1d %1d %1d %f %f %f %f %f\n%n",
                    &grid, &flicker, &shadows, &p->pulse, &p->frequency, &p->phase, &p->sway, &p->swayFrequency, &n) != 8 ||
             grid > 1 || flicker > 1 || shadows > 1)
            return false;
         p->grid = grid;
         p->flicker = flicker;
         p->shadows = shadows;
         text += n;
      }
   }
   return !*text && lighting_valid(s);
}

void lighting_init(Lighting *l, const char *path)
{
   l->selected = 1;
   l->saved = l->map;
   char text[8192];
   if (path && *path && strlen(path) < sizeof l->path)
   {
      strcpy(l->path, path);
      if (fw_game_preferences_read(path, text, sizeof text))
      {
         // Keep pre-upgrade saves available to import, without allowing them
         // to silently replace the lighting of a newly shipped map.
         int n = 0;
         uint64_t hash = 0;
         bool rules = !strncmp(text, FORMAT, sizeof FORMAT - 1);
         if (rules)
            sscanf(text, FORMAT "local %16" SCNx64 "\n%n", &hash, &n);
         else if (!strncmp(text, LEGACY, sizeof LEGACY - 1))
            n = sizeof LEGACY - 1;
         else
            sscanf(text, "Grenville lighting v2\nlocal %*16" SCNx64 "\n%n", &n);
         l->local = l->map;
         l->hasLocal = n && parse(text + n, &l->local, rules);
         if (!l->hasLocal)
            l->status = "Invalid local lighting file.";
         else if (hash && hash == l->mapHash)
         {
            l->saved = l->local;
            l->personal = true;
         }
         else
            l->status = "Map updated. Old local save available.";
      }
   }
   l->draft = l->saved;
}

static bool serialize(const LightSettings *s, const char *header, char *text, size_t capacity)
{
   if (!lighting_valid(s))
      return false;
   int used = snprintf(
       text,
       capacity,
       "%s"
       "ambient %.9g %.9g\nmoon %.9g\ndensity %.9g\n"
       "fog %.9g %.9g %.9g\nfog %.9g %.9g %.9g\n",
       header,
       s->ambient[0],
       s->ambient[1],
       s->moon,
       s->density,
       s->fog[0].x,
       s->fog[0].y,
       s->fog[0].z,
       s->fog[1].x,
       s->fog[1].y,
       s->fog[1].z);
   if (used < 0 || used >= (int)capacity)
      return false;
   for (int i = 0; i < LAMP_COUNT; i++)
   {
      const Lamp *p = &s->lamps[i];
      V a = p->position, c = p->color;
      int n = snprintf(
          text + used,
          capacity - used,
          "%s = %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n"
          "drive %d %d %d %.9g %.9g %.9g %.9g %.9g\n",
          lamp_names[i],
          a.x,
          a.y,
          a.z,
          c.x,
          c.y,
          c.z,
          p->intensity,
          p->radius,
          p->grid, p->flicker, p->shadows, p->pulse, p->frequency, p->phase, p->sway, p->swayFrequency);
      if (n < 0 || n >= (int)capacity - used)
         return false;
      used += n;
   }
   return true;
}

bool lighting_save(Lighting *l)
{
   char text[8192], header[96];
   snprintf(header, sizeof header, FORMAT "local %016" PRIx64 "\n", l->mapHash);
   l->status = "Save failed. Check preferences.";
   if (!l->path[0] || !serialize(&l->draft, header, text, sizeof text) || !fw_game_preferences_write(l->path, text))
      return false;
   l->hasLocal = true;
   l->local = l->saved = l->draft;
   l->personal = true;
   l->status = "Saved locally";
   return true;
}

// Hash only the decoded lighting, in fixture order. Ignore JSON formatting,
// unrelated scene nodes and the binary geometry chunk.
uint64_t lighting_hash(const LightSettings *s, const LightRig *rig)
{
   char text[8192];
   if (!serialize(s, "Grenville GLB lighting 1\n", text, sizeof text))
      return 0;
   uint64_t h = fw_replay_hash_bytes(UINT64_C(14695981039346656037), text, strlen(text));
   V c = rig->moonColor, d = rig->moonDirection;
   const float moon[] = {c.x, c.y, c.z, d.x, d.y, d.z};
   h = fw_replay_hash_bytes(h, moon, sizeof moon);
   for (int i = 0; i < LAMP_COUNT; ++i)
   {
      const LampAxes *r = &rig->lamps[i];
      const float fields[] = {r->right.x, r->right.y, r->right.z, r->direction.x, r->direction.y, r->direction.z};
      h = fw_replay_hash_bytes(h, fields, sizeof fields);
   }
   return h ? h : 1;
}
