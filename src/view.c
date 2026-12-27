#include "poses.h"

bool spatial_mode(App *g, bool headphones)
{
   if (!g->audio ||
       !fw_audio_configure_spatial(
           g->audio,
           &(fw_audio_spatial_config_t){.mode = headphones ? FW_AUDIO_HRTF : FW_AUDIO_STEREO, .max_hrtf_voices = 24}))
      return false;
   g->headphones = headphones;
   return true;
}
bool media(App *g)
{
   const fw_part_library_t *lib = fw_renderer_load_parts(g->game->renderer, "assets/grenville.glb");
   const fw_part_library_t *equipment = fw_renderer_load_parts(g->game->renderer, "assets/equipment.glb");
   const fw_part_library_t *sights = fw_renderer_load_parts(g->game->renderer, "assets/sights.glb");
   g->mist = fw_renderer_load_volume_shader(g->game->renderer, "ground_mist.frag");
   // Only the normal offline home screen can start without any character data.
   bool home = g->opts.offline && !g->opts.solo;
   if (!lib || !equipment || !sights || !g->mist || (!home && !load_characters(g, true)) ||
       !fw_renderer_load_decal_atlas(g->game->renderer, "assets/impacts.png", 4, 2) ||
       !fw_renderer_load_particle_atlas(g->game->renderer, "assets/winter.png", 4, 2))
   {
      fprintf(stderr, "Could not load the lodge library\n");
      return false;
   }
   for (int i = 1; i < COUNT(g->model); i++)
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
   if (!g->opts.style && !open_audio(g))
      fprintf(stderr, "Audio unavailable or incomplete: %s\n", fw_audio_error());
   return true;
}
// The source checkout edits the lodge sidecar. Installed games leave their
// shipped map intact and keep a local override beside lighting preferences.
static bool lodge_acoustics(App *g)
{
   fw_acoustics_t rooms;
   char path[4096], local[4096] = {0};
   bool author = g->lighting.source[0] != 0;
   if (!fw_game_asset_path(author ? "map-source/grenville.rooms" : "maps/grenville.rooms", path, sizeof path))
      return false;
   if (!author && !g->opts.headless)
      fw_game_preferences_path("Grenville", "GazNotIncluded", "grenville.rooms", local, sizeof local);
   if ((!local[0] || !fw_acoustics_load(local, &rooms)) && !fw_acoustics_load(path, &rooms))
      return false;
   return fw_audio_configure_acoustics(g->audio, &rooms, author ? path : local) &&
          fw_audio_bus_reverb(g->audio, 0, .50f) &&
          fw_audio_preview_clip(g->audio, 0, "Footstep", g->sounds[18], 0) &&
          fw_audio_preview_clip(g->audio, 1, "Pistol", g->sounds[0], 0);
}

