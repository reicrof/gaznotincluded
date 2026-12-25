#include "grenville.h"
#include <inttypes.h>
#include <sys/stat.h>

// File order is part of the lighting format. The first seven sources share the
// mains flicker. The eight porch lanterns have their own slower pulse.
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

#define WARM        \
   {                \
      1, .485, .155 \
   }
const LightSettings lighting_defaults = {
    .ambient = {1, 1},
    .moon = 1,
    .density = 1,
    .fog = {{.018, .038, .083}, {.039, .075, .142}},
    .lamps = {
        {{0, 3.32, -8.8}, WARM, 1.26, 10},
        {{0, 3.32, 0}, WARM, 1.26, 10},
        {{0, 3.32, 8.8}, WARM, 1.26, 10},
        {{-12, 3.6, -7}, WARM, 1.4, 10},
        {{-12, 3.6, 7}, WARM, 1.4, 10},
        {{12, 3.6, -7}, WARM, 1.4, 10},
        {{12, 3.6, 7}, WARM, 1.4, 10},
        {{-14.12, 2.65, -17.37}, WARM, 2.28, 6.7},
        {{-14.12, 2.65, 17.37}, WARM, 2.28, 6.7},
        {{-2.05, 2.65, -17.37}, WARM, 2.28, 6.7},
        {{-2.05, 2.65, 17.37}, WARM, 2.28, 6.7},
        {{2.05, 2.65, -17.37}, WARM, 2.28, 6.7},
        {{2.05, 2.65, 17.37}, WARM, 2.28, 6.7},
        {{14.12, 2.65, -17.37}, WARM, 2.28, 6.7},
        {{14.12, 2.65, 17.37}, WARM, 2.28, 6.7},
        {{4.42, 1.54, -1}, {.49, .14, 1}, 1.18, 3.4},
        {{4, 1.42, 1}, {1, .033, .016}, .75, 2},
        {{3, 2.36, -21.85}, WARM, 1.15, 6}}};
#undef WARM

bool lighting_powered(const App *g)
{
   if (g->lighting.open && g->lighting.preview != GRID_AUTO)
      return g->lighting.preview == GRID_ON;
   return g->m.power == 0 || g->m.power == 3;
}

const LightSettings *lighting_current(const App *g)
{
   return g->lighting.open ? &g->lighting.draft : &g->lighting.saved;
}

fw_light_t lighting_lamp(const App *g, int i, float flicker)
{
   Lamp p = lighting_current(g)->lamps[i];
   fw_light_t l = {
       .type = FW_LIGHT_POINT, .position = p.position, .color = p.color, .intensity = p.intensity, .radius = p.radius};
   if (i < LAMP_PORCH)
      l.intensity *= flicker;
   if (i < LAMP_WING)
   {
      int j = i - 1;
      l.position.x += .046f * sinf(g->time * 1.7f + j);
      l.intensity *= 1 + (.085f / 1.26f) * sinf(g->time * 3.2f + j);
      l.cast_shadows = j == 0;
      l.shadow_key = 4 + j;
   }
   else if (i >= LAMP_PORCH && i < LAMP_DISPENSER)
   {
      int column = (i - LAMP_PORCH) / 2, side = (i - LAMP_PORCH) % 2 ? 1 : -1;
      l.intensity *= 1 + (.12f / 2.28f) * sinf(4.2f * g->time + column * 3 + side);
      if (column == 1)
      {
         l.cast_shadows = true;
         l.shadow_key = 10 + side;
      }
   }
   return l;
}

void lighting_glass(const App *g, fw_instance_t *glass, int source)
{
   // Glass stays attached to its bracket even when the source moves.
   if (lighting_powered(g))
   {
      if (source < 0)
         return;  // Breaker indicator.
      const Lamp *base = &lighting_defaults.lamps[source];
      const Lamp *p = &lighting_current(g)->lamps[source];
      if (p->intensity > 0)
      {
         V tint = glass->tint;
         glass->tint =
             mul(v(tint.x * p->color.x / base->color.x,
                   tint.y * p->color.y / base->color.y,
                   tint.z * p->color.z / base->color.z),
                 p->intensity / base->intensity);
         return;
      }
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

static bool valid(const LightSettings *s)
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
          !between(a.x, -45, 45) || !between(a.y, 0, 15) || !between(a.z, -45, 45))
         return false;
   }
   return true;
}

