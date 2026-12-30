#include "poses.h"

bool media(App *g)
{
   const fw_part_library_t *lib = fw_renderer_load_pickable_parts(g->game->renderer, "assets/grenville.glb");
   const fw_part_library_t *equipment = fw_renderer_load_parts(g->game->renderer, "assets/equipment.glb");
   const fw_part_library_t *sights = fw_renderer_load_parts(g->game->renderer, "assets/sights.glb");
   const fw_part_library_t *eye = fw_renderer_load_parts(g->game->renderer, "assets/IMN1.glb");
   const fw_part_library_t *eagle = fw_renderer_load_parts(g->game->renderer, "assets/desert_eagle.glb");
   g->mist = fw_renderer_load_volume_shader(g->game->renderer, "ground_mist.frag");
   // Only the normal offline home screen can start without any character data.
   bool home = g->opts.offline && !g->opts.solo;
   if (!fw_renderer_set_gtao(g->game->renderer, .6f, .85f) ||
       !lib || !equipment || !sights || !eye || !eagle || !g->mist || (!home && !load_characters(g, true)) ||
       !fw_renderer_load_decal_atlas(g->game->renderer, "assets/impacts.png", 4, 2) ||
       !fw_renderer_load_particle_atlas(g->game->renderer, "assets/winter.png", 4, 2))
   {
      fprintf(stderr, "Could not load the lodge library\n");
      return false;
   }
   for (int i = 1; i <= REAR_PAINT; i++)
   {
      char name[48];
      snprintf(name, sizeof name, "part%d", i);
      g->model[i] = fw_part_find(i >= REAR_NOTCH ? sights : i >= 84 ? equipment : lib, name);
      if ((i <= 34 || i == 49 || (i >= 80 && i <= REAR_PAINT)) && !g->model[i])
      {
         fprintf(stderr, "Missing %s\n", name);
         return false;
      }
   }
   g->model[GOLD_EYE] = fw_part_find(eye, "IMN1");
   g->model[GOLD_EAGLE] = fw_part_find(eagle, "Frame");
   g->model[GOLD_MAGAZINE] = fw_part_find(eagle, "Magazine");
   g->model[GOLD_SLIDE] = fw_part_find(eagle, "Slide");
   if (!g->model[GOLD_EYE] || !g->model[GOLD_EAGLE] || !g->model[GOLD_MAGAZINE] || !g->model[GOLD_SLIDE])
   {
      fprintf(stderr, "Missing IMN1, Frame, Magazine or Slide in the gold assets\n");
      return false;
   }
   if (!g->opts.style && !open_audio(g))
      fprintf(stderr, "Audio unavailable or incomplete: %s\n", fw_audio_error());
   return true;
}
// Dispatch the original contact before consuming its surface normal or
// moving a muzzle to the first-person gun.
static V present_effect(App *g, Effect e)
{
   if (e.kind >= FX_BULLET && e.kind <= FX_SMOKE)
   {
      surface_mark(g, e);
      e.kind = e.kind == FX_BULLET ? FX_SPARK : FX_BLAST;
      e.b = e.a;
   }
   // Keep births at the shot origin for every camera. Only the draw
   // submission projects local flashes onto the animated barrel.
   burst_fx(g, e);
   VisualEffect visual = {.a = e.a, .b = e.b, .kind = e.kind};
   switch (e.kind)
   {
      case FX_TRACER: visual.time = .085f; break;
      case FX_LASER: visual.time = .12f; break;
      case FX_MUZZLE: visual.time = MUZZLE_LIGHT_TIME; break;
      case FX_BLAST: visual.time = .65f; break;
      case FX_DEPOSIT: visual.time = .38f; break;
      default: return e.a;
   }
   if (e.kind == FX_MUZZLE)
   {
      visual.b = e.a;
      if (!g->thirdPerson)
         visual.a = display_muzzle(g, e.a);
   }
   g->sim->fx[g->sim->nextFx++ % COUNT(g->sim->fx)] = visual;
   return visual.a;
}