bool open_audio(App *g)
{
   // Reserve the wind, ambient bed, hearth, generator and every active
   // loop without competing with reports, footsteps or menu clicks.
   unsigned limits[] = {64, 4, [AMBIENCE_BUS] = 4 + MOTOR_LAYERS + FIELDS};
   g->audio = fw_audio_open(limits, COUNT(limits));
   if (!g->audio)
      return false;
   bool complete = true;
   if (!spatial_mode(g, g->headphones))
      spatial_mode(g, false);
   for (int i = 0; i < COUNT(g->sounds); i++)
   {
      char path[80];
      snprintf(path, sizeof path, "assets/fx/%d.wav", i);
      g->sounds[i] = fw_audio_load(g->audio, path);
      if (!g->sounds[i])
      {
         fprintf(stderr, "Could not load %s\n", path);
         complete = false;
      }
   }
   if (!g->opts.characters && !lodge_acoustics(g))
   {
      fprintf(stderr, "Cannot load lodge acoustics. Continuing dry. %s\n", fw_audio_error());
      complete = false;
   }
   if (g->sounds[13])
      g->wind = fw_audio_play(g->audio, AMBIENCE_BUS, g->sounds[13], 0, true);
   if (g->sounds[9])
      fw_audio_play(g->audio, AMBIENCE_BUS, g->sounds[9], .16f, true);
   return complete;
}
void sound(App *g)
{
   fw_camera_t c = camera(g->game, 1);
   V f = fw_camera_forward(c);
   fw_audio_master_gain(g->audio, g->vol);
   fw_audio_bus_gain(g->audio, 0, g->sfx);
   fw_audio_bus_gain(g->audio, 1, g->uiVol);
   fw_audio_bus_gain(g->audio, AMBIENCE_BUS, g->sfx);
   landscape_sound(g, c.eye);
   fw_audio_listener(g->audio, c.eye, f, cross(right(c.yaw), f));
}
void effect(App *g, Effect e)
{
   if (e.kind >= FX_BULLET)
   {
      surface_mark(g, e);
      e.kind = e.kind == FX_BULLET ? 2 : 4;
      e.b = e.a;
   }
   e.time = e.kind == 7 ? .38 : e.kind == 4 ? .65 : e.kind == 2 ? .21 : e.kind == 6 ? .12 : .085;
   if (e.kind == 5)
      e.a = display_muzzle(g, e.a);
   burst_fx(g, e);
   if (e.kind)
      g->sim->fx[g->sim->nextFx++ % COUNT(g->sim->fx)] = e;
   if (g->audio && e.sound >= 0 && e.sound < COUNT(g->sounds) && g->sounds[e.sound])
      fw_audio_play_at(
          g->audio, 0, g->sounds[e.sound], (fw_audio_source_t){.position = e.a, .gain = .8, .min_distance = 3});
}
void cue(App *g, V a, V b, int kind, int sound)
{
   Effect e = {a, b, kind, sound, 0};
   effect(g, e);
   emit(g, e, -1);
}
float view_fov(App *g)
{
   int gun = held(self(g))->type;
   float zoom = gun == SNIPER ? 42 : gun == HUNT ? 32 : gun >= BENELLI ? 15 : 20;
   return (75 - zoom * g->sim->ads) * PI / 180;
}
fw_camera_t camera(const fw_game_t *game, float alpha)
{
   (void)alpha;
   App *g = game->state;
   Player *p = self(g);
   if (g->opts.characters)
      return (fw_camera_t){.eye = {0, 1.15, 3.4}, .pitch = -.14, .vertical_fov = .88};
   if (g->sim->menu == WARDROBE && !g->lighting.open)
   {
      float aspect = fw_game_viewport(game).aspect;
      return (fw_camera_t){.eye = {0, 50, 8}, .ortho_height = fmaxf(5.4, 8.85f / fmaxf(.5, aspect))};
   }
   if (!g->sim->m.phase && g->sim->menu == ROOM)
      return (fw_camera_t){.eye = {-1.25, 1.39, 2.7}, .yaw = -1.09, .pitch = -.108, .vertical_fov = 1.06};
   if (!g->sim->m.phase)
      return (fw_camera_t){
          .eye = {3, 6.6, 32}, .yaw = -.47 + .04 * sinf(g->sim->time * .13), .pitch = .042, .vertical_fov = 1.055};
   // Aim through the same angles used by weapons(), including guest input
   // quantization and the limits on a passenger's firing arc.
   return (fw_camera_t){
       .eye = eye(p),
       .yaw = p->aim ? p->yaw : g->sim->yaw,
       .pitch = p->aim ? p->pitch : g->sim->pitch,
       .vertical_fov = view_fov(g)};
}

