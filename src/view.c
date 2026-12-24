#include "poses.h"

bool media(App *g)
{
   const fw_part_library_t *lib = fw_renderer_load_parts(g->game->renderer, "assets/grenville.glb");
   const fw_part_library_t *rig = fw_renderer_load_parts(g->game->renderer, "assets/motion.glb");
   g->winter = fw_renderer_load_particle_atlas(g->game->renderer, "assets/winter.png", 4, 2);
   if (!lib || !rig || !g->winter)
   {
      fprintf(stderr, "Could not load the lodge library\n");
      return false;
   }
   for (int i = 1; i < COUNT(g->model); i++)
   {
      char name[48];
      snprintf(name, sizeof name, "part%d", i);
      g->model[i] = fw_part_find(i >= 84 ? rig : lib, name);
      if ((i <= 34 || (i >= 36 && i <= 45) || (i >= 84 && i <= 93) || (i >= 100 && i < 232)) && !g->model[i])
      {
         fprintf(stderr, "Missing %s\n", name);
         return false;
      }
   }
   if (g->opts.style)
      return true;
   g->audio = fw_audio_open((unsigned[]){48, 4}, 2);
   if (!g->audio)
      return true;
   fw_audio_configure_spatial(g->audio, &(fw_audio_spatial_config_t){.mode = FW_AUDIO_STEREO});
   for (int i = 0; i < 13; i++)
   {
      char path[80];
      snprintf(path, sizeof path, "assets/fx/%d.wav", i);
      g->sounds[i] = fw_audio_load(g->audio, path);
   }
   if (g->sounds[12])
      fw_audio_play_at(
          g->audio, 0, g->sounds[12], (fw_audio_source_t){.position = {-6, .98, 0}, .gain = .47, .loop = true});
   if (g->sounds[9])
      fw_audio_play(g->audio, 0, g->sounds[9], .16, true);
   return true;
}
void sound(App *g)
{
   fw_camera_t c = camera(g->game, 1);
   V f = fw_camera_forward(c);
   fw_audio_master_gain(g->audio, g->vol);
   fw_audio_bus_gain(g->audio, 0, g->sfx);
   fw_audio_bus_gain(g->audio, 1, g->uiVol);
   for (int i = 0; i < FIELDS; i++)
   {
      Field *field = g->m.area + i;
      if (playing(g) && field->type == FIRE && g->sounds[12])
      {
         if (!fw_audio_playing(g->audio, g->flames[i]))
            g->flames[i] = fw_audio_play_at(
                g->audio, 0, g->sounds[12], (fw_audio_source_t){.position = field->pos, .gain = .5, .loop = true});
         else
            fw_audio_position(g->audio, g->flames[i], field->pos);
      }
      else if (fw_audio_playing(g->audio, g->flames[i]))
         fw_audio_stop(g->audio, g->flames[i]);
   }
   fw_audio_listener(g->audio, c.eye, f, cross(right(c.yaw), f));
   if (playing(g) && self(g)->walk && g->now % 24 == 0 && g->sounds[8])
      fw_audio_play(g->audio, 0, g->sounds[8], .2, false);
   if (playing(g) && fabsf(g->m.bike.speed) > .5f && g->sounds[10])
   {
      if (!fw_audio_playing(g->audio, g->motor))
         g->motor = fw_audio_play_at(
             g->audio, 0, g->sounds[10], (fw_audio_source_t){.position = g->m.bike.pos, .gain = .64, .loop = true});
      fw_audio_position(g->audio, g->motor, g->m.bike.pos);
   }
   else if (fw_audio_playing(g->audio, g->motor))
      fw_audio_stop(g->audio, g->motor);
}
void effect(App *g, Effect e)
{
   e.time = e.kind == 4 ? .65 : e.kind == 2 ? .21 : e.kind == 6 ? .12 : .085;
   if (e.kind == 5)
      e.a = display_muzzle(g, e.a);
   burst_fx(g, e);
   if (e.kind)
      g->fx[g->nextFx++ % COUNT(g->fx)] = e;
   if (g->audio && e.sound >= 0 && e.sound < 12 && g->sounds[e.sound])
      fw_audio_play_at(
          g->audio, 0, g->sounds[e.sound], (fw_audio_source_t){.position = e.a, .gain = .8, .min_distance = 3});
}
void cue(App *g, V a, V b, int kind, int sound)
{
   Effect e = {a, b, kind, sound, 0};
   effect(g, e);
   emit(g, e, -1);
}
fw_camera_t camera(const fw_game_t *game, float alpha)
{
   (void)alpha;
   App *g = game->state;
   Player *p = self(g);
   if (g->menu == WARDROBE)
   {
      float aspect = fw_game_viewport(game).aspect;
      return (fw_camera_t){.eye = {0, 50, 8}, .ortho_height = fmaxf(5.4, 8.85f / fmaxf(.5, aspect))};
   }
   if (!g->m.phase && g->menu == ROOM)
      return (fw_camera_t){.eye = {-1.25, 1.39, 2.7}, .yaw = -1.09, .pitch = -.108, .vertical_fov = 1.06};
   if (!g->m.phase)
      return (fw_camera_t){
          .eye = {3, 6.6, 32}, .yaw = -.47 + .04 * sinf(g->time * .13), .pitch = .042, .vertical_fov = 1.055};
   float fov = 75 - (held(p)->type >= BENELLI ? 15 : 20) * g->ads;
   return (fw_camera_t){.eye = eye(p), .yaw = g->yaw, .pitch = g->pitch, .vertical_fov = fov * PI / 180};
}