void effect(App *g, Effect e)
{
   ground_impact(g, e);
   bool mixed = record_sound(g, e.sound, e.a);
   V at = present_effect(g, e);
   if (!mixed && !g->reviewAudio.active)
      world_sound(g, e.sound, at);
}
void cue(App *g, V a, V b, int kind, int sound)
{
   Effect e = {a, b, kind, sound};
   effect(g, e);
   emit(g, e, -1);
}
float view_fov(App *g)
{
   int gun = held(self(g))->type;
   float zoom = gun == SNIPER ? 42 : gun == HUNT ? 32 : is_shotgun(gun) ? 15 : 20;
   return (75 - zoom * camera_motion(g)->ads) * PI / 180;
}
fw_camera_t camera(const fw_game_t *game, float alpha)
{
   App *g = game->state;
   Player *p = self(g);
   if (g->opts.characters)
      return (fw_camera_t){.eye = {0, 1.15, 3.4}, .pitch = -.14, .vertical_fov = .88};
   if (g->input.menu == WARDROBE && !g->lighting.open)
   {
      float aspect = fw_game_viewport(game).aspect;
      return (fw_camera_t){.eye = {0, 50, 8}, .ortho_height = fmaxf(5.4, 8.85f / fmaxf(.5, aspect))};
   }
   if (!g->sim->m.phase && g->input.menu == ROOM)
      return (fw_camera_t){.eye = {-1.25, 1.39, 2.7}, .yaw = -1.09, .pitch = -.108, .vertical_fov = 1.06};
   if (!g->sim->m.phase)
      return (fw_camera_t){
          .eye = {3, 6.6, 32}, .yaw = -.47 + .04 * sinf(g->sim->time * .13), .pitch = .042, .vertical_fov = 1.055};
   // Interpolate guest translation between fixed ticks. Keep look input
   // immediate and never feed the interpolated position back to prediction.
   Player shown = display_player(g, g->input.me, alpha);
   // Aim through the same angles used by weapons(), including guest input
   // quantization and the limits on a passenger's firing arc.
   return (fw_camera_t){
       .eye = eye(&shown),
       .yaw = p->aim ? p->yaw : g->sim->yaw,
       .pitch = p->aim ? p->pitch : g->sim->pitch,
       .vertical_fov = view_fov(g)};
}

static void submit_mesh(Models *m, int id, Pose3 pose, bool fixed)
{
   if (!m || (unsigned)id >= MODEL_SLOTS || !m->g->model[id] || m->n >= m->capacity)
      return;
   if (m->owner.value)
   {
      if (!m->owners)
         m->owners = fw_alloc_push_struct_array(m->frame, Id, m->capacity);
      m->owners[m->n] = m->owner;
   }
   // An asset can occur both in the building and on a moving prop.
   int group = 2 * id + fixed;
   m->count[group]++;
   m->id[m->n] = group;
   m->poses[m->n++] = pose;
}

void mesh(Models *m, int id, Pose3 pose)
{
   submit_mesh(m, id, pose, false);
}

fw_parts_t grouped(Models *m)
{
   int n = 0, k = 0;
   Pose3 *poses = fw_alloc_push_struct_array(m->frame, Pose3, m->n);
   Id *owners = m->owners ? fw_alloc_push_struct_array(m->frame, Id, m->n) : NULL;
   m->batch = fw_alloc_push_struct_array(m->frame, fw_part_batch_t, COUNT(m->count));
   for (int i = 0; i < COUNT(m->count); i++)
      if (m->count[i])
      {
         m->offset[i] = n;
         m->batch[k++] = (fw_part_batch_t){.part = m->g->model[i / 2], .poses = poses + n,
                                           .geometry = (i & 1) ? fw_geometry_static() : fw_geometry_movable(),
                                           .entities = owners ? owners + n : NULL, .count = m->count[i]};
         n += m->count[i];
      }
   for (int i = 0; i < m->n; i++)
   {
      int index = m->offset[m->id[i]]++;
      poses[index] = m->poses[i];
      if (owners)
         owners[index] = m->owners[i];
   }
   return (fw_parts_t){m->batch, k};
}
static V size3(float s)
{
   return v(s, s, s);
}
static Pose3 basis(V pos, V size, float a)
{
   return (Pose3){.origin = pos, .x = mul(right(a), size.x), .y = up(size.y), .z = mul(forward(a), -size.z)};
}
static V axis(Pose p, V a)
{
   V b = v(p.q[0], p.q[1], p.q[2]);
   V t = mul(cross(b, a), 2);
   return add(a, add(mul(t, p.q[3]), cross(b, t)));
}
static void dropped_weapon(Models *m, int id, Pose3 pose)
{
   WeaponParts parts = weapon_parts(id);
   mesh(m, parts.frame, pose);
   mesh(m, parts.magazine, pose);
   mesh(m, parts.slide, pose);
}
enum { MAX_LIGHTS = 100 + 3 * (EYE_CAPACITY - 1) };
typedef struct
{
   fw_instance_t *box;
   Id *owners;
   fw_light_t *lamp;
   int n, l;
} Stage;
// Every extra box in the assembled model belongs to the same record.
static void own_boxes(Stage *s, int first, Id id)
{
   for (int i = first; i < s->n; i++)
      s->owners[i] = id;
}
static void lamp(Stage *s, V p, V c, float value, float radius)
{
   if (s->l < MAX_LIGHTS)
      s->lamp[s->l++] =
          (fw_light_t){.type = FW_LIGHT_POINT, .position = p, .color = c, .intensity = value, .radius = radius};
}
static void cube(Stage *s, V p, V size, V c, float a)
{
   if (s->n < 3800)
      s->box[s->n++] = (fw_instance_t){.center = p, .size = size, .tint = c, .tile = FW_SIGNAL, .yaw = a};
}
static void beam(Stage *s, V a, V b, float r, V color)
{
   V delta = sub(b, a);
   float length = len(delta);
   if (length < .001f || s->n >= 3800)
      return;
   s->box[s->n++] = (fw_instance_t){
       .center = fw_lerp(a, b, .5),
       .tile = FW_SIGNAL,
       .tint = color,
       .size = {r, r, length},
       .yaw = atan2f(delta.x, delta.z),
       .tilt = -asinf(clamp(delta.y / length, -1, 1))};
}