#define FORMAT "Grenville lighting v2\n"
#define LEGACY "Grenville lighting v1\n"
#define LIGHTING_FILE "grenville.lighting"
static bool parse(const char *text, LightSettings *s)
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
   }
   return !*text && valid(s);
}

static uint64_t fingerprint(const char *text)
{
   return fw_replay_hash_bytes(UINT64_C(14695981039346656037), text, strlen(text));
}

static bool parse_map(const char *text, unsigned *revision, LightSettings *settings)
{
   int n = 0;
   unsigned version;
   if (sscanf(text, FORMAT "revision %9u\n%n", &version, &n) != 1 || !version || version > 999999999 ||
       !parse(text + n, settings))
      return false;
   *revision = version;
   return true;
}

bool lighting_check_map(const char *path)
{
   char text[8192];
   LightSettings settings;
   unsigned revision;
   return fw_game_preferences_read(path, text, sizeof text) && parse_map(text, &revision, &settings);
}

// The directory link exists only in a source checkout. A packaged game
// always reads the file beside the binary and never writes into its maps.
static void load_map(Lighting *l)
{
   char path[4096], text[8192];
   struct stat info;
   bool author = fw_game_map_path("map-source", path, sizeof path) && stat(path, &info) == 0 && S_ISDIR(info.st_mode);
   if (!fw_game_map_path(author ? "map-source/" LIGHTING_FILE : "maps/" LIGHTING_FILE, path, sizeof path))
      return;
   if (author)
      strcpy(l->source, path);
   LightSettings map;
   if (fw_game_preferences_read(path, text, sizeof text))
   {
      l->mapHash = fingerprint(text);
      if (parse_map(text, &l->revision, &map))
      {
         l->map = map;
         return;
      }
   }
   l->status = "Map unavailable. Built-in lighting.";
}

void lighting_init(Lighting *l, const char *path)
{
   *l = (Lighting){.map = lighting_defaults, .selected = 1};
   load_map(l);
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
         if (!strncmp(text, LEGACY, sizeof LEGACY - 1))
            n = sizeof LEGACY - 1;
         else
            sscanf(text, FORMAT "local %16" SCNx64 "\n%n", &hash, &n);
         l->hasLocal = n && parse(text + n, &l->local);
         if (!l->hasLocal)
            l->status = "Invalid local lighting file.";
         else if (l->revision && hash == l->mapHash)
            l->saved = l->local;
         else if (l->revision)
            l->status = "Map updated. Old local save available.";
      }
   }
   l->draft = l->saved;
}

static bool serialize(const LightSettings *s, const char *header, char *text, size_t capacity)
{
   if (!valid(s))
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
          "%s = %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n",
          lamp_names[i],
          a.x,
          a.y,
          a.z,
          c.x,
          c.y,
          c.z,
          p->intensity,
          p->radius);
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
   l->status = "Saved locally";
   return true;
}

bool lighting_save_map(Lighting *l)
{
   char text[8192], header[96];
   l->status = "Cannot save map defaults.";
   if (!l->source[0] || l->revision >= 999999999)
      return false;
   // Do not replace edits from another running copy of the editor.
   if (l->mapHash && (!fw_game_preferences_read(l->source, text, sizeof text) || fingerprint(text) != l->mapHash))
   {
      l->status = "Map changed on disk. Restart first.";
      return false;
   }
   snprintf(header, sizeof header, FORMAT "revision %u\n", l->revision + 1);
   if (!serialize(&l->draft, header, text, sizeof text) || !fw_game_preferences_write(l->source, text))
      return false;
   l->mapHash = fingerprint(text);
   l->revision++;
   l->map = l->saved = l->draft;
   l->status = "Map saved. Run zig build package to ship.";
   return true;
}