void mesh(Models *m, int id, Pose3 pose)
{
   if ((unsigned)id >= COUNT(m->count) || !m->g->model[id] || m->n >= m->capacity)
      return;
   m->count[id]++;
   m->id[m->n] = id;
   m->poses[m->n++] = pose;
}
fw_parts_t grouped(Models *m)
{
   int n = 0, k = 0;
   Pose3 *poses = fw_alloc_push_struct_array(m->frame, Pose3, m->n);
   m->batch = fw_alloc_push_struct_array(m->frame, fw_part_batch_t, 240);
   for (int i = 0; i < COUNT(m->count); i++)
      if (m->count[i])
      {
         m->offset[i] = n;
         m->batch[k++] = (fw_part_batch_t){.part = m->g->model[i], .poses = poses + n, .count = m->count[i]};
         n += m->count[i];
      }
   for (int i = 0; i < m->n; i++)
      poses[m->offset[m->id[i]]++] = m->poses[i];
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
   fw_light_t *lamp;
   int n, l;
} Stage;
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
static void particles(Stage *s, const App *g)
{
   float t = g->time;
   float flux = 2.34 + .24 * sinf(11 * t) + .18 * cosf(17 * t) + .14 * sinf(27 * t);
   lamp(s, v(-5.47, 1.14 + .06 * sinf(13 * t), .08 * cosf(9 * t)), v(1, .315, .053), flux, 7);
   s->lamp[s->l - 1].cast_shadows = true;
   s->lamp[s->l - 1].shadow_key = 20;
   lamp(s, v(13, .83, 25), v(1, .34, .073), flux, 8);
   for (int i = 0; i < FIELDS; i++)
      if (g->m.area[i].type == FIRE)
         lamp(s, add(g->m.area[i].pos, up(.7)), v(1, .27, .031), flux, 6);
   for (int i = 0; i < COUNT(g->fx); i++)
   {
      Effect e = g->fx[i];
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
   if (id <= AXE)
      firearm(m, id, basis(p, size3(scale * (id == AXE ? .76f : item[id].length)), yaw), 0, 0);
   else if (id == CORE)
   {
      cube(s, p, mul(v(.17, .29, .17), scale), v(.08, 2, 2.9), yaw);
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
   const Match *m = &g->m;
   fw_alloc_t *f = ctx->frame;
   const Lodge *l = &g->lodge;
   Models models = {.g = g, .frame = f, .capacity = 2200, .poses = fw_alloc_push_struct_array(f, Pose3, 2200)};
   Stage stage = {
       .box = fw_alloc_push_struct_array(f, fw_instance_t, 3800),
       .lamp = fw_alloc_push_struct_array(f, fw_light_t, 100)};
   Stage *s = &stage;
   fw_environment_t *env = fw_alloc_push_struct(f, fw_environment_t);
   *env = (fw_environment_t){
       .ambient = {.18, .232, .35},
       .sun =
           {.type = FW_LIGHT_SUN,
            .direction = {-.44, -.81, -.38},
            .color = {.54, .68, .95},
            .intensity = .49 + .072 * sinf(g->time * .19f) + .046 * sinf(g->time * .342f),
            .cast_shadows = true},
       .night = true,
       .atmosphere_tint = {.56, .69, .89},
       .fog_color = {.048, .092, .174},
       .clouds = true,
       .weather_seconds = g->time,
       .fog_start = 13,
       .fog_end = 55,
       .fog_strength = .89};
   scene->environment = env;
   scene->sun_resolution = 2048;
   scene->local_shadow_resolution = 256;
   scene->local_shadow_interval = 2;
   scene->shadow_distance = 35;
   if (g->menu == WARDROBE)
   {
      env->ambient = v(.57, .61, .68);
      env->atmosphere_tint = v(.14, .28, .31);
      env->fog_strength = 0;
      env->sun.cast_shadows = false;
      for (int i = 0; i < 10; i++)
      {
         V p = v(1.76 * (i % 5 - 2), i < 5 ? 50.23 : 47.93, 0);
         mesh(&models, 36 + i, basis(p, v(1.7, 1.69 + .005 * sinf(2 * g->time + i), 1.7), .21f * sinf(g->time + i)));
      }
      scene->parts = grouped(&models);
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
         pose.y.x += .071f * sinf(g->time * 1.3f + i);
      mesh(&models, id, pose);
   }
   for (int i = 0; i < PROPS; i++)
   {
      const Furniture *o = g->furn + i;
      Pose p = m->prop[i];
      V d = o->size;
      if (o->kind == LOG)
      {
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
   bool lit = m->power == 0 || m->power == 3;
   V gold = v(1, .56, .21);
   if (lit)
   {
      for (int j = -1; j <= 1; j++)
      {
         lamp(s, v(.046 * sinf(g->time * 1.7 + j), 3.32, j * 8.8), gold, 1.35 + .085 * sinf(g->time * 3.2 + j), 10);
         s->lamp[s->l - 1].cast_shadows = j == 0;
         s->lamp[s->l - 1].shadow_key = 4 + j;
      }
      for (int j = -1; j <= 1; j += 2)
         for (int k = -1; k <= 1; k += 2)
            lamp(s, v(j * 12, 3.6, k * 7), gold, 1.52, 10);
   }
   if (lit)
      for (int i = 0; i < 4; i++)
         for (int j = -1; j <= 1; j += 2)
         {
            float x = ((float[]){-14.12, -2.05, 2.05, 14.12})[i];
            lamp(s, v(x, 2.65, j * 17.37), gold, 2.28 + .12 * sinf(4.2 * g->time + i * 3 + j), 6.7);
            if (i == 1)
            {
               s->lamp[s->l - 1].cast_shadows = true;
               s->lamp[s->l - 1].shadow_key = 10 + j;
            }
         }
   lamp(s, v(4.42, 1.54, -1), v(.49, .14, 1), 1.18, 3.4);
   lamp(s, v(4, 1.42, 1), v(1, .033, .016), .75, 2);
   if (lit)
      lamp(s, v(3, 2.36, -21.85), gold, 1.15, 6);
   mesh(&models, 22, basis(m->phase ? m->bike.pos : v(0, .56, 21), v(1.25, 1.2, 2.25), m->bike.yaw + PI));
   if (!m->phase && g->menu == ROOM)
   {
      mesh(
          &models,
          36 + g->local.avatar,
          basis(
              v(-4.38, .012, 2.59), v(1.95, 1.95 + .007 * sinf(2 * g->time), 1.95), -1.37 + .045 * sinf(g->time * .7)));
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
                .cast_shadows = true};
         }
         if (i == g->me)
            continue;
         survivor(&models, i, add(p->pos, up(-.90)), p->yaw, 1.8, p, p->avatar);
      }
      for (int i = 0; i < ENEMIES; i++)
      {
         const Robot *r = m->enemy + i;
         if (!r->hp)
            continue;
         float h = botHeight(r->kind);
         V p = r->pos;
         float w = r->kind == DRONE ? .88f : h;
         if (r->kind == DRONE)
         {
            mesh(&models, 80, basis(p, v(.64, .39, .66), r->yaw));
            mesh(&models, 83, basis(add(p, mul(forward(r->yaw), .31)), size3(.31), r->yaw));
            for (int sign = -1; sign <= 1; sign += 2)
            {
               V hub = add(p, mul(right(r->yaw), .58 * sign));
               mesh(&models, 81, basis(hub, v(.59, .21, .59), r->yaw));
               mesh(&models, 82, basis(hub, v(.49, .13, .49), g->time * 31 * sign));
            }
         }
         else
            automaton(&models, MAXP + i, r);
         V c = ((V[]){{4, .15, .04}, {.08, 2.5, 4}, {4, 1, .05}, {.07, .9, 3}, {.4, 2, 1}})[r->kind];
         V face = add(add(p, up(h * .365)), mul(forward(r->yaw), w * .18));
         cube(s, face, v(.19 * w, .053 * h, .09 * w), c, r->yaw);
         if (r->kind == LASER)
            cube(s, add(add(p, up(.42)), mul(right(r->yaw), .38)), v(.15, .17, .64), v(.1, .34, .42), r->yaw);
         if (r->kind == BOMB)
            cube(s, add(p, up(.78)), size3(.18), r->timer > 0 ? v(6, .33, .05) : c, r->yaw);
         if (r->kind == HEAVY)
            for (int sign = -1; sign <= 1; sign += 2)
               cube(s, add(add(p, up(.28)), mul(right(r->yaw), sign * .5)), v(.36, .48, .44), v(.1, .19, .29), r->yaw);
         if (r->timer > 0 || r->flash > 0)
            lamp(s, face, c, .72, 3);
         if (r->kind == LASER && r->timer > 0)
            beam(s, face, m->player[r->target].pos, .032, c);
      }
      for (int i = 0; i < DROPS; i++)
         if (m->loot[i].gear.type)
            loose(&models, s, m->loot[i].gear.type, add(m->loot[i].pos, up(.12)), g->time * .93 + i, .78);
   }
   particles(s, g);
   scene->particles = (fw_particle_draw_t){.system = g->dust, .atlas = g->winter, .tick = g->now, .alpha = ctx->alpha};
   fw_rigid_batch_t *b = fw_scene_rigid_batches(scene, f, 2);
   fw_instance_t *art = fw_alloc_push_struct_array(f, fw_instance_t, l->n);
   memcpy(art, l->art, sizeof(*art) * l->n);
   if (!lit)
   {
      for (int j = 0; j < l->nl; j++)
      {
         fw_instance_t *glass = art + l->lights[j];
         glass->tint = v(.19, .19, .17);
         glass->tile = FW_CONCRETE;
      }
      env->ambient = v(.111, .164, .26);
   }
   b[0] = fw_rigid_boxes(art, l->n);
   b[1] = fw_rigid_boxes(s->box, s->n);
   scene->parts = grouped(&models);
   scene->lights = s->lamp;
   scene->light_count = s->l;
}