static bool fixture_light(const App *g, int role, fw_light_t *out)
{
   if (g->reg)
      return fw_light_output(g->reg, g->level->fixtures[role], out);
   const fw_light_settings_t *fixture = &g->map->fixtures[role];
   *out = fixture->light;
   out->intensity *= fixture->gain;
   return fixture->enabled;
}

// A powered searchlight under each porch crossbeam. The motor and its
// lens follow match time so spectators see the same sweep as the host.
static void searchlights(Stage *s, const App *g, bool lit, float flicker)
{
   float t = g->sim->m.phase ? g->sim->m.ticks * DT : g->sim->time;
   for (int j = 0; j < 2; j++)
   {
      Id id = g->level->fixtures[NORTH_SEARCH + j];
      fw_light_t light;
      bool on = fixture_light(g, NORTH_SEARCH + j, &light) && lit;
      float angle = .82f * sinf(t * .36f + j * 2.4f);
      V aim = rotate(unit(light.direction), j ? -angle : angle);
      V pivot = light.position;
      V lens = add(pivot, mul(aim, .29f));
      V metal = v(.021f, .025f, .034f);
      int first = s->n;
      beam(s, add(pivot, up(.33f)), pivot, .09f, metal);
      beam(s, sub(pivot, mul(aim, .19f)), lens, .29f, metal);
      beam(s, lens, add(lens, mul(aim, .022f)), .225f, on ? mul(light.color, 3 * flicker) : metal);
      own_boxes(s, first, id);
      if (on)
      {
         light.position = add(lens, mul(aim, .06f));
         light.direction = aim;
         light.intensity *= flicker;
         light.shadow_key = 30 + j;
         s->lamp[s->l++] = light;
      }
   }
}
static void particles(Stage *s, const App *g)
{
   float t = g->sim->time;
   float flux = 2.34 + .24 * sinf(11 * t) + .18 * cosf(17 * t) + .14 * sinf(27 * t);
   for (int i = HEARTH_GLOW; i <= CAMP_GLOW; ++i)
   {
      fw_light_t light;
      if (!fixture_light(g, i, &light))
         continue;
      light.intensity *= flux / 2.34f;
      if (i == HEARTH_GLOW)
         light.position = add(light.position, v(0, .06f * sinf(13 * t), .08f * cosf(9 * t)));
      light.shadow_key = 20 + i - HEARTH_GLOW;
      s->lamp[s->l++] = light;
   }
   for (int i = 0; i < FIELDS; i++)
      if (g->sim->m.area[i].type == FIRE)
         lamp(s, add(g->sim->m.area[i].pos, up(.7)), v(1, .27, .031), flux, 6);
   for (int i = 0; i < COUNT(g->sim->fx); i++)
   {
      VisualEffect e = g->sim->fx[i];
      if (e.time <= 0)
         continue;
      if (e.kind == FX_TRACER)
      {
         float t = clamp(1 - e.time / .085, 0, 1);
         beam(s, fw_lerp(e.a, e.b, fmaxf(0, t - .16)), fw_lerp(e.a, e.b, t), .01, v(2, 1, .4));
      }
      else if (e.kind == FX_LASER)
         beam(s, e.a, e.b, .038, v(.06, 2.3, 4));
      else if (e.kind == FX_MUZZLE)
         lamp(s, e.a, v(1, .62, .21), 1.3, 3);
      else if (e.kind == FX_BLAST)
         lamp(s, e.a, v(1, .32, .04), e.time * 6, 7);
   }
}
static void loose(Models *m, Stage *s, int id, V p, float yaw, float scale)
{
   if (id == CORE)
   {
      cube(s, p, mul(v(.17, .29, .17), scale), v(1.47, .34, 3.6), yaw);
      cube(s, add(p, up(.16 * scale)), size3(.09 * scale), v(1, 1, .9), yaw);
   }
   else if (id == FIRE)
      mesh(m, 49, basis(p, mul(v(.108, .33, .108), scale), yaw));
   else if (id <= APPLE)
      mesh(m, id == APPLE ? 32 : id == SMOKE ? 34 : 33, basis(p, mul(v(.14, .2, .14), scale), yaw));
}
// Live edits use the GLB identity, even after a rename. Do not write preview
// poses into physics, network snapshots or the paused match.
static const float *preview_pose(const fw_map_asset_t *map, fw_authored_id_t id)
{
   if (map)
      for (const fw_map_marker_t *m = fw_map_markers(map); m; m = m->next)
         if (m->uid.high == id.high && m->uid.low == id.low)
            return m->transform;
   return NULL;
}