void mesh(Models *m, int id, Pose3 pose)
{
   if ((unsigned)id >= COUNT(m->count) || !m->g->model[id] || m->n >= m->capacity)
      return;
   if (m->owner.value)
   {
      if (!m->owners)
         m->owners = fw_alloc_push_struct_array(m->frame, Id, m->capacity);
      m->owners[m->n] = m->owner;
   }
   m->count[id]++;
   m->id[m->n] = id;
   m->poses[m->n++] = pose;
}
fw_parts_t grouped(Models *m)
{
   int n = 0, k = 0;
   Pose3 *poses = fw_alloc_push_struct_array(m->frame, Pose3, m->n);
   Id *owners = m->owners ? fw_alloc_push_struct_array(m->frame, Id, m->n) : NULL;
   m->batch = fw_alloc_push_struct_array(m->frame, fw_part_batch_t, 240);
   for (int i = 0; i < COUNT(m->count); i++)
      if (m->count[i])
      {
         m->offset[i] = n;
         m->batch[k++] = (fw_part_batch_t){.part = m->g->model[i], .poses = poses + n,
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
static void firearm(Models *m, int id, Pose3 pose, float reload, float slide)
{
   mesh(m, id, pose);
   Pose3 mag = pose;
   mag.origin = sub(mag.origin, mul(mag.y, reload * .44));
   mesh(m, id + 50, mag);
   pose.origin = add(pose.origin, mul(pose.z, slide * .09));
   mesh(m, id + 66, pose);
}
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
   if (s->l < 100)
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

// A powered searchlight under each porch crossbeam. The motor and its
// lens follow match time so spectators see the same sweep as the host.
static void searchlights(Stage *s, const App *g, bool lit, float flicker)
{
   float t = g->sim->m.phase ? g->sim->m.ticks * DT : g->sim->time;
   for (int j = 0; j < 2; j++)
   {
      int side = j ? 1 : -1;
      float angle = .82f * sinf(t * .36f + j * 2.4f);
      V aim = unit(v(sinf(angle), -.39f, side * cosf(angle)));
      V pivot = v(0, 3.91f, side * 16.86f);
      V lens = add(pivot, mul(aim, .29f));
      V c = v(.77f, .88f, 1);
      V metal = v(.021f, .025f, .034f);
      beam(s, add(pivot, up(.33f)), pivot, .09f, metal);
      beam(s, sub(pivot, mul(aim, .19f)), lens, .29f, metal);
      beam(s, lens, add(lens, mul(aim, .022f)), .225f, lit ? mul(c, 3 * flicker) : metal);
      if (lit)
         s->lamp[s->l++] = (fw_light_t){
             .type = FW_LIGHT_SPOT,
             .position = add(lens, mul(aim, .06f)),
             .direction = aim,
             .radius = 21,
             .inner_angle = .13f,
             .outer_angle = .32f,
             .intensity = 46.f * flicker,
             .color = c,
             .shadow_key = 30 + j,
             .cast_shadows = true,
             .volumetric = true};
   }
}
static void particles(Stage *s, const App *g)
{
   float t = g->sim->time;
   float flux = 2.34 + .24 * sinf(11 * t) + .18 * cosf(17 * t) + .14 * sinf(27 * t);
   lamp(s, v(-5.47, 1.14 + .06 * sinf(13 * t), .08 * cosf(9 * t)), v(1, .315, .053), flux, 7);
   s->lamp[s->l - 1].cast_shadows = true;
   s->lamp[s->l - 1].shadow_key = 20;
   lamp(s, v(13, .83, 25), v(1, .34, .073), flux, 8);
   for (int i = 0; i < FIELDS; i++)
      if (g->sim->m.area[i].type == FIRE)
         lamp(s, add(g->sim->m.area[i].pos, up(.7)), v(1, .27, .031), flux, 6);
   for (int i = 0; i < COUNT(g->sim->fx); i++)
   {
      Effect e = g->sim->fx[i];
      if (e.time <= 0)
         continue;
      if (e.kind == 1)
      {
         float t = clamp(1 - e.time / .085, 0, 1);
         beam(s, fw_lerp(e.a, e.b, fmaxf(0, t - .16)), fw_lerp(e.a, e.b, t), .01, v(2, 1, .4));
      }
      else if (e.kind == 6)
         beam(s, e.a, e.b, .038, v(.06, 2.3, 4));
      else if (e.kind == 5)
         lamp(s, e.a, v(1, .62, .21), 1.3, 3);
      else if (e.kind == 4)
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
void draw(const fw_scene_context_t *ctx, fw_scene_draw_t *scene)
{
   const App *g = ctx->state;
   bool timeline = g->rewindEnabled && g->lighting.open && g->sim->world;
   const Match *m = &g->sim->m;
   fw_alloc_t *f = ctx->frame;
   const Lodge *l = &g->sim->lodge;
   Models models = {
       .g = g, .scene = scene, .frame = f, .alpha = ctx->alpha, .capacity = 2200, .poses = fw_alloc_push_struct_array(f, Pose3, 2200)};
   Stage stage = {
       .box = fw_alloc_push_struct_array(f, fw_instance_t, 3800),
       .owners = fw_alloc_push_struct_array(f, Id, 3800),
       .lamp = fw_alloc_push_struct_array(f, fw_light_t, 100)};
   Stage *s = &stage;
   bool lit = lighting_powered(g);
   fw_environment_t *env = fw_alloc_push_struct(f, fw_environment_t);
   lighting_environment(g, env);
   scene->environment = env;
   scene->sun_resolution = 2048;
   scene->local_shadow_resolution = 256;
   scene->local_shadow_interval = 2;
   scene->shadow_distance = 35;
   if (g->opts.characters || (g->sim->menu == WARDROBE && !g->lighting.open))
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
   for (int i = 0; i < l->nm; i++)
   {
      int id = l->mesh[i];
      float k = l->scale[i], a = l->angle[i];
      V dim = size3(k);
      if (id <= 16)
         dim = v(k * .32, k, k * .32);
      if (id == 17)
         dim = v(k * .78, k, k * .7);
      if (id == 31)
         dim = v(k * .45, k, k * .45);
      if (id == 25)
         dim = v(1.3, .9, k);
      if (id == 26 || id == 27)
         dim = v(1.8, 1.1, 1.1);
      if (id == 29)
         dim = v(2, 1, 1);
      Pose3 pose = basis(l->xyz[i], dim, a);
      if (id <= 16)
         pose.y.x += .071f * sinf(g->sim->time * 1.3f + i);
      mesh(&models, id, pose);
   }
   for (int i = 0; i < PROPS; i++)
   {
      const Furniture *o = g->sim->furn + i;
      models.owner = o->id;
      Pose p = m->prop[i];
      // F12 can translate a body on the current tick without publishing
      // another physics result. Draw that edit without writing the world.
      if (timeline)
         p.pos = fw_entity_position(g->reg, o->id);
      V d = o->size;
      if (o->kind == LOG)
      {
         s->owners[s->n] = o->id;
         s->box[s->n++] = (fw_instance_t){
             .center = p.pos,
             .size = d,
             .yaw = 2 * atan2f(p.q[1], p.q[3]),
             .tint = {.17, .09, .036},
             .tile = FW_CONCRETE};
         continue;
      }
      mesh(
          &models,
          ((int[]){18, 19, 20, 21, 23, 24, 25, 29})[o->kind],
          (Pose3){p.pos, axis(p, v(d.x, 0, 0)), axis(p, up(d.y)), axis(p, v(0, 0, d.z)), {0}});
   }
   float flicker = 1;
   if (lit && !g->lighting.open && m->phase && m->ticks >= 252 && m->ticks < 300)
      flicker = .22f + .78f * noise(m->ticks / 5);
   fw_light_t sources[LAMP_COUNT];
   for (int i = 0; i < LAMP_COUNT; i++)
   {
      sources[i] = lighting_source(g, i);
      if (sources[i].intensity > 0)
         s->lamp[s->l++] = lighting_lamp(g, i, sources[i], flicker);
   }
   if (!lit)
   {
      V control = g->map->controls[m->power == POWER_GENERATOR ? CONTROL_GENERATOR : CONTROL_BREAKER];
      lamp(s, add(control, v(0, .28, .85)), v(1, .108, .03), .29f + .23f * sinf(g->sim->time * 4), 2.85);
   }
   searchlights(s, g, lit, flicker);
   models.owner = g->sim->atv;
   const Quad *q = &m->bike;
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
   if (!m->phase && g->sim->menu == ROOM)
   {
      if (g->sim->local.avatar < g->charactersReady)
         survivor(&models, 0, v(-4.38, .012, 2.59), 1.60f + .045f * sinf(g->sim->time * .7), 1.95, NULL, g->sim->local.avatar);
      lamp(s, v(-2.7, 2, 1.3), v(1, .8, .6), 1.75, 4);
   }
   if (m->phase)
   {
      for (int i = 0; i < MAXP; i++)
      {
         const Player *p = m->player + i;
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
         if (!timeline && !g->thirdPerson && i == g->sim->me)
            continue;
         models.owner = g->sim->pawn[i];
         V pos = timeline && p->hp && !p->seat ? fw_entity_position(g->reg, models.owner) : p->pos;
         survivor(&models, i, add(pos, up(-.90)), p->yaw, 1.8, p, p->avatar);
      }
      for (int i = 0; i < ENEMIES; i++)
      {
         const Robot *r = m->enemy + i;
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
               beam(s, lens, m->player[r->target].pos, .012f + .019f * charge, mul(c, .37f + charge));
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
      }
      for (int i = 0; i < COUNT(g->sim->fx); i++)
      {
         Effect e = g->sim->fx[i];
         if (e.kind == 7 && e.time > 0)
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
         models.owner = g->sim->pool.drops[i];
         int first = s->n;
         if (id <= AXE)
         {
            // Rest weapons on their side, centred on the shared pickup point.
            float length = id == AXE ? .76f : item[id].length;
            Pose3 gun = basis(add(drop->pos, up(-.038f)), size3(length), i * 2.4f + .84f);
            V x = gun.x;
            gun.x = gun.y;
            gun.y = mul(x, -1);
            gun.origin = add(gun.origin, mul(gun.z, .5f));
            firearm(&models, id, gun, 0, 0);
         }
         else
            loose(&models, s, id, add(drop->pos, up(.12)), g->sim->time * .93 + i, .78);
         own_boxes(s, first, models.owner);
      }
   }
   atmosphere(ctx, scene);
   particles(s, g);
   fw_rigid_batch_t *b = fw_scene_rigid_batches(scene, f, 2);
   fw_instance_t *art = fw_alloc_push_struct_array(f, fw_instance_t, l->n);
   memcpy(art, l->art, sizeof(*art) * l->n);
   for (int j = 0; j < l->nl; j++)
   {
      int source = l->lights[j].source;
      lighting_glass(art + l->lights[j].box, source < 0 ? NULL : &sources[source], lit);
   }
   b[0] = fw_rigid_boxes(art, l->n);
   b[0].flags |= FW_RIGID_STATIC;
   b[1] = fw_rigid_boxes(s->box, s->n);
   b[1].entities = s->owners;
   scene->parts = grouped(&models);
   scene->lights = s->lamp;
   scene->light_count = s->l;
}