// Spin in local space using the replay clock. The plinth lights stay fixed
// so highlights travel across the face when the player stands still.
static void golden_eye(Models *models, Stage *s, const fw_scene_context_t *ctx, int i)
{
   const App *g = models->g;
   int k = CONTROL_EYE + i;
   Pose3 p = g->map->eyePose[i];
   const float *t = preview_pose(ctx->editor_map, g->map->controlIds[k]);
   if (t)
      p = (Pose3){v(t[12], t[13], t[14]), v(t[0], t[1], t[2]), v(t[4], t[5], t[6]), v(t[8], t[9], t[10]), {0}};
   if (i)
   {
      Wall stand = collectible_stand(p.origin, len(p.y), k);
      int first = s->n;
      cube(s, stand.p, stand.sz, v(.34f, .21f, .07f), 0);
      own_boxes(s, first, control_id(g, k));
   }
   // A downlight stays over the plinth after the prize falls.
   s->lamp[s->l++] = (fw_light_t){
       .type = FW_LIGHT_RECT, .position = fw_part_point(p, v(.11f, -.45f, .16f)),
       .half_right = mul(p.x, .31f), .half_up = mul(p.z, .095f),
       .color = {1, .83f, .53f}, .intensity = 2.5f, .radius = 1.7f};
   if (g->sim->m.upgrades & capture_bit(k))
      return;
   models->owner = control_id(g, k);
   const unsigned period = 8 * FW_TICK_RATE;
   float angle = (g->sim->now % period + ctx->alpha) * (2 * PI / period);
   float c = cosf(angle), sn = sinf(angle);
   Pose3 eye = p;
   eye.x = sub(mul(p.x, c), mul(p.z, sn));
   eye.z = add(mul(p.x, sn), mul(p.z, c));
   if (g->map->eyeModel[i])
      dropped_weapon(models, g->map->eyeModel[i], eye);
   else
      mesh(models, GOLD_EYE, eye);
   models->owner = (Id){0};
   s->lamp[s->l++] = (fw_light_t){
       .type = FW_LIGHT_RECT, .position = fw_part_point(p, v(-.12f, .13f, .36f)),
       .half_right = mul(p.x, -.6f), .half_up = mul(p.y, .105f),
       .color = {1, .74f, .38f}, .intensity = 3.9f, .radius = 4.4f};
   s->lamp[s->l++] = (fw_light_t){
       .type = FW_LIGHT_RECT, .position = fw_part_point(p, v(.36f, -.035f, .28f)),
       .half_right = mul(add(p.x, mul(p.y, .32f)), -.11f), .half_up = mul(sub(p.y, mul(p.x, .32f)), .38f),
       .color = {1, .64f, .24f}, .intensity = 3.1f, .radius = 3.6f};
}

static void draw_lodge(const fw_scene_context_t *ctx, fw_scene_draw_t *scene)
{
   const App *g = ctx->state;
   bool timeline = ctx->editor_mode == FW_EDITOR_LIVE && g->level->world;
   const Match *m = &g->sim->m;
   fw_alloc_t *f = ctx->frame;
   const Lodge *l = &g->level->lodge;
   Models models = {
       .g = g, .scene = scene, .frame = f, .alpha = ctx->alpha, .capacity = 2200, .poses = fw_alloc_push_struct_array(f, Pose3, 2200)};
   Stage stage = {
       .box = fw_alloc_push_struct_array(f, fw_instance_t, 3800),
       .owners = fw_alloc_push_struct_array(f, Id, 3800),
       .lamp = fw_alloc_push_struct_array(f, fw_light_t, MAX_LIGHTS)};
   Stage *s = &stage;
   bool lit = lighting_powered(g);
   fw_environment_t *env = fw_alloc_push_struct(f, fw_environment_t);
   fw_environment_t *steady = fw_alloc_push_struct(f, fw_environment_t);
   lighting_environment(g, env, steady);
   scene->environment = env;
   if (!g->thirdPerson)
   {
      fw_particle_origin_t *origins = NULL;
      for (int i = 0; i < COUNT(g->sim->fx); ++i)
      {
         const VisualEffect *e = g->sim->fx + i;
         if (e->kind != FX_MUZZLE || e->time < -MUZZLE_SMOKE_MS * .001f || len(sub(e->a, e->b)) < .00001f)
            continue;
         int age = (int)lroundf((MUZZLE_LIGHT_TIME - e->time) * FW_TICK_RATE) - 1;
         if (age < 0 || age >= MUZZLE_TICKS || (unsigned)age > g->sim->effectTick)
            continue;
         if (!origins)
            scene->particle_origins = origins = fw_alloc_push_struct_array(f, fw_particle_origin_t, COUNT(g->sim->fx));
         origins[scene->particle_origin_count++] = (fw_particle_origin_t){g->sim->effectTick - age, e->b, e->a};
      }
   }
   scene->sun_resolution = 2048;
   scene->local_shadow_resolution = 256;
   scene->local_shadow_interval = 2;
   scene->shadow_distance = 35;
   if (g->opts.characters || (g->input.menu == WARDROBE && !g->lighting.open))
   {
      env->ambient = v(.57, .61, .68);
      env->atmosphere_tint = v(.14, .28, .31);
      env->fog_strength = 0;
      env->sun.cast_shadows = false;
      if (g->opts.characters)
      {
         if (g->preview.active)
         {
            env->sun = (fw_light_t){.type = FW_LIGHT_SUN, .direction = unit(v(.45f, -1, -.4f)),
                .color = {1, .97f, .92f}, .intensity = .85f, .cast_shadows = true};
            scene->shadow_distance = 10;
         }
         inspect_character(&models);
         return;
      }
      for (int i = 0; i < AVATARS && i < g->charactersReady; i++)
      {
         V p = v(1.76 * (i % 5 - 2), i < 5 ? 50.23 : 47.93, 0);
         survivor(&models, i, p, PI + .21f * sinf(g->sim->time + i), 1.7f, NULL, i);
      }
      return;
   }
   for (int i = 0; i < g->map->eyeCount; ++i)
      golden_eye(&models, s, ctx, i);
   for (int i = 0; i < l->nm; i++)
   {
      int id = l->mesh[i];
      models.owner = g->level->fixed[l->meshNode[i]];
      Pose3 pose = basis(l->xyz[i], l->scale[i], l->angle[i]);
      bool sways = id <= 16;
      if (sways && ctx->editor_mode != FW_EDITOR_MAP)
         pose.y.x += .071f * sinf(g->sim->time * 1.3f + i);
      submit_mesh(&models, id, pose, !sways);
   }
   for (int i = 0; i < PROPS; i++)
   {
      const Furniture *o = g->level->furn + i;
      models.owner = o->id;
      Pose p = display_prop(g, i, ctx->alpha);
      // F12 can translate a body on the current tick without publishing
      // another physics result. Draw that edit without writing the world.
      if (timeline)
         p.pos = fw_entity_position(g->reg, o->id);
      V d = o->size;
      const float *t = preview_pose(ctx->editor_map, g->map->propIds[i]);
      if (t)
         p.pos = v(t[12], t[13], t[14]);
      if (o->kind == LOG)
      {
         s->owners[s->n] = o->id;
         s->box[s->n++] = (fw_instance_t){
             .center = p.pos,
             .size = t ? v(len(v(t[0], t[1], t[2])), len(v(t[4], t[5], t[6])), len(v(t[8], t[9], t[10]))) : d,
             .yaw = t ? atan2f(-t[2], t[0]) : 2 * atan2f(p.q[1], p.q[3]),
             .tint = {.17, .09, .036},
             .tile = FW_CONCRETE};
         continue;
      }
      mesh(
          &models,
          ((int[]){18, 19, 20, 21, 23, 24, 25, 29})[o->kind],
          t ? (Pose3){p.pos, v(t[0], t[1], t[2]), v(t[4], t[5], t[6]), v(t[8], t[9], t[10]), {0}}
            : (Pose3){p.pos, axis(p, v(d.x, 0, 0)), axis(p, up(d.y)), axis(p, v(0, 0, d.z)), {0}});
   }
   float flicker = 1;
   if (lit && !g->lighting.open && m->phase && m->ticks >= 252 && m->ticks < 300)
      flicker = .22f + .78f * noise(m->ticks / 5);
   fw_light_t *sources = fw_alloc_push_struct_array(f, fw_light_t, LAMP_COUNT);
   for (int i = 0; i < LAMP_COUNT; i++)
   {
      sources[i] = lighting_source(g, i);
      const float *t = preview_pose(ctx->editor_map, g->lighting.rig.lampIds[i]);
      if (t)
         sources[i].position = v(t[12], t[13], t[14]);
      if (sources[i].intensity > 0)
         s->lamp[s->l++] = lighting_lamp(g, i, sources[i], flicker);
   }
   if (!lit)
   {
      int role = m->power == POWER_GENERATOR ? GENERATOR_BEACON : BREAKER_BEACON;
      fw_light_t light;
      if (fixture_light(g, role, &light))
      {
         light.intensity *= 1 + (.23f / .29f) * sinf(g->sim->time * 4);
         s->lamp[s->l++] = light;
      }
   }
   searchlights(s, g, lit, flicker);
   models.owner = g->sim->atv;
   Quad vehicle = display_bike(g, ctx->alpha);
   const Quad *q = &vehicle;
   V nose = add(mul(forward(q->yaw), cosf(q->pitch)), up(sinf(q->pitch)));
   V axle = right(q->yaw);
   V across = add(mul(axle, cosf(q->roll)), mul(cross(axle, nose), sinf(q->roll)));
   mesh(
       &models,
       22,
       (Pose3){
           .origin = m->phase ? q->pos : v(0, .56, 21),
           .x = mul(across, -1.25f),
           .y = mul(cross(across, nose), 1.2f),
           .z = mul(nose, 2.25f)});
   models.owner = (Id){0};
   if (!m->phase && g->input.menu == ROOM)
   {
      if (g->input.local.avatar < g->charactersReady)
         survivor(&models, 0, v(-4.38, .012, 2.59), 1.60f + .045f * sinf(g->sim->time * .7), 1.95, NULL, g->input.local.avatar);
      lamp(s, v(-2.7, 2, 1.3), v(1, .8, .6), 1.75, 4);
   }
   if (m->phase)
   {
      for (int i = 0; i < MAXP; i++)
      {
         Player actor = display_player(g, i, ctx->alpha);
         const Player *p = &actor;
         if (!p->in)
            continue;
         if (p->hp && p->role == ENGINEER)
         {
            lamp(s, p->pos, v(1, .96, .76), .55, 5);
            V d = fw_camera_forward((fw_camera_t){.yaw = p->yaw, .pitch = p->pitch - .17f});
            s->lamp[s->l++] = (fw_light_t){
                .type = FW_LIGHT_SPOT,
                .position = add(p->pos, up(.5)),
                .direction = d,
                .radius = 8,
                .inner_angle = .21,
                .outer_angle = .45,
                .intensity = 2,
                .shadow_key = 40 + i,
                .color = {1, .94, .8},
                .volumetric = true,
                .cast_shadows = true};
         }
         Id owner = g->sim->pawn[i];
         if (timeline && p->hp && !p->seat)
            actor.pos = fw_entity_position(g->reg, owner);
         // The free camera starts at eye height. Reveal the pawn as soon
         // as the camera clears the head, including on a replicated client.
         bool inside = ctx->editor_mode == FW_EDITOR_LIVE ?
            len(sub(ctx->view->camera.eye, eye(&actor))) < .5f :
            !g->thirdPerson && i == g->input.me;
         if (inside)
            continue;
         models.owner = owner;
         survivor(&models, i, add(p->pos, up(-.90)), p->yaw, 1.8, p, p->avatar);
      }
      for (int i = 0; i < ENEMIES; i++)
      {
         Robot robot = display_robot(g, i, ctx->alpha);
         const Robot *r = &robot;
         if (!r->hp)
            continue;
         models.owner = g->sim->botId[i];
         int first = s->n;
         float h = botHeight(r->kind);
         float charge = windup(r);
         V c = ((V[]){{4, .15, .04}, {.08, 2.5, 4}, {4, 1, .05}, {.07, .9, 3}, {.4, 2, 1}})[r->kind];
         V face;
         RobotPose mount = {0};
         V ahead = forward(r->yaw), side = right(r->yaw);
         if (r->kind == DRONE)
         {
            face = drone_pose(&models, r);
            cube(s, face, size3(.073f + .044f * charge), mul(c, 1 + charge * 2), r->yaw);
         }
         else
         {
            mount = automaton(&models, MAXP + i, r);
            face = mount.visor;
            cube(s, face, v(.129f * h, .042f * h, .023f * h), v(.035, .06, .085), -r->yaw);
            cube(
                s,
                add(face, mul(ahead, .014f * h)),
                v(.106f * h, .016f * h, .009f * h),
                r->flash > 0 ? v(5, 4, 3) : c,
                -r->yaw);
         }
         if (r->kind == LASER)
         {
            V gun = add(add(mount.chest, up(.15f)), mul(side, .294f));
            cube(s, gun, v(.16, .15, .54), v(.12, .22, .32), -r->yaw);
            for (int j = 0; j < 4; j++)
               cube(s, add(gun, mul(ahead, .065f * j - .14f)), v(.185, .178, .027), v(.045, .08, .13), -r->yaw);
            V lens = add(gun, mul(ahead, .28f));
            cube(s, lens, size3(.092f + .043f * charge), mul(c, .4f + 2 * charge), -r->yaw);
            if (r->timer > 0)
               beam(s, lens, display_player(g, r->target, ctx->alpha).pos, .012f + .019f * charge,
                    mul(c, .37f + charge));
         }
         if (r->kind == BOMB)
         {
            float pulse = .5f + .5f * cosf(2 * PI * charge * (2 + 3 * charge));
            if (r->timer > 0)
               c = mul(v(5, .24, .015), .5f + pulse);
            V fuse = add(mount.chest, up(-.055f));
            cube(s, fuse, v(.31, .22, .12), v(.095, .08, .046), -r->yaw);
            for (int j = 0; j < 5; j++)
               cube(
                   s,
                   add(add(fuse, mul(side, (j - 2) * .058f)), mul(ahead, .07f)),
                   v(.039, .15, .038),
                   charge * 5 >= j ? c : v(.54, .23, .01),
                   -r->yaw);
            if (r->timer > 0)
               lamp(s, fuse, c, .62f + charge, 2.3f);
         }
         if (r->kind == HEAVY)
         {
            V shell = v(.096, .16, .23), trim = v(.24, .32, .41);
            cube(s, mount.chest, v(.62, .36, .17), shell, -r->yaw);
            for (int j = 0; j < 3; j++)
               cube(
                   s,
                   add(add(mount.chest, up((j - 1) * .084f)), mul(ahead, .093f)),
                   v(.36, .036, .023),
                   r->timer > 0 && charge * 3 >= j ? v(4, 1.3, .13) : trim,
                   -r->yaw);
            for (int j = 0; j < 2; j++)
            {
               V fist = mount.wrist[j], arm = mount.elbow[j];
               beam(s, arm, fist, .255f, shell);
               beam(s, fw_lerp(arm, fist, .53), fw_lerp(arm, fist, .71), .28f, trim);
               beam(s, fw_lerp(arm, fist, .74), fw_lerp(arm, fist, .85), .28f, r->timer > 0 ? v(4, 1.3, .13) : c);
               cube(s, fist, v(.285, .29, .29), shell, -r->yaw);
            }
         }
         if (r->timer > 0 || r->flash > 0)
            lamp(s, face, c, .52f + .72f * charge, 3);
         own_boxes(s, first, models.owner);
      }
      models.owner = (Id){0};
      for (int i = 0; i < FALLS; i++)
      {
         RobotPose mount;
         if (!draw_fall(&models, i, ctx->alpha, &mount))
            continue;
         unsigned kind = g->sim->falls[i].kind;
         int first = s->n;
         V metal = v(.07f, .10f, .14f);
         beam(s, mount.edge, sub(mul(mount.visor, 2), mount.edge), .065f, metal);
         if (kind == LASER)
            beam(s, sub(mul(mount.gun, 2), mount.lens), mount.lens, .16f, metal);
         if (kind == BOMB)
            beam(s, mount.plate, sub(mul(mount.chest, 2), mount.plate), .16f, v(.095f, .08f, .046f));
         if (kind == HEAVY)
         {
            beam(s, mount.plate, sub(mul(mount.chest, 2), mount.plate), .23f, metal);
            for (int j = 0; j < 2; j++)
               beam(s, mount.elbow[j], mount.wrist[j], .265f, metal);
         }
         float fade = fall_fade(g, i, ctx->alpha);
         for (int j = first; j < s->n; ++j)
            s->box[j].fade_out = fade;
      }
      for (int i = 0; i < COUNT(g->sim->fx); i++)
      {
         VisualEffect e = g->sim->fx[i];
         if (e.kind == FX_DEPOSIT && e.time > 0)
         {
            float f = clamp(e.time / .38f, 0, 1);
            loose(&models, s, CORE, fw_lerp(e.b, e.a, f * f), g->sim->time * 9, .78f * f);
         }
      }
      for (int i = 0; i < DROPS; i++)
      {
         const Drop *drop = &m->loot[i];
         int id = drop->gear.type;
         if (!id)
            continue;
         V pos = display_drop(g, i, ctx->alpha);
         models.owner = g->sim->pool.drops[i];
         int first = s->n;
         if (is_weapon(id))
         {
            // Rest weapons on their side, centred on the shared pickup point.
            float length = id == AXE ? .76f : item[id].length;
            Pose3 gun = basis(add(pos, up(id == EAGLE ? -.063f : -.038f)), size3(length), i * 2.4f + .84f);
            V x = gun.x;
            gun.x = gun.y;
            gun.y = mul(x, -1);
            gun.origin = add(gun.origin, mul(gun.z, .5f));
            dropped_weapon(&models, id, gun);
         }
         else
            loose(&models, s, id, add(pos, up(.12)), g->sim->time * .93 + i, .78);
         own_boxes(s, first, models.owner);
      }
   }
   ground_draw(ctx, scene);
   atmosphere(ctx, scene);
   particles(s, g);
   fw_rigid_batch_t *b = fw_scene_rigid_batches(scene, f, 2);
   fw_instance_t *art = fw_alloc_push_struct_array(f, fw_instance_t, l->n);
   memcpy(art, l->art, sizeof(*art) * l->n);
   Id *owners = fw_alloc_push_struct_array(f, Id, l->n);
   for (int i = 0; i < l->n; ++i)
      owners[i] = g->level->fixed[l->artNode[i]];
   for (int j = 0; j < l->nl; j++)
   {
      int source = l->lights[j].source;
      if (source >= 0)
         owners[l->lights[j].box] = g->sim->grid.lamps[source];
      lighting_glass(art + l->lights[j].box, source < 0 ? NULL : &sources[source], lit);
   }
   b[0] = fw_rigid_boxes(art, l->n);
   b[0].entities = owners;
   b[0].geometry = fw_geometry_static();
   b[1] = fw_rigid_boxes(s->box, s->n);
   b[1].entities = s->owners;
   scene->probes = g->map->probes;
   scene->probe_count = g->map->probeCount;
   if (ctx->editor_map)
      scene->probes = fw_map_probes(ctx->editor_map, &scene->probe_count);
   scene->probe_space = g->mapRevision;
   scene->defer_probe_capture = g->lighting.open && g->lighting.drag;
   fw_probe_lighting_t *capture = fw_alloc_push_struct(f, fw_probe_lighting_t);
   *capture = (fw_probe_lighting_t){.environment = steady, .lights = sources, .light_count = LAMP_COUNT};
   scene->probe_lighting = capture;
   scene->parts = grouped(&models);
   scene->lights = s->lamp;
   scene->light_count = s->l;
}

void draw(const fw_scene_context_t *ctx, fw_scene_draw_t *scene)
{
   const App *g = ctx->state;
   if (ctx->editor_mode == FW_EDITOR_LIVE && g->lighting.open)
   {
      App *view = fw_alloc_push_struct(ctx->frame, App);
      *view = *g;
      view->lighting.open = false;
      fw_scene_context_t live = *ctx;
      live.state = view;
      draw_lodge(&live, scene);
      return;
   }
   draw_lodge(ctx, scene);
}

// The map view has no match, physics world, replicated poses or effects.
// Reuse asset handles and the authored layout builder used by a new round.
void draw_map(const fw_scene_context_t *ctx, fw_scene_draw_t *scene)
{
   const App *live = ctx->state, *draft = ctx->editor_data;
   const App *source = draft ? draft : live;
   App *view = fw_alloc_push_struct(ctx->frame, App);
   view->level = fw_alloc_push_struct(ctx->frame, Level);
   view->sim = &view->level->sim;
   view->map = source->map;
   view->mapRevision = source->mapRevision;
   view->lighting = live->lighting;
   view->lighting.rig = source->lighting.rig;
   if (!view->lighting.open || !memcmp(&view->lighting.draft, &view->lighting.saved, sizeof view->lighting.draft))
      view->lighting.draft = draft && !view->lighting.overrideActive ? draft->lighting.map : view->lighting.saved;
   view->lighting.open = true;
   view->sim->grid.powered = true;
   view->mist = live->mist;
   view->exteriorVolumes = live->exteriorVolumes;
   memcpy(view->model, live->model, sizeof view->model);
   build_lodge(view, 1);
   preview_owners(view, live);
   fw_scene_context_t authored = *ctx;
   authored.state = view;
   draw_lodge(&authored, scene);
}
