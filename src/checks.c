#include "grenville.h"
#include <fieldwork/paths.h>
#include "fieldwork_world.h"
#define CHECK(x)                                                                          \
   do                                                                                     \
   {                                                                                      \
      if (!(x))                                                                           \
      {                                                                                   \
         fprintf(stderr, "Check failed on tick %u, line %d: %s\n", g->sim->now, __LINE__, #x); \
         fw_game_exit(g->game, 1);                                                        \
         return;                                                                          \
      }                                                                                   \
      g->checks++;                                                                        \
   } while (0)
// Standalone math and wire checks have no game runtime to supply a level.
App *test_app(fw_alloc_t *frame)
{
   typedef struct { App host; Level level; } Fixture;
   Fixture *f = fw_alloc_push_struct(frame, Fixture);
   if (!f)
      return NULL;
   f->host.level = &f->level;
   f->host.sim = &f->level.sim;
   return &f->host;
}

static bool route_clip_checks(fw_alloc_t *frame)
{
   App *app = test_app(frame);
   if (!app)
      return false;
   // Siege trace with no vertical movement. Expand the wall by the bot's
   // half extents so the point trace crosses the same face at t = .43983167.
   V start = v(1.90540123f, .9f, -28.1447182f), step = v(-1.11287606f, 0, 28.7603626f);
   V half = add(v(4.555f, 2.35f, .155f), v(.34f, .89f, .34f));
   Lodge *l = &app->level->lodge;
   l->solid[l->ns++] = (Wall){.p = {6.105f, 2.35f, -15}, .sz = mul(half, 2)};
   bool ok = sightline(app, start, add(start, mul(step, .4398f))) &&
             !sightline(app, start, add(start, mul(step, .4399f))) &&
             !sightline(app, start, add(start, step));
   // Escape an initial overlap, but do not move deeper into the box.
   l->solid[0] = (Wall){.sz = {2, 2, 2}};
   V inside = v(.9f, 0, 0);
   ok = ok && sightline(app, inside, v(2, 0, 0)) && !sightline(app, inside, ZERO);
   return ok;
}

static void predict_step(App *g, Cmd cmd)
{
   Multiplayer *mp = &g->mp;
   ++mp->seq;
   mp->prediction.history[mp->seq % INPUT_HISTORY] = (Sample){mp->seq, ++g->sim->now, cmd};
   client_tick(g, cmd);
}

static bool guest_camera_checks(fw_alloc_t *frame)
{
   App *g = test_app(frame);
   if (!g)
      return false;
   fw_game_t game = {.state = g};
   g->connected = g->guest = true;
   g->input.me = 1;
   g->sim->m.phase = PREP;
   Multiplayer *mp = &g->mp;
   mp->prediction.grounded = true;
   // The settled capsule sits below its nominal half-height and just
   // inside the expanded wall. Snapshot acknowledgments arrive in batches.
   g->level->lodge.solid[g->level->lodge.ns++] = (Wall){.sz = {2, 4, 6}};
   Player *p = self(g);
   *p = mp->target.player[1] = (Player){.hp = 5, .pos = {1.30f, .88f, 0}};
   bool ok = true;
   for (int i = 1; i <= 12; ++i)
   {
      if (i % 3 == 1)
         reconcile(g, mp->seq, false);
      predict_step(g, (Cmd){.strafe = i > 6 ? -1 : 0});
      ok &= p->pos.x == 1.30f && fabsf(camera(&game, .5f).eye.y - 1.5f) < .00001f;
   }
   V before = eye(p);
   predict_step(g, (Cmd){.move = 1, .strafe = -1});
   ok &= p->pos.x == 1.30f && p->pos.z < 0;
   ok &= len(sub(camera(&game, .5f).eye, fw_lerp(before, eye(p), .5f))) < .00001f;
   predict_step(g, (Cmd){.strafe = 1, .actions = JUMP});
   ok &= p->pos.x > 1.30f && p->pos.y > .9f;
   mp->target.player[1].pos = v(6, .88f, 2);
   reconcile(g, mp->seq, false);
   client_tick(g, (Cmd){0});
   ok &= camera(&game, 0).eye.x == 6;
   // Stop after ten strides while snapshots are stalled. Neither the
   // prediction horizon nor wrapping the command ring can undo those steps.
   reconcile(g, mp->seq, true);
   for (int i = 0; i < 10; ++i)
      predict_step(g, (Cmd){.move = 1});
   float stop = p->pos.z;
   for (int i = 0; i < INPUT_HISTORY + 10; ++i)
   {
      predict_step(g, (Cmd){0});
      ok &= p->pos.z == stop;
   }
   mp->target.player[1].pos = v(12, .88f, stop);
   reconcile(g, mp->prediction.ack + 1, false);
   predict_step(g, (Cmd){.move = 1});
   ok &= p->pos.x == 12 && p->pos.z < stop;
   return ok;
}

static float reload_progress(App *g, float alpha)
{
   Player p = display_player(g, g->input.me, alpha);
   return p.load > 0 ? 1 - p.load / item[held(&p)->type].reload : 0;
}

static bool camera_state_checks(fw_alloc_t *frame)
{
   App *g = test_app(frame);
   if (!g)
      return false;
   Simulation *s = g->sim;
   s->m.phase = PREP;
   for (int i = 0; i < 2; ++i)
      s->m.player[i] = (Player){.in = 1, .hp = 5, .generation = 1, .gear = {equip(PISTOL)}};
   for (int tick = 0; tick < 30; ++tick)
   {
      // Identical input produces identical recorded cameras, regardless
      // of which player currently owns the local viewport.
      s->yaw = tick * .02f;
      s->pitch = tick * .01f;
      g->input.me = tick & 1;
      for (int i = 0; i < 2; ++i)
      {
         Player *p = s->m.player + i;
         p->yaw = s->yaw;
         p->pitch = s->pitch;
         p->aim = tick > 2;
         p->hits = tick >= 12;
         p->kills = tick >= 15;
         p->kick = tick == 8 ? .3f : 0;
      }
      cameras_tick(g, tick != 0);
      if (memcmp(s->cameras, s->cameras + 1, sizeof s->cameras[0]) ||
          camera_motion(g) != s->cameras + g->input.me)
         return false;
   }
   CameraMotion first = s->cameras[0];
   g->guest = true;
   g->input.me = 1;
   ++s->m.player[1].generation;
   s->m.player[1].hits = s->m.player[1].kills = 0;
   cameras_tick(g, true);
   // A guest updates only its own camera. Slot reuse cannot inherit
   // feedback timers or recoil from the previous occupant.
   return !memcmp(&first, s->cameras, sizeof first) && s->cameras[1].generation == 2 &&
          !s->cameras[1].hitTime && !s->cameras[1].killTime &&
          len(s->cameras[1].view.weaponMotion.offset) == 0;
}

static bool guest_reload_checks(fw_alloc_t *frame)
{
   App *g = test_app(frame);
   if (!g)
      return false;
   g->guest = g->connected = true;
   g->input.me = 1;
   g->sim->m.phase = PREP;
   Player *p = self(g);
   p->hp = 5;
   bool ok = true;
   for (int id = PISTOL; id < ITEMS; ++id)
   {
      if (!is_gun(id))
         continue;
      *held(p) = equip(id);
      held(p)->ammo = 0;
      p->load = item[id].reload;
      cameras_tick(g, false);
      float last = reload_progress(g, 1);
      // Quantized snapshots with varying gaps. Even ticks with no new
      // packet advance the hands, without reloading the actual weapon.
      for (int tick = 1; tick <= 20; ++tick)
      {
         if (tick % 6 == 2 || tick % 6 == 0)
            p->load = roundf((item[id].reload - tick * DT) * 50) / 50;
         float timer = p->load;
         cameras_tick(g, true);
         float mid = reload_progress(g, .5f), now = reload_progress(g, 1);
         ok &= last < mid && mid < now && now - last <= 1.501f * DT / item[id].reload;
         ok &= p->load == timer && held(p)->ammo == 0;
         last = now;
      }
      if (is_shotgun(id))
      {
         ++held(p)->ammo;
         p->load = item[id].reload;
         cameras_tick(g, true);
         ok &= reload_progress(g, .5f) == 0 && camera_motion(g)->view.weaponMotion.feeding;
      }
      p->load = 0;
      cameras_tick(g, true);
      ok &= reload_progress(g, .5f) == 0 && !camera_motion(g)->view.weaponMotion.feeding;
   }
   return ok;
}

static bool guest_pose_checks(fw_alloc_t *frame)
{
   App *g = test_app(frame);
   if (!g)
      return false;
   g->guest = g->connected = true;
   g->input.me = 1;
   Match *m = &g->sim->m;
   m->phase = PREP;
   Player *p = m->player + 2;
   *p = (Player){.in = 1, .hp = 5, .generation = 1, .swipe = .3f, .kick = .14f, .flash = .6f,
                 .load = 1.2f, .throwTime = .08f, .charge = .12f, .yaw = -3.1f};
   *held(p) = equip(PISTOL);
   guest_actions_tick(g, false);
   guest_actions_tick(g, true);
   g->mp.previous.valid = true;
   g->mp.previous.player[2].yaw = 3.1f;
   g->mp.previous.prop[0].q[3] = -1;
   m->prop[0].q[3] = 1;
   m->prop[0].pos.x = m->loot[0].pos.x = m->enemy[0].pos.x = m->bike.pos.x = p->pos.x = 2;
   Player original = *p, shown = display_player(g, 2, .5f);
   bool ok = shown.pos.x == 1 && fabsf(shown.yaw - PI) < .0001f && shown.load < p->load &&
             shown.charge > p->charge && shown.swipe < p->swipe && shown.throwTime > p->throwTime &&
             shown.kick < p->kick && shown.flash < p->flash && !memcmp(&original, p, sizeof original);
   Pose box = display_prop(g, 0, .5f);
   ok &= box.pos.x == 1 && fabsf(box.q[3]) == 1 && display_robot(g, 0, .5f).pos.x == 1 &&
         display_drop(g, 0, .5f).x == 1;
   Quad bike = display_bike(g, .5f);
   ok &= bike.pos.x == 1;
   for (int i = 1; i <= 2; ++i)
   {
      p->seat = i;
      ok &= len(sub(display_player(g, 2, .5f).pos, seat_pos(&bike, i - 1))) < .00001f;
   }
   p->seat = 0;
   p->pos.x = 10;
   shown = display_player(g, 2, .1f);
   ok &= shown.pos.x == 10 && shown.yaw == p->yaw;
   m->bike.pos.x = m->prop[0].pos.x = 10;
   m->bike.yaw = 1;
   m->prop[0].q[3] = 0;
   m->prop[0].q[1] = 1;
   bike = display_bike(g, .1f);
   box = display_prop(g, 0, .1f);
   ok &= bike.pos.x == 10 && bike.yaw == 1 && box.pos.x == 10 && box.q[1] == 1;
   ++p->generation;
   guest_actions_tick(g, true);
   ok &= fabsf(display_player(g, 2, .5f).load - p->load) < .00001f;
   p->sel++;
   *held(p) = equip(BENELLI);
   p->load = .66f; // A .65 second shell can round up on the wire.
   guest_actions_tick(g, true);
   guest_actions_tick(g, true);
   ok &= !g->mp.actions[2].feeding;
   p->load = .1f;
   guest_actions_tick(g, true);
   ok &= !g->mp.actions[2].feeding;
   p->load = item[BENELLI].reload;
   guest_actions_tick(g, true);
   ok &= g->mp.actions[2].feeding;
   p->load = 0;
   guest_actions_tick(g, true);
   ok &= !g->mp.actions[2].reload.active && !g->mp.actions[2].feeding;
   p->hp = 0;
   guest_actions_tick(g, true);
   ok &= !g->mp.actions[2].swipe.active && !g->mp.actions[2].charge.active;
   Robot *r = m->enemy;
   *r = (Robot){.hp = 3, .kind = LASER, .timer = .28f, .flash = .1f};
   guest_actions_tick(g, false);
   float last = windup(r);
   for (int i = 0; i < 5; ++i)
   {
      guest_actions_tick(g, true);
      Robot visible = display_robot(g, 0, .5f);
      ok &= windup(&visible) > last && visible.flash < r->flash && r->timer == .28f;
      last = windup(&visible);
   }
   ++m->wave;
   guest_actions_tick(g, true);
   ok &= fabsf(display_robot(g, 0, .5f).timer - r->timer) < .00001f;
   r->timer = 0;
   r->rest = 1.2f;
   guest_actions_tick(g, true);
   guest_actions_tick(g, true);
   Robot visible = display_robot(g, 0, .5f);
   ok &= !visible.timer && visible.rest < r->rest && r->rest == 1.2f;
   return ok;
}

static bool weapon_motion_checks(fw_alloc_t *frame)
{
   App *app = test_app(frame);
   if (!app)
      return false;
   Player *p = self(app);
   p->hp = 1;
   WeaponMotion *s = &camera_motion(app)->view.weaponMotion;
   float lag[ITEMS] = {0};
   bool ok = true;
   for (int id = PISTOL; id < ITEMS; id++)
   {
      if (!is_gun(id))
         continue;
      p->gear[0] = equip(id);
      app->sim->yaw = PI - .01f;
      cameras_tick(app, false);
      ok &= len(s->offset) == 0 && len(s->velocity) == 0;
      app->sim->yaw = -PI + .01f;
      cameras_tick(app, true);
      ok &= s->offset.x < 0 && s->offset.x > -.005f;
      for (int i = 0; i < 8; i++)
      {
         app->sim->yaw += .025f;
         cameras_tick(app, true);
      }
      lag[id] = -s->offset.x;
      p->kick = .15f;
      cameras_tick(app, true);
      float first = s->offset.z, peak = first;
      bool rebound = false;
      for (int i = 0; i < FW_TICK_RATE; i++)
      {
         p->kick = fmaxf(0, p->kick - DT);
         cameras_tick(app, true);
         peak = fmaxf(peak, s->offset.z);
         rebound |= s->offset.z < 0;
      }
      ok &= first > 0 && peak > first && peak < 1.1f && rebound && len(s->offset) < .001f;
   }
   ok &= lag[SAW] > lag[M4] && lag[M4] > lag[NINE];
   app->sim->gait[0].landing = .24f;
   cameras_tick(app, true);
   ok &= s->offset.y < 0;
   p->gear[0] = equip(AXE);
   cameras_tick(app, true);
   ok &= len(s->offset) == 0 && len(s->velocity) == 0;
   return ok;
}

// Place actors explicitly to exercise host rules independently of rendering or real-time input.
static void aim(Player *p, V target)
{
   V d = unit(sub(target, eye(p)));
   p->yaw = atan2f(d.x, -d.z);
   p->pitch = asinf(d.y);
}
// The normal headless test must catch a missing capture even on machines
// without a GPU, mixer or multiplayer test setup.
static bool effect_checks(fw_alloc_t *frame)
{
   App *host = test_app(frame);
   if (!host)
      return false;
   host->opts.headless = true;
   fw_game_t game = {.state = host};
   V at = v(1, 2, 3);
   for (int kind = 0; kind < FX_COUNT; ++kind)
      effect(host, (Effect){at, up(1), kind, kind ? -1 : S_PICKUP});
   static const int retained[] = {FX_TRACER, FX_BLAST, FX_MUZZLE, FX_LASER, FX_DEPOSIT,
                                 FX_BLAST, FX_BLAST, FX_BLAST};
   if (host->sim->nextFx != COUNT(retained))
      return false;
   for (int i = 0; i < COUNT(retained); ++i)
      if (host->sim->fx[i].kind != retained[i] || host->sim->fx[i].time <= 0)
         return false;
   fw_match_sample_t sample = {0};
   gren_match_sample(&game, &sample);
   Simulation recorded;
   if (sample.world_bytes <= FW_SHARED_BYTES || !fw_shared_decode(&recorded, sample.world, FW_SHARED_BYTES) ||
       recorded.nextFx != COUNT(retained) || memcmp(recorded.fx, host->sim->fx, sizeof recorded.fx))
      return false;
   // Immediate sounds and engine particles must not evict retained visuals.
   static const int immediate[] = {FX_NONE, FX_SPARK, FX_DAMAGE, FX_BULLET};
   for (int i = 0; i <= COUNT(host->sim->fx); ++i)
      for (int k = 0; k < COUNT(immediate); ++k)
         effect(host, (Effect){at, up(1), immediate[k], S_HURT});
   return host->sim->nextFx == recorded.nextFx && !memcmp(recorded.fx, host->sim->fx, sizeof recorded.fx);
}

// Walk the gameplay clock, including the non-integral 60 Hz durations.
// A partial magazine skips the rack. A second shell keeps the hinge open.
static void sound_checks(App *g)
{
   fw_alloc_t *frame = g->game->frame;
   // Check the generated world without requiring an audio device.
   App *host = test_app(frame);
   CHECK(host);
   // Fill every actor, item and fall slot. The current generated world
   // must retain them without any parallel game-side sound history.
   Match *m = &host->sim->m;
   for (int i = 0; i < MAXP; ++i)
      m->player[i].in = 1;
   for (int i = 0; i < ENEMIES; ++i)
      m->enemy[i].hp = 1;
   for (int i = 0; i < DROPS; ++i)
      m->loot[i].gear.type = PISTOL;
   for (int i = 0; i < FIELDS; ++i)
      m->area[i].type = 1;
   for (int i = 0; i < FALLS; ++i)
      host->sim->falls[i] = (RobotFall){.serial = i + 2, .slot = ENEMIES - 1, .kind = DRONE - 1};
   fw_match_sample_t sample = {0};
   gren_match_sample(&(fw_game_t){.state = host}, &sample);
   Simulation *decoded = fw_alloc_push_struct(g->game->frame, Simulation);
   CHECK(sample.world_bytes > FW_SHARED_BYTES && fw_shared_decode(decoded, sample.world, FW_SHARED_BYTES));
   CHECK(sample.count == MAXP);
   for (int i = 0; i < FALLS; ++i)
      CHECK(decoded->falls[i].serial == (unsigned)i + 2);
   bool used[SOUNDS] = {0};
   for (int gun = PISTOL; gun < ITEMS; ++gun)
   {
      if (!is_gun(gun))
         continue;
      for (int shot = 1; shot <= 2; ++shot)
      {
         int id = shot_sound(gun, shot);
         CHECK((unsigned)id < SOUNDS && !used[id] && id == shot_sound(gun, shot + 2));
         used[id] = true;
      }
      for (int ammo = 0; ammo <= 1; ++ammo)
      {
         Gear w = equip(gun);
         w.ammo = ammo;
         int ids[4] = {-1, -1, -1, -1}, count = 0;
         float duration = item[gun].reload;
         for (float remaining = duration; remaining > 0; remaining -= DT)
         {
            int id = load_sound(&w, remaining);
            if (id < 0)
               continue;
            CHECK(count < COUNT(ids) && id < SOUNDS);
            ids[count++] = id;
            if (count == 2)
               CHECK(fabsf(remaining / duration - (gun == DOUBLE ? .50f : .42f)) < DT / duration + .0001f);
         }
         if (gun == SNUB)
            CHECK(count == 3 && ids[0] == S_CYLINDER_OPEN && ids[1] == S_SPEEDLOADER && ids[2] == S_CYLINDER_CLOSE);
         else if (is_shotgun(gun))
         {
            bool close = gun == DOUBLE && ammo == 1;
            CHECK(count == 2 + close && ids[0] == S_SHELL_FETCH && ids[1] == (gun == DOUBLE ? S_BREECH : S_SHELL));
            CHECK(!close || ids[2] == S_HINGE_CLOSE);
         }
         else
         {
            bool rifle = !is_pistol(gun);
            CHECK(count == (ammo ? 2 : 4) && ids[0] == (rifle ? S_RIFLE_OUT : S_PISTOL_OUT));
            CHECK(ids[1] == (rifle ? S_RIFLE_IN : S_PISTOL_IN));
            CHECK(ammo || (ids[2] == (rifle ? S_RIFLE_BOLT : S_PISTOL_SLIDE) &&
                           ids[3] == (rifle ? S_RIFLE_BOLT_RETURN : S_PISTOL_SLIDE_RETURN)));
         }
      }
   }
   Gear apple = equip(APPLE);
   int bites = 0;
   for (float t = 2; t > 0; t -= DT)
   {
      int id = load_sound(&apple, t);
      if (id >= 0)
      {
         CHECK(id == (bites ? S_BITE_B : S_BITE));
         ++bites;
      }
   }
   CHECK(bites == 2 && shot_sound(AXE, 1) == -1);
   CHECK(load_sound(&(Gear){.type = DOUBLE, .shells = 1}, .12f) == S_HINGE_CLOSE);
}

static void audio_checks(App *g)
{
   CHECK(open_audio(g));
   const fw_acoustics_t *rooms = fw_audio_acoustics(g->audio);
   CHECK(rooms);
   for (unsigned i = 0; i < rooms->count; ++i)
   {
      V pos = rooms->volumes[i].center;
      CHECK(fw_audio_listener(g->audio, pos, v(0,0,-1), v(0,1,0)));
      CHECK(fw_audio_listener_room(g->audio) == fw_acoustics_at(rooms, pos));
   }
   CHECK(spatial_mode(g, true));
   ui_sound(g, S_TICK);
   fw_audio_playback_t first = g->highlight;
   CHECK(first);
   ui_sound(g, S_TICK);
   CHECK(g->highlight == first);
   g->ui.time_ms += 90;
   ui_sound(g, S_TICK);
   CHECK(g->highlight && g->highlight != first);
   ui_sound(g, S_CLICK);
   CHECK(!g->highlight);
   ui_sound(g, S_TICK);
   CHECK(!g->highlight);
   guest_acoustics(g, true);
   CHECK(g->acousticWorld);
   g->sim->m.bike = (Quad){.pos = {0, .5, 21}, .speed = 9, .grounded = true, .seats = {1, 0}, .powering = true, .slip = .7f};
   sound(g);
   for (int i = 0; i < COUNT(g->motor); i++)
      CHECK(fw_audio_playing(g->audio, g->motor[i]));
   CHECK(fw_audio_playing(g->audio, g->wind) && fw_audio_playing(g->audio, g->hearth));
   CHECK(fw_audio_playing(g->audio, g->generator));
   fw_audio_playback_t generator = g->generator, motor[MOTOR_LAYERS];
   memcpy(motor, g->motor, sizeof(motor));
   int power = g->sim->m.power;
   unsigned powerTick = g->sim->m.powerTick;
   Field saved[FIELDS];
   memcpy(saved, g->sim->m.area, sizeof(saved));
   for (int i = 0; i < FIELDS; i++)
      g->sim->m.area[i] = (Field){.type = FIRE, .time = 8, .pos = v(i - 12, 0, 2)};
   grid_set_stage(g, POWER_BREAKER);
   g->sim->m.bike.speed = 0;
   sound(g);
   CHECK(g->generator == generator && fw_audio_playing(g->audio, generator));
   CHECK(!memcmp(motor, g->motor, sizeof(motor)));
   for (int i = 0; i < FIELDS; i++)
   {
      CHECK(fw_audio_playing(g->audio, g->flames[i]));
      for (int j = 0; j < i; j++)
         CHECK(g->flames[i] != g->flames[j]);
   }
   fw_audio_playback_t fire = g->flames[1];
   g->sim->m.area[0] = (Field){0};
   g->sim->m.area[1].time = .5f;
   grid_set_stage(g, POWER_RESTORED);
   g->sim->m.bike.powering = false;
   g->sim->m.bike.speed = 12;
   sound(g);
   CHECK(g->flames[1] == fire && fw_audio_playing(g->audio, fire));
   CHECK(g->generator == generator && fw_audio_playing(g->audio, generator));
   for (int i = 0; i < MOTOR_LAYERS; ++i)
      CHECK(g->motor[i] == motor[i] && fw_audio_playing(g->audio, motor[i]));
   CHECK(fw_audio_playing(g->audio, g->wind) && fw_audio_playing(g->audio, g->hearth));
   grid_set_stage(g, power);
   g->sim->m.powerTick = powerTick;
   memcpy(g->sim->m.area, saved, sizeof(saved));
   CHECK(spatial_mode(g, false));
   guest_acoustics(g, false);
   g->sim->m.bike = (Quad){.pos = {0, .56f, 21}};
   sound(g);
   fw_audio_configure_occlusion(g->audio, g->level->world, NULL);
   printf("All %d audio assets, HRTF, ambience layers and guest occlusion passed\n", SOUNDS);
}

// Compare registry reads with the authored settings for each layout and
// stage. The game applies pulse and sway only after sampling the grid.
static bool grid_matches(App *g, bool on)
{
   const PowerGrid *grid = &g->sim->grid;
   const LightSettings *map = &g->lighting.map;
   fw_environment_t sky = {0};
   lighting_environment(g, &sky, NULL);
   if (grid->powered != on || sky.ambient.x != (on ? .132f : .018f) * map->ambient[on] ||
       sky.fog_color.z != map->fog[on].z * (on ? 1 : .53f))
      return false;
   fw_light_values_t moon;
   if (!fw_light_get(g->reg, grid->sky, &moon) || moon.effective.gain != (on ? 1 : .31f))
      return false;
   fw_light_t sources[LAMP_COUNT];
   for (int i = 0; i < LAMP_COUNT; i++)
   {
      const Lamp *p = &map->lamps[i];
      fw_light_values_t lamp;
      bool enabled = on || !p->grid;
      sources[i] = lighting_source(g, i);
      if (!fw_light_get(g->reg, grid->lamps[i], &lamp) || !lamp.authored.enabled ||
          lamp.effective.enabled != enabled || sources[i].intensity != (enabled ? p->intensity : 0) ||
          sources[i].shadow_key != (unsigned)i + 1 || sources[i].cast_shadows != p->shadows ||
          len(sub(sources[i].position, p->position)) > .00001f)
         return false;
   }
   const Lodge *l = &g->level->lodge;
   for (int j = 0; j < l->nl; ++j)
   {
      int i = l->lights[j].source;
      fw_instance_t glass = l->art[l->lights[j].box];
      lighting_glass(&glass, i < 0 ? NULL : &sources[i], on);
      if ((glass.tile == FW_SIGNAL) != (i < 0 ? on : sources[i].intensity > 0))
         return false;
   }
   return true;
}

static void grid_checks(App *g)
{
   PowerGrid *grid = &g->sim->grid;
   fw_query_t members = fw_entities_tagged(g->reg, (fw_placement_id_t){1}, grid->tag);
   Id id;
   int count = 0;
   while (fw_query_next(&members, &id))
      ++count;
   CHECK(count == LAMP_COUNT + 1);
   uint64_t start = fw_alloc_pos(g->game->level);
   for (int roster = 1; roster <= 7; roster += 3)
   {
      build_lodge(g, roster);
      for (int stage = POWER_MAINS; stage <= POWER_RESTORED; ++stage)
      {
         grid_set_stage(g, stage);
         CHECK(grid_matches(g, stage == POWER_MAINS || stage == POWER_RESTORED));
      }
   }
   grid_set_stage(g, POWER_MAINS);
   CHECK(fw_alloc_pos(g->game->level) == start);
   // A live change must reach rendering without changing the map or F12.
   CHECK(fw_light_set_gain(g->reg, grid->lamps[1], .5f) == FW_COMPONENT_OK);
   CHECK(lighting_source(g, 1).intensity == .5f * g->lighting.map.lamps[1].intensity);
   CHECK(fw_light_clear_gain_override(g->reg, grid->lamps[1]) == FW_COMPONENT_OK);
   CHECK(grid_matches(g, true));
}

static bool owns(const App *g, Id id, int kind, const void *record)
{
   fw_entity_ref_t ref = fw_entity_lookup(g->reg, id);
   return ref.kind == kind && ref.object == record && fw_has_tag(g->reg, id, g->sim->tag[kind]) &&
          fw_has_component(g->reg, id, g->sim->type[kind]) && fw_entity_in_placement(g->reg, id, (fw_placement_id_t){1});
}

static bool match_records(const App *g)
{
   const Simulation *s = g->sim;
   fw_component_type_t animator = fw_component_find(g->reg, fw_animator_schema()->key);
   if (!s->group.value || !owns(g, s->atv, ENTITY_ATV, &s->m.bike))
      return false;
   for (int i = 0; i < MAXP; ++i)
   {
      if (!s->m.player[i].joined)
      {
         if (s->pawn[i].value)
            return false;
         continue;
      }
      if (!owns(g, s->pawn[i], ENTITY_PLAYER, s->m.player + i) ||
          !!fw_entity_lookup(g->reg, s->pawn[i]).body == g->guest)
         return false;
      const PlayerLinks *p = fw_component_read(g->reg, s->pawn[i], s->type[ENTITY_PLAYER]);
      const fw_animator_t *state = fw_component_read(g->reg, s->pawn[i], animator);
      if (!state || state->binding != (unsigned)s->m.player[i].avatar ||
          !p || p->slot != (unsigned)i || p->generation != s->m.player[i].generation)
         return false;
   }
   for (int i = 0; i < ENEMIES; ++i)
   {
      const fw_animator_t *state = fw_component_read(g->reg, s->botId[i], animator);
      if (!state || state->binding != AVATARS || !owns(g, s->botId[i], ENTITY_ROBOT, s->m.enemy + i) ||
          !!fw_entity_lookup(g->reg, s->botId[i]).navigation == g->guest)
         return false;
   }
   for (int i = 0; i < PROPS; ++i)
   {
      Id id = fw_entity_find_authored(g->reg, (fw_placement_id_t){1}, g->map->propIds[i]);
      fw_entity_ref_t ref = fw_entity_lookup(g->reg, id);
      if (id.value != g->level->furn[i].id.value || ref.object != &g->level->furn[i] || !!ref.body == g->guest)
         return false;
   }
   return true;
}

static int compare_times(const void *a, const void *b)
{
   uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
   return (x > y) - (x < y);
}

// Exercise authored components alongside the transient pools. An even
// number of edits leaves each furniture record in its original slot.
static void furniture_cost(App *g)
{
   enum { SAMPLES = 61, LOOPS = 1024 };
   const char *key = "grenville.furniture";
   fw_component_type_t type = fw_component_find(g->reg, key);
   fw_tag_t tag = fw_tag_find(g->reg, key);
   CHECK(type.value && tag.value);
   Id ids[PROPS];
   for (int i = 0; i < PROPS; ++i)
      ids[i] = g->level->furn[(17 * i) % PROPS].id;
   uint64_t reads[SAMPLES], edits[SAMPLES], sum = 0;
   uint64_t mark = fw_alloc_pos(g->game->level);
   for (int sample = -8; sample < SAMPLES; ++sample)
   {
      uint64_t start = fw_monotonic_ns();
      for (int j = 0; j < LOOPS; ++j)
         for (int i = 0; i < PROPS; ++i)
         {
            const LodgeProp *prop = fw_component_read(g->reg, ids[i], type);
            if (!prop)
               CHECK(prop);
            sum += prop->slot;
         }
      uint64_t mid = fw_monotonic_ns();
      for (int j = 0; j < LOOPS; ++j)
      {
         fw_query_t q = fw_entities_tagged_with(g->reg, (fw_placement_id_t){1}, tag, type);
         Id id;
         while (fw_query_next(&q, &id))
         {
            LodgeProp *prop = fw_component_edit(g->reg, id, type);
            if (!prop)
               CHECK(prop);
            prop->slot = PROPS - 1 - prop->slot;
            sum += prop->slot;
         }
      }
      uint64_t end = fw_monotonic_ns();
      if (sample >= 0)
      {
         reads[sample] = mid - start;
         edits[sample] = end - mid;
      }
   }
   CHECK(sum == (uint64_t)(SAMPLES + 8) * LOOPS * PROPS * (PROPS - 1));
   CHECK(fw_alloc_pos(g->game->level) == mark);
   for (unsigned i = 0; i < PROPS; i++)
   {
      const LodgeProp *prop = fw_component_read(g->reg, g->level->furn[i].id, type);
      CHECK(prop && prop->slot == i);
   }
   qsort(reads, SAMPLES, sizeof(*reads), compare_times);
   qsort(edits, SAMPLES, sizeof(*edits), compare_times);
   double count = LOOPS * PROPS;
   printf("Lodge median/p95, ID read %.2f/%.2f ns, tagged edit %.2f/%.2f ns per prop, level growth 0\n",
          reads[30] / count, reads[57] / count, edits[30] / count, edits[57] / count);
}

// Timings are diagnostic. Verify the checksum, allocation high-water marks
// and handle lifetimes without setting a machine-specific speed threshold.
static void pool_checks(App *g)
{
   Simulation *s = g->sim;
   CHECK(match_records(g));
   if (getenv("GREN_ENTITY_BENCH"))
      furniture_cost(g);
   unsigned available = fw_entity_registry_available(g->reg);
   const Round shot = {.dir = {0, 0, -1}, .gun = PISTOL, .owner = 0, .left = 50};
   uint64_t level = 0, engine = 0, elapsed[31], reads[31];
   for (int pass = -1; pass < COUNT(elapsed); ++pass)
   {
      uint64_t start = fw_monotonic_ns();
      for (int i = 0; i < DROPS; ++i)
         set_drop(g, i, (Drop){.gear = equip(CORE), .serial = spawn_serial(g), .owner = 0});
      for (int i = 0; i < FIELDS; ++i)
         set_area(g, i, (Field){.type = FIRE, .time = 2, .owner = 0, .serial = spawn_serial(g)});
      bool spawned = true;
      for (int i = 0; i < BULLETS; ++i)
         spawned &= fire_round(g, shot);
      CHECK(spawned);
      uint64_t filled = fw_monotonic_ns();
      if (pass < 0)
      {
         CHECK(!fire_round(g, shot) && s->m.shotPages == 255);
         CHECK(available - fw_entity_registry_available(g->reg) == BULLETS + FIELDS + DROPS);
         CHECK(owns(g, s->pool.shots[255], ENTITY_SHOT, &s->round[255]));
         CHECK(owns(g, s->pool.fields[0], ENTITY_AREA, s->m.area));
         CHECK(owns(g, s->pool.drops[0], ENTITY_LOOT, s->m.loot));
         Id stale = s->pool.drops[0];
         CHECK(drop_item(g, equip(CORE), ZERO, ZERO, -1, false));
         CHECK(s->pool.drops[0].value != stale.value && !fw_entity_lookup(g->reg, stale).object);
         stale = s->pool.shots[64];
         set_round(g, 64, (Round){0});
         CHECK(fire_round(g, shot) && !fw_entity_lookup(g->reg, stale).object);
         CHECK(attack_owner(g, s->pool.shots[64], ENTITY_SHOT) == 0);
         fw_query_t q = fw_entities_tagged_with(g->reg, (fw_placement_id_t){1}, s->tag[ENTITY_SHOT], s->type[ENTITY_SHOT]);
         Id id;
         unsigned count = 0;
         while (fw_query_next(&q, &id))
            count++;
         CHECK(count == BULLETS);

         // Occupy even the spare player slots. A failed late join must
         // leave no pawn, scoreboard entry, or input behind.
         Id spare[LODGE_NODES + MAXP + LIMB_CAPACITY];
         unsigned n = fw_entity_registry_available(g->reg);
         fw_entity_ref_t match = fw_entity_lookup(g->reg, g->level->match);
         CHECK(match.kind == ENTITY_MATCH && match.object == &s->m);
         // One pawn, the match and each extra Eye occupy a spare slot.
         unsigned used = g->level->lodge.fixedCount + 2 + (g->map->eyeCount - 1);
         CHECK(n == COUNT(spare) - used && !s->m.player[1].joined);
         for (unsigned i = 0; i < n; ++i)
         {
            spare[i] = fw_entity_register_in(g->reg, s->group, &spare[i], ENTITY_LIMB);
            CHECK(spare[i].value);
         }
         CHECK(!arrive(g, 1, false));
         CHECK(!s->pawn[1].value && !s->m.player[1].joined && !s->m.player[1].in && !s->cmd[1].avatar);
         for (unsigned i = 0; i < n; ++i)
            CHECK(fw_entity_request_destroy(g->reg, spare[i]));
         drain_removals(g);
         CHECK(fw_entity_registry_available(g->reg) == n);

         // A queued removal can precede the replacement in the same tick.
         Id pending = s->pool.shots[0];
         CHECK(fw_entity_request_destroy(g->reg, pending));
         set_round(g, 0, s->round[0]);
         CHECK(s->pool.shots[0].value && s->pool.shots[0].value != pending.value);
         CHECK(attack_owner(g, s->pool.shots[0], ENTITY_SHOT) == 0);
      }
      else
      {
         uint64_t checksum = 0;
         for (int repeat = 0; repeat < 64; repeat++)
            for (int i = 0; i < BULLETS; i++)
            {
               const SpawnLinks *a = fw_component_read(g->reg, s->pool.shots[i], s->type[ENTITY_SHOT]);
               if (!a)
                  CHECK(a);
               checksum += a->slot + a->type;
            }
         reads[pass] = fw_monotonic_ns() - filled;
         CHECK(checksum == 64ull * BULLETS * ((BULLETS - 1) + 2 * PISTOL) / 2);
      }
      uint64_t cleanup = fw_monotonic_ns();
      for (int i = 0; i < DROPS; ++i)
         set_drop(g, i, (Drop){0});
      for (int i = 0; i < FIELDS; ++i)
         set_area(g, i, (Field){0});
      for (int i = 0; i < BULLETS; ++i)
         set_round(g, i, (Round){0});
      drain_removals(g);
      if (pass < 0)
      {
         level = fw_alloc_pos(g->game->level);
         engine = fw_alloc_pos(g->game->engine);
      }
      else
         elapsed[pass] = filled - start + (fw_monotonic_ns() - cleanup);
   }
   CHECK(fw_entity_registry_available(g->reg) == available && !s->m.shotPages);
   CHECK(fw_alloc_pos(g->game->level) == level && fw_alloc_pos(g->game->engine) == engine);
   qsort(reads, COUNT(reads), sizeof(*reads), compare_times);
   qsort(elapsed, COUNT(elapsed), sizeof(*elapsed), compare_times);
   double n = BULLETS * 64.;
   printf("Entity pools: %d slots, 31 passes, no arena growth. Median/p95 read %.2f/%.2f ns, fill + drain %.2f/%.2f us\n",
          DROPS + FIELDS + BULLETS, reads[15] / n, reads[29] / n, elapsed[15] / 1e3, elapsed[29] / 1e3);
}


static void furniture_checks(App *g)
{
   Match *m = &g->sim->m, original = *m;
   Player *p = m->player, *mate = p + 1;
   p->role = ASSAULT;
   p->pos = v(0, .9, 2);
   // Switching between two nearby targets must restart the grab timer.
   fw_entity_teleport(g->reg, g->level->furn[1].id, v(-.5, .54, .66), &ZERO);
   fw_entity_teleport(g->reg, g->level->furn[2].id, v(.5, .54, .66), &ZERO);
   sync_props(g);
   p->pos = v(0, .9, 2);
   g->sim->cmd[0] = g->sim->cmd[1] = (Cmd){.use = 1};
   for (int i = 1; i <= 2; i++)
   {
      aim(p, add(m->prop[i].pos, up(-.05)));
      for (int j = 0; j < 8; j++)
         interact(g, 0);
      CHECK(!p->hold && p->gripTarget == i + 1);
   }
   for (int j = 0; j < 4; j++)
      interact(g, 0);
   CHECK(p->hold == 3);
   sync_actors(g);
   const PlayerLinks *links = player_links(g, 0);
   CHECK(links && links->carried.value == g->level->furn[2].id.value);
   mate->pos = p->pos;
   mate->yaw = p->yaw;
   mate->pitch = p->pitch;
   for (int j = 0; j < 12; j++)
      interact(g, 1);
   CHECK(!mate->hold);
   // Publish the grab impulse before calculating the throw, as in a live tick.
   fw_physics_step(g->level->world);
   sync_props(g);
   p->pos = v(0, .9, 2);
   p->throwTime = .45f;
   p->throwTarget = p->hold;
   g->sim->cmd[0].actions = DROP;
   interact(g, 0);
   CHECK(!p->hold && held(p)->type == PISTOL);
   fw_physics_step(g->level->world);
   V velocity = fw_entity_velocity(g->reg, g->level->furn[2].id);
   printf("Chair speed %.3f\n", len(velocity));
   CHECK(len(velocity) > 2 && len(velocity) <= 8.001f);
   *m = original;
   CHECK(reset_world(g));
   g->sim->cmd[0] = g->sim->cmd[1] = (Cmd){0};
}

static void ground_checks(App *g)
{
   Simulation *s = g->sim;
   Player saved = s->m.player[0];
   Gait gait = s->gait[0];
   GroundTracks prior = g->level->tracks;
   g->level->tracks = (GroundTracks){0};
   fw_surface_layer_t l = ground_layer(g->level);
   CHECK(l.thickness == .08f && l.recovery_ticks == 90 * FW_TICK_RATE);
   Player *p = s->m.player;
   *p = (Player){.hp = 1, .in = true, .pos = {4, .9f, 16}};
   s->gait[0] = (Gait){0};
   ground_contacts(g);
   CHECK(!g->level->tracks.marks.serial);
   p->pos = v(4,.8f,25);
   p->jump = .2f;
   ground_contacts(g);
   CHECK(!g->level->tracks.marks.serial);
   p->jump = 0;
   s->gait[0].landing = .24f;
   ground_contacts(g);
   CHECK(g->level->tracks.marks.serial == 2);
   float groove = fw_surface_compression(&l, v(4.112f, -.1f, 25));
   float lug = fw_surface_compression(&l, v(4.112f, -.1f, 24.97f));
   CHECK(groove > .65f && lug > .9f && lug > groove);
   s->gait[0] = (Gait){.weight = 1, .speed = 4, .travel = {0,0,-1}, .stride = PI};
   p->pos.z -= .74f;
   ground_contacts(g);
   CHECK(g->level->tracks.marks.serial == 3 && g->level->tracks.marks.marks[2].brush == SOLE);
   s->gait[0].foot = 1;
   ground_contacts(g);
   CHECK(g->level->tracks.marks.serial == 3 && ground_speed(g->level, p->pos) == 1);
   g->level->lodge.cover.material.thickness = .28f;
   CHECK(ground_speed(g->level, p->pos) < .8f && ground_speed(g->level, v(0,.9f,0)) == 1);
   g->level->lodge.cover.material.thickness = l.thickness;
   ground_impact(g, (Effect){.kind=FX_BULLET, .a={4,-.1f,22}, .b={0,1,0}});
   CHECK(g->level->tracks.marks.serial == 4 && g->level->tracks.marks.marks[3].brush == PUNCTURE);
   s->m.player[0] = saved;
   s->gait[0] = gait;
   g->level->tracks = prior;
}

static void vehicle_checks(App *g)
{
   Match *m = &g->sim->m, original = *m;
   Player *p = m->player;
   Quad *q = &m->bike;
   Cmd *cmd = g->sim->cmd;
   for (int i = 0; i < 60; i++)
      drive(g);
   printf("ATV y %.3f vy %.3f grounded %d\n", q->pos.y, q->vy, q->grounded);
   CHECK(q->grounded && fabsf(q->pos.y - .50f) < .015f && fabsf(q->vy) < .01f);
   p->pos = v(1.3, .92, 21);
   aim(p, q->pos);
   *cmd = (Cmd){.actions = SHOVE, .toss = 1};
   interact(g, 0);
   CHECK(q->side < -3 && q->parking > 0 && q->shove > .79f && !p->throwTime);
   unsigned parked = g->level->tracks.marks.serial;
   float sideways = q->side;
   shove(q, right(q->yaw));
   CHECK(q->side == sideways);
   for (int j = 0; j < 50; j++)
      drive(g);
   CHECK(q->grounded && !q->parking && !q->shove && q->pos.x < -.7f);
   CHECK(g->level->tracks.marks.serial >= parked + 4);
   CHECK(g->level->tracks.marks.marks[parked % FW_SURFACE_MARKS].brush == TREAD);
   *cmd = (Cmd){0};
   p->seat = 1;
   for (int j = 0; j < 5; j++)
   {
      float speed = ((float[]){2.4f, 2.5f, 5, 8, -5})[j];
      int dmg = ((int[]){0, 1, 2, 3, 2})[j];
      *q = (Quad){.pos = {0, .6, 21}, .speed = speed, .grounded = true, .seats = {1, 0}};
      Robot *r = m->enemy;
      *r = (Robot){.pos = {0, .92, 21 - copysignf(1.5f, speed)}, .hp = 12};
      drive(g);
      CHECK(r->hp == 12 - dmg);
      // Holding contact beyond cooldown cannot cause a second impact.
      q->cooldown[0] = 0;
      drive(g);
      CHECK(r->hp == 12 - dmg);
   }
   *q = (Quad){.pos = {0, .6, 21}, .speed = 9, .grounded = true};
   m->enemy[0] = (Robot){.pos = {0, .9, 19.5}, .hp = 3};
   drive(g);
   CHECK(m->enemy[0].hp == 3);
   *q = (Quad){.pos = {0, .6, 21}, .speed = 9, .grounded = true, .seats = {1, 0}};
   drive(g);
   CHECK(!m->enemy[0].hp && p->kills == 1 && !p->shots);
   *q = (Quad){.pos = {1.61, .6, 19}, .speed = 11, .grounded = true, .seats = {1, 0}};
   cmd->move = 1;
   for (int j = 0; j < 30; j++)
      drive(g);
   CHECK(q->pos.z > 17.84f && q->pos.z < 18.35f && !q->speed);
   *q = (Quad){.pos = {26, .6, 0}, .yaw = PI, .speed = 7, .grounded = true, .seats = {1, 0}};
   float height = 0, tilt = 0;
   bool launched = false;
   for (int j = 0; j < 97; j++)
   {
      drive(g);
      height = fmaxf(height, q->pos.y);
      tilt = fmaxf(tilt, q->pitch);
      launched |= !q->grounded && q->vy > 1;
   }
   printf("Ramp peak %.2fm pitch %.2f airborne %d z %.2f\n", height, tilt, launched, q->pos.z);
   CHECK(launched && height > 2.3f && tilt > .15f && q->pos.z > 11);
   *q = (Quad){.pos = {0, .5, 21}, .speed = 10, .grounded = true, .seats = {1, 0}};
   cmd->strafe = 1;
   for (int j = 0; j < 7; j++)
      drive(g);
   CHECK(q->powering && q->slip > 0);
   cmd->actions = JUMP;
   drive(g);
   CHECK(q->slip == 0 && !q->speed && !q->powering);
   q->pos = v(0, 4, 21);
   p->pos = seat_pos(q, 0);
   damage_player(g, 0, 10, q->pos);
   CHECK(!q->seats[0] && !p->seat && p->pos.y < 1 && p->pos.y > .78f);
   Player *mate = p + 1;
   mate->pos = add(p->pos, v(0, 0, 1.25));
   aim(mate, add(p->pos, up(-.49)));
   g->sim->cmd[1].actions = USE;
   fw_entity_teleport(g->reg, g->level->furn[35].id, add(p->pos, v(.44, .5, 0)), &ZERO);
   sync_props(g);
   mate->pos = add(p->pos, v(0, 0, 1.25));
   interact(g, 1);
   CHECK(!p->hp && !g->sim->recovery[0] && g->level->downed[0].count == LIMBS);
   fw_entity_teleport(g->reg, g->level->furn[35].id, g->level->furn[35].pos, &ZERO);
   sync_props(g);
   mate->pos = add(p->pos, v(0, 0, 1.25));
   interact(g, 1);
   CHECK(p->hp == 3);
   // Block every landing point at once while the ATV is airborne.
   for (int j = 0; j < 12; j++)
   {
      V ring = mul(right(q->yaw + j * PI / 6), 1.68f);
      m->enemy[j] = (Robot){.hp = 3, .pos = add(v(0, .86, 21), ring)};
   }
   p->shield = 0;
   p->seat = 1;
   q->seats[0] = 1;
   p->pos = seat_pos(q, 0);
   damage_player(g, 0, 10, q->pos);
   CHECK(g->level->downed[0].count == LIMBS);
   CHECK(!p->hp && p->pos.y < 1 && p->pos.z < 10 && standing_space(g, &p->pos, 0));
   g->sim->cmd[1] = (Cmd){0};
   *m = original;
   CHECK(reset_world(g));
   *cmd = (Cmd){0};
}

static void trade_checks(App *g)
{
   Match *m = &g->sim->m, original = *m;
   Player *p = m->player;
   m->balance = 40;
   p->pos = v(3.45, .91, -1);
   aim(p, g->map->controls[CONTROL_STORE]);
   interact(g, 0);
   CHECK(!offer_error(m, p, AMMO));  // Support starts with one empty bonus pocket.
   CHECK(buy(g, p, AMMO) && reserve(p, held(p)) == 35);
   CHECK(offer_error(m, p, AMMO) && !buy(g, p, AMMO) && m->balance == 38);
   CHECK(offer_error(m, p, PISTOL) && !buy(g, p, PISTOL));
   CHECK(!offer_error(m, p, AK) && p->gear[2].type == EMPTY);
   send_cmd(g, (Cmd){.buy = AK});
   p->revision++;
   interact(g, 0);
   CHECK(!p->gear[2].type && m->balance == 38 && p->refused == 1);
   send_cmd(g, (Cmd){.buy = AK});
   m->balance--;
   interact(g, 0);
   CHECK(!p->gear[2].type && p->refused == 2);
   send_cmd(g, (Cmd){.buy = AK});
   interact(g, 0);
   CHECK(p->gear[2].type == AK && m->balance == 30 && m->purchases == 2);
   g->sim->cmd[0] = (Cmd){0};
   CHECK(buy(g, p, GAS) && buy(g, p, HEAL) && buy(g, p, REFILL) && !m->balance);
   held(p)->mag[0] = held(p)->mag[1] = 0;
   m->phase = WAVE;
   m->wave = m->waves;
   p->hp = 3;
   m->player[1].hp = 0;
   simulate(g);
   CHECK(m->phase == WIN && fabsf(p->hp - 4.2f) < .001f && !m->player[1].hp);
   CHECK(reserve(p, held(p)) == 28);
   simulate(g);
   CHECK(reserve(p, held(p)) == 28 && fabsf(p->hp - 4.2f) < .001f);
   *m = original;
   p->pitch = .44f;
   for (int i = 0; i < 2; i++)
   {
      p->gear[0] = equip(i ? CORE : APPLE);
      p->throwTime = .45f;
      g->sim->cmd[0].actions = DROP;
      interact(g, 0);
   }
   CHECK(m->loot[0].gear.type == APPLE && m->loot[1].gear.type == CORE);
   CHECK(m->loot[0].vel.y == m->loot[1].vel.y && fabsf(6 * m->loot[0].vel.z - m->loot[1].vel.z) < .001f);
   *m = original;
   g->sim->cmd[0] = (Cmd){0};
   CHECK(drop_item(g, equip(CORE), v(4.25, 1.3, -1), ZERO, -1, false));
   CHECK(drop_item(g, equip(CORE), v(5.95, 1.3, -1), ZERO, 0, false));
   projectiles(g);
   CHECK(!m->deposits && m->loot[0].gear.type == CORE && m->loot[1].gear.type == CORE);
   CHECK(drop_item(g, equip(CORE), v(4.2, 1.3, 1), v(0, 0, -240), 0, false));
   projectiles(g);
   CHECK(m->deposits == 1 && !m->loot[2].gear.type);
   projectiles(g);
   CHECK(m->deposits == 1);
   *m = original;
   CHECK(reset_world(g));
}
static void eye_checks(App *g)
{
   Match *m = &g->sim->m, original = *m;
   Player *p = m->player;
   V at = g->map->controls[CONTROL_EYE];
   Id owner = g->sim->control[CONTROL_EYE];
   const fw_interaction_t *rule = fw_interaction_read(g->reg, owner, 0);
   CHECK(rule && rule->once && !rule->fired && g->map->graphs[CONTROL_EYE]);
   CHECK(actions[ACT_CAPTURE].graph && !actions[ACT_CAPTURE].execute);
   p->pos = v(at.x + 1, .91f, at.z + 1);
   aim(p, at);
   m->debug = true;
   CHECK(!buy(g, p, EAGLE));
   m->debug = original.debug;
   g->sim->cmd[0] = (Cmd){.actions = USE};
   // A full loot pool must leave the eye available for the next press.
   for (int j = 0; j < DROPS; j++)
      m->loot[j].gear = equip(CORE);
   interact(g, 0);
   CHECK(!(m->upgrades & EYE_CAPTURED) && p->action == ACT_CAPTURE);
   CHECK(!fw_interaction_read(g->reg, owner, 0)->fired);
   memcpy(m->loot, original.loot, sizeof m->loot);
   interact(g, 0);
   Drop *d = m->loot;
   CHECK((m->upgrades & EYE_CAPTURED) && d->gear.type == EAGLE && d->vel.y == .65f);
   CHECK(!d->armed && d->owner == 255 && len(sub(d->pos, at)) < .001f);
   CHECK(fw_interaction_read(g->reg, owner, 0)->fired);
   for (int i = 0; i < 2 * FW_TICK_RATE; i++)
      projectiles(g);
   CHECK(d->pos.y > .29f && d->pos.y < .43f);
   // A second player cannot trigger the eye again, but can take the weapon.
   Player *mate = p + 1;
   mate->pos = v(at.x + 1.25f, .91f, at.z);
   aim(mate, at);
   g->sim->cmd[1] = (Cmd){.actions = USE};
   interact(g, 1);
   CHECK(!m->loot[1].gear.type && mate->action != ACT_CAPTURE);
   aim(mate, d->pos);
   interact(g, 1);
   CHECK(!d->gear.type && held(mate)->type == EAGLE && held(mate)->ammo == 7);
   m->phase = PREP;
   int wave = m->wave;
   fw_interaction_event_t hit = {.source = FW_INTERACT_HIT, .target = g->sim->control[CONTROL_BUTTON],
                                 .actor = g->sim->pawn[1], .hit_source = FW_HIT_HITSCAN, .damage = 5};
   g->guest = true;
   CHECK(!fw_game_interaction_event(g->game, hit));
   g->guest = false;
   CHECK(fw_game_interaction_event(g->game, hit) == 1 && m->wave == wave + 1 && m->phase == WAVE);
   hit.actor = g->sim->pawn[0];
   CHECK(!fw_game_interaction_event(g->game, hit) && m->wave == wave + 1);
   Id match = g->level->match;
   const fw_flow_progress_t *waves = fw_flow_channel(g->reg, match, WAVE_CHANNEL);
   CHECK(waves && waves->counter == 1 && waves->by.value == g->sim->pawn[1].value);
   *m = original;
   g->sim->cmd[0] = g->sim->cmd[1] = (Cmd){0};
   CHECK(reset_world(g));
   CHECK(g->level->match.value != match.value);
   CHECK(!fw_flow_channel(g->reg, g->level->match, WAVE_CHANNEL)->counter);
}

static void inventory_checks(App *g)
{
   Match *m = &g->sim->m;
   Player *p = m->player, *mate = p + 1;
   Cmd *c = g->sim->cmd;
   CHECK(m->count == 2 && mate->hp == 5 && held(mate)->type == AXE);
   for (int action = ACT_START; action <= ACT_GEN; ++action)
      CHECK(actions[action].graph && !actions[action].execute);
   Id owner = g->level->match;
   CHECK(owner.value && owner.value != g->sim->control[CONTROL_BREAKER].value);
   const fw_flow_progress_t *power = fw_flow_channel(g->reg, owner, POWER_CHANNEL);
   CHECK(power && !power->last_route);
   p->pos = v(2, .9, -12.9);
   aim(p, g->map->controls[CONTROL_BREAKER]);
   c->actions = USE;
   grid_set_stage(g, POWER_BREAKER);
   mate->pos = v(3, .9, -21.5);
   aim(mate, g->map->controls[CONTROL_GENERATOR]);
   c[1].actions = USE;
   interact(g, 1);
   CHECK(mate->action != ACT_GEN && m->power == POWER_BREAKER && !m->balance);
   interact(g, 0);
   CHECK(m->power == POWER_GENERATOR && !g->sim->grid.powered);
   power = fw_flow_channel(g->reg, owner, POWER_CHANNEL);
   CHECK(power->last_route == g->map->graphs[CONTROL_BREAKER]->route && power->by.value == g->sim->pawn[0].value);
   interact(g, 0);
   interact(g, 1);
   CHECK(m->power == POWER_RESTORED && m->balance == 2 && g->sim->grid.powered);
   power = fw_flow_channel(g->reg, owner, POWER_CHANNEL);
   CHECK(power->last_route == g->map->graphs[CONTROL_GENERATOR]->route && power->by.value == g->sim->pawn[1].value);
   Id by;
   CHECK(fw_flow_event_path(g->reg, owner, POWER_CHANNEL, g->map->graphs[CONTROL_BREAKER]->route, &by) &&
         by.value == g->sim->pawn[0].value);
   CHECK(fw_flow_event_path(g->reg, owner, POWER_CHANNEL, g->map->graphs[CONTROL_GENERATOR]->route, &by) &&
         by.value == g->sim->pawn[1].value);
   interact(g, 1);
   CHECK(mate->action != ACT_GEN && m->balance == 2);
   c[1].actions = 0;
   p->pos = v(3.45, .9, -1);
   aim(p, g->map->controls[CONTROL_STORE]);
   interact(g, 0);
   CHECK(p->action == ACT_SHOP);
   CHECK(buy(g, p, FRAG));
   CHECK(!buy(g, p, SMOKE) && m->balance == 0);
   m->balance = 40;
   CHECK(buy(g, p, GAS) && !buy(g, p, GAS) && m->balance == 32);
   CHECK(buy(g, p, REFILL) && buy(g, p, HEAL));
   CHECK(m->balance == 10);
   CHECK(give(p, equip(CORE)));
   p->sel = 3;
   c->toss = 1;
   c->actions = THROW;
   for (int t = 0; t < 25; t++)
   {
      interact(g, 0);
      c->actions = 0;
   }
   cameras_tick(g, false);
   CHECK(camera_motion(g)->view.hands.toss >= .4f && !camera_motion(g)->view.hands.release);
   c->toss = 0;
   c->actions = DROP;
   interact(g, 0);
   cameras_tick(g, true);
   CHECK(!held(p)->type && camera_motion(g)->view.hands.release > 0);
   for (int t = 0; t < 10; t++)
      projectiles(g);
   CHECK(m->balance == 11);
   p->pos = v(-1, .9, 2);
   mate->pos = v(0, .9, 2);
   damage_player(g, 1, 5, p->pos);
   CHECK(!mate->hp);
   aim(p, add(mate->pos, up(-.49)));
   c->actions = USE;
   interact(g, 0);
   CHECK(mate->hp == 3 && mate->shield == 2);
   CHECK(g->sim->recovery[1] == RECOVERY_TICKS && g->level->downed[1].count == LIMBS);
   for (int t = 0; t < RECOVERY_TICKS; t++)
      sync_survivors(g);
   drain_removals(g);
   CHECK(!g->sim->recovery[1] && !g->level->downed[1].count);
   damage_player(g, 1, 5, p->pos);
   CHECK(mate->hp == 3);
   V pos = v(-.5, .27, 1.38);
   CHECK(drop_item(g, equip(M4), pos, ZERO, -1, false));
   aim(p, pos);
   aim(mate, pos);
   g->sim->cmd[1].actions = USE;
   interact(g, 0);
   interact(g, 1);
   CHECK(held(p)->type == M4 && held(mate)->type == AXE && !m->loot[0].gear.type);
   // A failed drop must not consume the weapon. A successful handoff must
   // keep both the chamber and every reserve magazine, even mid-reload.
   held(p)->ammo = 7;
   held(p)->mag[0] = 11;
   Gear carried = *held(p);
   p->yaw = PI * .5f;
   p->load = .9f;
   *c = (Cmd){.actions = DROP_WEAPON};
   Drop saved[DROPS];
   memcpy(saved, m->loot, sizeof saved);
   for (int j = 0; j < DROPS; j++)
      m->loot[j].gear = equip(CORE);
   interact(g, 0);
   CHECK(!memcmp(held(p), &carried, sizeof carried) && p->load == .9f);
   memcpy(m->loot, saved, sizeof saved);
   interact(g, 0);
   Drop *gun = m->loot;
   CHECK(!held(p)->type && !p->load && !gun->armed && !gun->thrown);
   CHECK(!memcmp(&gun->gear, &carried, sizeof carried));
   for (int t = 0; t < 64; t++)
      projectiles(g);
   CHECK(gun->pos.y > 0 && gun->pos.y < .18f);
   aim(mate, gun->pos);
   aim(p, gun->pos);
   c->actions = USE;
   interact(g, 1);
   interact(g, 0);
   CHECK(!held(p)->type && !memcmp(held(mate), &carried, sizeof carried) && !gun->gear.type);
   p->pos = v(-1, .9, 20);
   aim(p, m->bike.pos);
   interact(g, 0);
   CHECK(p->seat == 1);
   m->bike.grounded = true;
   interact(g, 0);
   CHECK(!p->seat && !m->bike.seats[0]);
   p->pos = v(-1.8, .9, 2);
   p->gear[0] = equip(APPLE);
   p->hp = 3;
   p->sel = 0;
   p->cool = 0;
   cameras_tick(g, true);
   CHECK(!camera_motion(g)->view.hands.release && camera_motion(g)->view.drawTime > 0);
   c->actions = DOWN;
   weapons(g, 0);
   CHECK(p->load == 2);
   c->actions = 0;
   for (int t = 0; t < 122; t++)
      weapons(g, 0);
   cameras_tick(g, true);
   CHECK(p->hp == 4.5 && !p->gear[0].type && !camera_motion(g)->view.hands.release);
   V location = m->prop[1].pos;
   fw_body_t *b = body(g, g->level->furn[1].id);
   CHECK(fw_body_mass(b) > 0 && fw_body_push(b, v(.18, .12, .3), add(location, up(.22))));
   CHECK(!fw_body_push(b, v(NAN, 0, 0), location));
   for (int gun = PISTOL; gun < ITEMS; gun++)
   {
      if (!is_gun(gun))
         continue;
      p->gear[0] = equip(gun);
      p->cool = p->kick = p->charge = p->load = 0;
      if (is_shotgun(gun))
         p->load = item[gun].reload * .5f; // Interrupt a shell insertion.
      *c = (Cmd){.actions = DOWN, .ads = 1};
      m->enemy[0] = (Robot){.pos = add(p->pos, v(0, 0, -2.8)), .hp = 12};
      int before = p->hits;
      aim(p, add(m->enemy[0].pos, up(.22)));
      int startFx = g->sim->nextFx;
      weapons(g, 0);
      CHECK(p->aim && !p->load && g->sim->nextFx >= startFx + 2);
      VisualEffect tracer = g->sim->fx[(startFx + 1) % COUNT(g->sim->fx)];
      CHECK(tracer.kind == 1 && len(sub(tracer.a, add(eye(p), mul(look(p), .42f)))) < .00001f);
      CHECK(len(sub(unit(sub(tracer.b, tracer.a)), look(p))) < .00001f);
      if (item[gun].speed)
      {
         bool centered = false;
         for (int k = 0; k < BULLETS; k++)
         {
            Round r = g->sim->round[k];
            if (r.left > 0 && r.gun == gun && !r.owner)
               centered |= r.centered && len(sub(r.pos, tracer.a)) < .00001f && len(sub(r.dir, look(p))) < .00001f;
         }
         CHECK(centered);
      }
      projectiles(g);
      projectiles(g);
      CHECK(held(p)->ammo == item[gun].cap - 1 && p->hits == before + 1 && m->enemy[0].hp < 12);
      if (gun == EAGLE)
         CHECK(m->enemy[0].hp <= 7);
   }
   unsigned marks = fw_decals_count(g->game->level);
   p->gear[0] = equip(PISTOL);
   p->cool = p->kick = 0;
   aim(p, v(-1.8, 0, .96));
   weapons(g, 0);
   projectiles(g);
   CHECK(fw_decals_count(g->game->level) == marks + 1);
   p->gear[0] = equip(AXE);
   p->cool = 0;
   c->fire = 1;
   c->actions = DOWN;
   m->enemy[0] = (Robot){.pos = add(p->pos, v(0, 0, -1.38)), .hp = 3};
   aim(p, m->enemy[0].pos);
   for (int t = 0; t < 44; t++)
      weapons(g, 0);
   c->fire = 0;
   c->actions = UP;
   weapons(g, 0);
   CHECK(!m->enemy[0].hp);
   m->enemy[0] = (Robot){.pos = v(-1, .91, 0), .hp = 3};
   marks = fw_decals_count(g->game->level);
   CHECK(drop_item(g, equip(FRAG), v(-1, .7, 0), ZERO, 0, true));
   for (int t = 0; t < 152; t++)
      projectiles(g);
   CHECK(!m->enemy[0].hp && p->hp == 4.5);
   CHECK(fw_decals_count(g->game->level) == marks + 1);
   for (int t = SMOKE; t <= FIRE; t++)
   {
      marks = fw_decals_count(g->game->level);
      CHECK(drop_item(g, equip(t), v(-1, .3, 0), up(-3), 0, true));
      for (int j = 0; j < 122; j++)
         projectiles(g);
      CHECK(m->area[t - SMOKE].type == t);
      CHECK(fw_decals_count(g->game->level) == marks + (t == FIRE ? 2 : 1));
   }
   // The north porch post is closer than the logical muzzle. A blocked
   // throw keeps both items, and a sighted shot must hit the near surface.
   p->pos = v(2.05f, .9f, 17.08f);
   p->pitch = p->yaw = p->cool = p->swipe = 0;
   *c = (Cmd){.actions = DOWN};
   *held(p) = equip(FRAG);
   held(p)->n = 2;
   cameras_tick(g, false);
   weapons(g, 0);
   cameras_tick(g, true);
   CHECK(held(p)->n == 2 && !camera_motion(g)->view.hands.release);
   *held(p) = equip(PISTOL);
   c->ads = 1;
   marks = fw_decals_count(g->game->level);
   weapons(g, 0);
   CHECK(p->aim && fw_decals_count(g->game->level) == marks + 1);
   p->pos = v(-1.8f, .9f, 2);
   p->cool = 0;
   *held(p) = equip(FRAG);
   held(p)->n = 2;
   cameras_tick(g, false);
   weapons(g, 0);
   cameras_tick(g, true);
   CHECK(held(p)->n == 1 && camera_motion(g)->view.hands.release > 0);
   printf("Host rules, all firearms, axe, grenade fields and recovery passed\n");
}

static void advance_enemies(App *g, int ticks)
{
   for (int t = 0; t < ticks; t++)
   {
      g->sim->m.ticks++;
      enemies(g);
   }
}

static void enemy_checks(App *g)
{
   Match original = g->sim->m;
   Match *m = &g->sim->m;
   Player *p = m->player, *mate = p + 1;
   Robot *r = m->enemy;
   // The closer survivor is behind the west wall. A visible survivor
   // stepping behind cover or deploying smoke must cancel the charge.
   p->pos = v(-8.4, .9, -3);
   mate->pos = v(0, .9, -3);
   *r = (Robot){.kind = LASER, .hp = 3, .pos = {-5, .9, -3}};
   advance_enemies(g, 1);
   CHECK(r->target == 1 && r->timer > 0);
   mate->pos = v(-8.4, .9, -2);
   advance_enemies(g, 1);
   CHECK(!r->timer && mate->hp == 5);
   mate->pos = v(0, .9, -3);
   advance_enemies(g, 1);
   CHECK(r->timer > 0);
   m->area[0] = (Field){.pos = {-2, .9, -3}, .time = 10, .type = SMOKE};
   advance_enemies(g, 18);
   CHECK(!r->timer && mate->hp == 5);
   m->area[0] = (Field){0};
   advance_enemies(g, 18);
   CHECK(r->timer > 0 && mate->hp == 5);
   advance_enemies(g, 1);
   CHECK(mate->hp == 4 && r->rest > 1.19f);
   CHECK(g->sim->fx[(g->sim->nextFx - 1) % COUNT(g->sim->fx)].kind == FX_LASER);

   // A center ray fits beside the post but the beam edge would hit it.
   // Reposition instead of repeatedly firing into the same doorway.
   *r = (Robot){.kind = LASER, .hp = 3, .pos = {1.51, .9, 16}};
   mate->pos = v(1.51, .9, 14);
   p->pos = v(-16, .9, -12);
   CHECK(clear(g, r->pos, mate->pos));
   advance_enemies(g, 1);
   CHECK(!r->timer && r->navigating);

   // Heavy facing stays fixed. The original victim can dodge and a
   // replacement inside the cone receives the committed attack.
   p->pos = v(0, .9, -1.5);
   mate->pos = v(0, .9, 1.5);
   mate->shield = 0;
   *r = (Robot){.kind = HEAVY, .hp = 12, .pos = {0, 1.35, 0}};
   advance_enemies(g, 1);
   CHECK(r->timer > 0 && r->target == 0);
   p->pos = v(1.4, .9, 0);
   mate->pos = v(0, .9, -1.5);
   advance_enemies(g, 47);
   CHECK(r->timer > 0 && fabsf(r->yaw) < .001 && mate->hp == 4);
   advance_enemies(g, 1);
   CHECK(mate->hp == 2 && p->hp == 6 && r->rest > 1.39f);

   // A kill disarms a fuse. An armed runner that loses its target still
   // detonates once. The pillar protects the other player.
   *r = (Robot){.kind = BOMB, .hp = 2, .pos = {0, .675, 0}};
   advance_enemies(g, 1);
   CHECK(r->timer > 0);
   damage_bot(g, 0, 2, 0);
   advance_enemies(g, 40);
   CHECK(p->hp == 6 && p->kills == 1 && m->loot[0].gear.type == CORE);
   *r = (Robot){.kind = BOMB, .hp = 2, .pos = {1.3, .675, 16.68}};
   p->pos = v(.2, .9, 16.68);
   mate->pos = v(2.9, .9, 16.68);
   mate->shield = 0;
   advance_enemies(g, 1);
   CHECK(r->timer > 0);
   p->pos = v(-1.4, .9, 16.68);
   m->area[0] = (Field){.pos = p->pos, .time = 10, .type = SMOKE};
   advance_enemies(g, 39);
   CHECK(!r->hp && p->hp == 4 && mate->hp == 2 && p->kills == 1 && m->loot[1].gear.type == CORE);
   m->area[0] = (Field){0};

   // Nine pellets share one damage cap. Recoil takes 15 ticks along
   // the complete shot vector, truncating against wood even at 50 m/s.
   mate->in = 0;
   p->pos = v(0, 1.65, -2);
   p->shield = 0;
   *r = (Robot){.kind = DRONE, .hp = 3, .pos = {0, 1.65, 0}};
   advance_enemies(g, 33);
   CHECK(r->timer > 0 && p->hp == 4);
   int before = g->sim->nextFx;
   advance_enemies(g, 1);
   CHECK(p->hp == 2 && g->sim->nextFx - before == 9 && r->pos.z == 0);
   advance_enemies(g, 1);
   CHECK(r->pos.z > .82 && r->pos.z < .84);
   advance_enemies(g, 14);
   CHECK(fabsf(r->pos.z - 12.5f) < .002f);
   advance_enemies(g, 1);
   CHECK(fabsf(r->pos.z - 12.5f) < .002f);
   r->pos = v(4, 1.65, 13);
   r->rest = 1.5f;
   r->recoil = unit(v(0, .15, 1));
   advance_enemies(g, 15);
   CHECK(r->pos.z > 14.5f && r->pos.z < 14.53f && r->pos.y > 1.85 && !len(r->recoil));

   r->pos = v(0, 1.65, 0);
   r->recoil = up(1);
   r->rest = 1.5f;
   advance_enemies(g, 15);
   CHECK(r->pos.y > 8 && r->pos.y < 9 && !len(r->recoil));
   r->pos = v(0, 1.65, 15);
   r->recoil = up(1);
   r->rest = 1.5f;
   advance_enemies(g, 15);
   CHECK(fabsf(r->pos.y - 2.9f) < .001f && !len(r->recoil));

   // Park three drones against the east limit with unreachable goals.
   // Two searches fit per tick. The third must get a turn on the next tick.
   for (int i = 0; i < 3; i++)
      m->enemy[i] = (Robot){.kind = DRONE, .hp = 3, .pos = {43.5, 1.65, 2 * i}};
   for (int t = 0; t < 2; t++)
   {
      m->ticks++;
      paths(g);
      for (int i = 0; i < 3; i++)
         pursue(g, m->enemy + i, v(46, 1.65, 2 * i), 2.4f);
   }
   for (int i = 0; i < 3; i++)
      CHECK(m->enemy[i].retry > m->ticks);
   memset(m->enemy, 0, sizeof m->enemy);

   // The south window admits a drone and excludes a ground unit.
   *r = (Robot){.kind = DRONE, .hp = 3, .pos = {12, 1.65, 18}};
   V goal = v(12, .9, 12);
   for (int i = 0; i < 130; i++)
   {
      paths(g);
      pursue(g, r, goal, 2.4f);
   }
   CHECK(r->pos.z < 14);
   *r = (Robot){.kind = WALK, .hp = 3, .pos = {12, .9, 18}};
   for (int i = 0; i < 130; i++)
   {
      paths(g);
      pursue(g, r, goal, 2.4f);
   }
   CHECK(r->pos.z > 15.45f);

   // Changing goals discards an unfinished recovery detour.
   r->waypoint = v(11, .9, 18);
   r->repath = m->ticks + 480;
   r->goal = goal;
   pursue(g, r, v(2, .9, 9), 1.6f);
   CHECK(!r->waypoint.y && r->goal.x == 2);

   // Let an actual table settle across the south opening. A walker
   // must make it around the lodge to the remaining north entrance.
   fw_entity_teleport(g->reg, g->level->furn[0].id, v(0, .42, 15), &ZERO);
   sync_props(g);
   for (int i = 0; i < 45; i++)
      paths(g);
   *r = (Robot){.kind = WALK, .hp = 3, .pos = {0, .9, 19}};
   goal = v(0, .9, 0);
   bool north = false;
   for (int i = 0; i < 4200 && len(sub(r->pos, goal)) > 1; i++)
   {
      m->ticks++;
      paths(g);
      pursue(g, r, goal, 1.6f);
      if (r->pos.z < -15)
         north = true;
   }
   printf(
       "Barricade detour ended at %.2f, %.2f via north %d status %d\n",
       r->pos.x,
       r->pos.z,
       north,
       fw_nav_status(bot_agent(g, 0)));
   CHECK(north && len(sub(r->pos, goal)) <= 1);
   // Barricade the other door too. An approach from off-axis has to
   // reach a real opening and apply force to the furniture.
   fw_entity_teleport(g->reg, g->level->furn[5].id, v(0, .42, -15), &ZERO);
   sync_props(g);
   for (int i = 0; i < 45; i++)
      paths(g);
   *r = (Robot){.kind = HEAVY, .hp = 12, .pos = {5, 1.35, 20}};
   fw_particles_clear(g->game->level);
   for (int i = 0; i < 1100 && !fw_particles_count(g->game->level); i++)
   {
      m->ticks++;
      paths(g);
      pursue(g, r, goal, 1);
   }
   CHECK(fw_particles_count(g->game->level) && r->pos.z > 15.5f && fabsf(r->pos.x) < 1.2f);
   fw_entity_teleport(g->reg, g->level->furn[5].id, g->level->furn[5].pos, &ZERO);
   fw_entity_teleport(g->reg, g->level->furn[0].id, g->level->furn[0].pos, &ZERO);
   sync_props(g);
   *r = (Robot){.kind = HEAVY, .hp = 12, .pos = {0, 1.35, 19}};
   for (int i = 0; i < 360; i++)
   {
      m->ticks++;
      paths(g);
      pursue(g, r, goal, 1);
   }
   CHECK(r->pos.z < 14);
   // Exhaust presentation slots, including two lethal reports for the
   // same target. Every real death must still grant exactly one core.
   unsigned kills = p->kills, cores = 0;
   for (int i = 0; i < DROPS; i++)
      cores += m->loot[i].gear.type == CORE;
   memset(g->sim->falls, 0, sizeof g->sim->falls);
   unsigned serial = g->sim->fallSerial;
   // Older deaths can outlive the enemy slots that produced them.
   for (int i = 0; i < FALLS - ENEMIES; i++)
   {
      m->enemy[0] = (Robot){.kind = WALK, .hp = 1, .pos = {i % 8 - 4, 1, 22 + i / 8}};
      record_fall(g, 0, m->enemy[0].pos, ZERO);
   }
   for (int i = 0; i < ENEMIES; i++)
   {
      m->enemy[i] = (Robot){.kind = i % DRONE, .hp = 2, .pos = {i % 8 - 4, 1, 20 - i / 8}};
      damage_bot(g, i, 2, 0);
      damage_bot(g, i, 2, 0);
   }
   record_fall(g, 0, m->enemy[0].pos, ZERO);
   CHECK(p->kills == kills + ENEMIES && g->sim->fallSerial == serial + FALLS);
   unsigned after = 0;
   for (int i = 0; i < DROPS; i++)
      after += m->loot[i].gear.type == CORE;
   CHECK(after == cores + ENEMIES);
   CHECK(check_fall_isolation(g));
   *m = original;
   CHECK(reset_world(g));
   printf("Enemy target selection, cover, attack timing, flight and barricades passed\n");
}

// Drive every approach in the large layout into a firing lane. This
// isolates route failures from ammunition, damage and aim.
static bool siege_check(App *g)
{
   Match *m = &g->sim->m;
   m->debug = 0;
   build_lodge(g, 10);
   if (!reset_world(g))
      return false;
   for (int w = 4; w <= 5; w++)
   {
      m->phase = BREAK;
      m->wave = w - 1;
      begin_wave(g);
      int n = left(g);
      for (int tick = 0; tick < 4500 && left(g); tick++)
      {
         m->ticks++;
         paths(g);
         for (int i = 0; i < n; i++)
         {
            Robot *r = m->enemy + i;
            if (!r->hp)
               continue;
            V goal = ZERO;
            float best = 1e6;
            for (int j = 0; j < MAXP; j++)
            {
               V d = sub(r->pos, m->player[j].pos);
               if (len(d) < best)
               {
                  best = len(d);
                  goal = m->player[j].pos;
               }
            }
            V head = add(r->pos, up(.35f * botHeight(r->kind)));
            if (best < 14 && clear(g, add(goal, up(.62f)), head))
               r->hp = 0;
            else
               pursue(g, r, goal, r->kind == HEAVY ? 1 : r->kind == DRONE ? 2.4f : 1.6f);
         }
      }
      for (int i = 0; i < n; i++)
      {
         Robot *r = m->enemy + i;
         if (r->hp)
            fprintf(
                stderr,
                "Stalled in wave %d: #%d type %d at %.3f %.3f %.3f nav %d goal %.2f %.2f\n",
                w,
                i,
                r->kind,
                r->pos.x,
                r->pos.y,
                r->pos.z,
                fw_nav_status(bot_agent(g, i)),
                r->goal.x,
                r->goal.z);
      }
      if (left(g))
         return false;
   }
   return true;
}

static void *read_asset(fw_game_t *game, const char *path, size_t *bytes)
{
   char resolved[4096];
   const char *file_path = fw_asset_file(path, resolved, sizeof resolved);
   FILE *file = file_path ? fopen(file_path, "rb") : NULL;
   if (!file)
   {
      perror(path);
      return NULL;
   }
   long size = fseek(file, 0, SEEK_END) ? -1 : ftell(file);
   bool valid = size > 0 && size <= (32L << 20) && !fseek(file, 0, SEEK_SET);
   void *data = valid ? fw_alloc_push_uninit(game->frame, size) : NULL;
   bool ok = data && fread(data, 1, size, file) == (size_t)size;
   fclose(file);
   if (!ok)
      return NULL;
   *bytes = (size_t)size;
   return data;
}

void test_tick(App *g)
{
   Match *m = &g->sim->m;
   Player *p = m->player;
   if (g->testStart)
   {
      switch (g->sim->now - g->testStart)
      {
         case 1:
            m->player[1] = (Player){.in = 1, .joined = 1, .ready = 1};
            g->input.local.role = SUPPORT;
            g->input.local.actions = GO;
            break;
         case 3:
            furniture_checks(g);
            ground_checks(g);
            vehicle_checks(g);
            trade_checks(g);
            eye_checks(g);
            enemy_checks(g);
            inventory_checks(g);
            break;
         case 4:
            CHECK(len(fw_body_velocity_at(body(g, g->level->furn[1].id), m->prop[1].pos)) > .01f);
            m->phase = LOSS;
            g->input.local.actions = STOP;
            break;
         case 5:
            CHECK(m->phase == LOBBY && !g->level->world && !g->sim->group.value);
            CHECK(fw_entity_registry_available(g->reg) == ENTITY_CAPACITY - LIGHT_ENTITIES);
            m->player[1] = (Player){0};
            g->input.local.actions = FREE | TOOL;
            break;
         case 6:
            CHECK(m->debug && m->bots == 1);
            m->bots = 9;
            g->input.local.actions = GO;
            break;
         case 7:
            CHECK(m->count == 10 && m->bots == 9 && g->level->lodge.doors == 4 && g->level->lodge.windows == 6);
            g->input.debugCmd = 1;
            break;
         case 8:
            damage_player(g, 0, 99, ZERO);
            CHECK(p->hp == 6);
            g->input.debugCmd = 3;
            break;
         case 9:
            CHECK(m->phase == WAVE && left(g) == 20);
            break;
         case 210:
         {
            int shots = 0;
            for (int i = 1; i < MAXP; i++)
               shots += m->player[i].shots;
            CHECK(shots > 0);
            CHECK(siege_check(g));
            printf("Nine computer teammates fired %d shots. PASS %d checks\n", shots, g->checks);
            fw_game_exit(g->game, 0);
            break;
         }
      }
      return;
   }
   switch (g->sim->now)
   {
      case 1:
      {
         grid_checks(g);
         CHECK(!capture_bit(-1) && !capture_bit(CONTROL_BREAKER) && !capture_bit(CONTROL_CAPACITY));
         CHECK(network_checks(g));
         CHECK(guest_camera_checks(g->game->frame));
         CHECK(camera_state_checks(g->game->frame));
         CHECK(guest_reload_checks(g->game->frame));
         CHECK(guest_pose_checks(g->game->frame));
         CHECK(route_clip_checks(g->game->frame));
         CHECK(weapon_motion_checks(g->game->frame));
         CHECK(effect_checks(g->game->frame));
         sound_checks(g);
         CHECK(check_sights(g->game->frame));
         for (int library = 0; library < 2; library++)
         {
            size_t n;
            void *data = read_asset(g->game, library ? "assets/equipment.glb" : "assets/grenville.glb", &n);
            CHECK(data);
            unsigned count;
            const fw_part_colliders_t *parts;
            const char *err = fw_part_decode_colliders(data, n, g->game->frame, &parts, &count);
            if (err)
               fprintf(stderr, "%s\n", err);
            CHECK(!err && count == (library ? 10 : 59));
            printf("Decoded %u parts\n", count);
         }
         for (int i = 1; i <= 10; i++)
         {
            build_lodge(g, i);
            CHECK(g->level->lodge.doors == (i <= 3 ? 2 : i <= 6 ? 3 : 4));
         }
         for (int i = 1; i < ITEMS; i++)
         {
            if (!is_gun(i))
               continue;
            Gear w = equip(i);
            CHECK(reserve(p, &w) > 0);
            w.ammo--;
            reload_done(p, &w);
            CHECK(w.ammo == item[i].cap);
         }
         g->input.local.actions = GO;
         g->input.local.waves = 2;
         break;
      }
      case 2:
         CHECK(g->level->world && m->phase == PREP && p->hp == 6 && held(p)->type == PISTOL);
         pool_checks(g);
         const char *driver = getenv("SDL_AUDIODRIVER");
         if (driver && !strcmp(driver, "dummy"))
            audio_checks(g);
         printf("Lodge %d walls, %d boxes, %d meshes\n", g->level->lodge.ns, g->level->lodge.n, g->level->lodge.nm);
         for (int sign = -1; sign <= 1; sign += 2)
         {
            CHECK(clear(g, v(0, 1.43, sign * 18.2), v(0, 1.43, sign * 14.2)));
            for (int side = -1; side <= 1; side += 2)
               for (int j = 0; j < 5; j++)
               {
                  float x = side * ((float[]){2.05, 6.41, 9.92, 14.12, 17.62})[j];
                  V d = v(0, 0, -sign);
                  Hit timber = cast(g, v(x, 1.4f, sign * 18.2f), d, 2, 0, -1);
                  Hit stone = cast(g, v(x, .23f, sign * 18.2f), d, 2, 0, -1);
                  CHECK(timber.what == MAP && fabsf(timber.dist - 1.35f) < .025f);
                  CHECK(stone.what == MAP && fabsf(stone.dist - 1.24f) < .025f);
               }
         }
         CHECK(g->opts.headless);
         visuals_tick(g);
         unsigned flakes = fw_particles_count(g->game->level);
         burst_fx(g, (Effect){.kind = FX_BLAST});
         CHECK(flakes > 0);
         CHECK(fw_particles_count(g->game->level) >= flakes + 109);
         unsigned sparks = fw_particles_count(g->game->level);
         int visuals = g->sim->nextFx;
         effect(g, (Effect){.kind = FX_SPARK, .sound = -1});
         CHECK(fw_particles_count(g->game->level) > sparks && g->sim->nextFx == visuals);
         unsigned marks = fw_decals_count(g->game->level);
         surface_mark(g, (Effect){.kind = FX_MOLOTOV, .b = up(1)});
         CHECK(fw_decals_count(g->game->level) == marks + 2);

         break;
      case 20:
         CHECK(p->pos.y > .84 && p->pos.y < 1);
         CHECK(fw_game_tap(g->game, LEAP));
         break;
      case 40:
         printf("Jump y %.3f\n", p->pos.y);
         CHECK(p->pos.y > 1.55);
         break;
      case 64:
         fw_entity_teleport(g->reg, g->sim->pawn[0], v(2.05, .92, 18.6), &ZERO);
         CHECK(fw_game_press(g->game, MOVE_AHEAD));
         break;
      case 90:
         printf("Porch collision z %.3f\n", p->pos.z);
         CHECK(p->pos.z > 17.09 && p->pos.z < 17.45);
         CHECK(g->sim->gait[0].stride > 0);
         CHECK(fw_game_release(g->game, MOVE_AHEAD));
         fw_entity_teleport(g->reg, g->sim->pawn[0], v(-1.8, .92, 2), &ZERO);
         break;
      case 100:
      {
         begin_wave(g);
         CHECK(left(g) == 2);
         m->enemy[0].pos = add(p->pos, v(0, 0, -4));
         Hit h = cast(g, eye(p), look(p), 12, BOT, -1);
         CHECK(h.what == BOT && h.part);
         CHECK(fw_game_tap(g->game, FIRE_GUN));
         break;
      }
      case 104:
         CHECK(p->shots == 1 && p->hits == 1 && p->kills == 1);
         CHECK(fw_game_tap(g->game, RELOAD_GUN));
         break;
      case 205:
         CHECK(held(p)->ammo == 7 && reserve(p, held(p)) == 27);
         damage_bot(g, 1, 12, 0);
         break;
      case 206:
         CHECK(m->phase == BREAK);
         m->clock = 1;
         break;
      case 207:
         CHECK(m->wave == 2 && left(g) == 4);
         break;
      case 310:
         CHECK(m->power == POWER_BREAKER && m->powerTick == 300 && !g->sim->grid.powered);
         for (int i = 0; i < 4; i++)
            damage_bot(g, i, 12, 0);
         break;
      case 311:
         CHECK(m->phase == WIN);
         g->input.local.actions = STOP;
         break;
      case 312:
         CHECK(!g->level->world && m->phase == LOBBY);
         g->input.local.role = ENGINEER;
         g->input.local.actions = GO;
         break;
      case 315:
         CHECK(held(p)->type == FIELD && m->run == 2);
         damage_player(g, 0, 6, ZERO);
         break;
      case 316:
         CHECK(m->phase == LOSS);
         g->input.local.actions = STOP;
         break;
      case 317:
         g->input.local.actions = GO;
         break;
      case 318:
         begin_wave(g);
         break;
      default:
         if (g->sim->now > 318 && m->phase == LOSS)
         {
            printf("Contact robots reached the spawn and knocked out the player in %.1fs\n", m->ticks * DT);
            CHECK(m->ticks > 420);
            g->input.local.actions = STOP;
            g->testStart = g->sim->now;
         }
         else if (g->sim->now > 318 && !(g->sim->now % 600))
         {
            printf(
                "tick %d HP %.1f bot positions %.1f, %.1f and %.1f, %.1f\n",
                g->sim->now,
                p->hp,
                m->enemy[0].pos.x,
                m->enemy[0].pos.z,
                m->enemy[1].pos.x,
                m->enemy[1].pos.z);
            CHECK(g->sim->now < 3600);
         }
         break;
   }
}

// A stationary marksman uses the same trigger and reload commands as a human.
// The test accelerates breaks and replenishes supplies between waves.
void defense_check(App *g)
{
   Match *m = &g->sim->m;
   Player *p = &m->player[0];
   if (m->phase == LOBBY)
   {
      g->input.local.actions = GO;
      return;
   }
   if (m->phase == WIN)
   {
      printf("Five waves complete with %d kills from %d shots.\n", p->kills, p->shots);
      fw_game_exit(g->game, 0);
      return;
   }
   if (m->phase == LOSS || g->sim->now - g->testStart > 5000)
   {
      fprintf(stderr, "Wave %d failed at %.1fs, HP %.2f\n", m->wave, m->ticks * DT, p->hp);
      for (int i = 0; i < ENEMIES; i++)
         if (m->enemy[i].hp)
         {
            Robot *r = &m->enemy[i];
            fprintf(
                stderr,
                "Unit %d type %d at %.2f %.2f %.2f nav %d\n",
                i,
                r->kind,
                r->pos.x,
                r->pos.y,
                r->pos.z,
                fw_nav_status(bot_agent(g, i)));
         }
      fw_game_exit(g->game, 1);
      return;
   }
   if (m->phase == PREP || m->phase == BREAK)
   {
      g->testStart = g->sim->now;
      printf("Starting wave %d with %d kills at tick %u\n", m->wave + 1, p->kills, m->ticks);
      refill(p, false);
      m->clock = 1;
      return;
   }
   if (!held(p)->ammo)
   {
      CHECK(fw_game_tap(g->game, RELOAD_GUN));
      return;
   }
   V o = eye(p);
   float best = 1e6;
   for (int i = 0; i < ENEMIES; i++)
   {
      Robot *r = &m->enemy[i];
      if (!r->hp)
         continue;
      V pos = add(r->pos, up(botHeight(r->kind) * .35f)), dir = sub(pos, o);
      float dist = len(dir);
      if (dist >= best || !clear(g, o, pos))
         continue;
      best = dist;
      g->sim->yaw = atan2f(dir.x, -dir.z);
      g->sim->pitch = asinf(dir.y / dist);
   }
   if (best < 28)
      CHECK(fw_game_tap(g->game, FIRE_GUN));
}

// Two real networked runs. The fixture positions the party, shortens breaks
// and stocks magazines. Every robot in the first run dies from normal gameplay.
static void face(App *g, V target)
{
   Player p = *self(g);
   aim(&p, target);
   g->sim->yaw = p.yaw;
   g->sim->pitch = p.pitch;
}

// The Python fixture starts peers after the host has begun combat and
// drops traffic until Fieldwork reports the two connection losses.
void continuity_check(App *g)
{
   Match *m = &g->sim->m;
   Player *p = m->player + 1, *fresh = p + 1;
   CHECK(g->sim->now < 3600);
   if (m->phase && p->joined)
   {
      const fw_player_t *first = fw_player_at(&g->input.players.roster, 1);
      CHECK(first);
      if (!g->testPlayer)
         g->testPlayer = first->id;
      CHECK(g->testPlayer == first->id);
      if (!g->testPawn.value)
         g->testPawn = g->sim->pawn[1];
      CHECK(g->testPawn.value && g->testPawn.value == g->sim->pawn[1].value);
   }
   if (g->guest)
   {
      if (g->testStart)
      {
         unsigned t = g->sim->now - g->testStart;
         if (g->input.me == 2 && t == 35)
            CHECK(fw_game_release(g->game, TOSS));
         // The roster and snapshots arrive independently. Keep the first
         // guest connected until it sees the late guest's pawn retire, so
         // both clients can check the first identity through their last tick.
         if (t > 70 && (g->input.me == 2 || !fresh->joined))
         {
            CHECK(g->input.me == 2 || !g->sim->pawn[2].value);
            CHECK(held(self(g))->type == (g->input.me == 1 ? EMPTY : PISTOL) && m->bike.pos.x > 2.f);
            fw_game_exit(g->game, 0);
         }
         return;
      }
      if (!g->connected)
         return;
      CHECK(m->count == 1 && g->level->lodge.doors == 2);
      // Neither guest repairs the grid. A late join or resume must apply
      // the original outage, even if the guest missed the transition.
      CHECK(g->sim->grid.powered == (m->ticks < 300));
      CHECK(m->powerTick == (m->ticks < 300 ? 0u : 300u));
      if (g->input.me == 1 && m->phase == WAVE && p->hp && !g->coopSteps)
      {
         CHECK(fw_game_tap(g->game, FIRE_GUN));
         g->coopSteps = 1;
      }
      if (m->phase == BREAK && fresh->in && p->in && p->hp == 6 && fresh->hp == 6)
      {
         CHECK(match_records(g));
         Player *local = self(g);
         CHECK(local->role == SUPPORT && held(local)->type == PISTOL);
         CHECK(local->shots == (g->input.me == 1) && local->kills == (g->input.me == 1));
         CHECK(held(local)->ammo == (g->input.me == 1 ? 6 : 7));
         CHECK((local->gear[2].type == APPLE) == (g->input.me == 1));
         if (g->input.me == 1)
         {
            face(g, m->player[0].pos);
            CHECK(fw_game_tap(g->game, DISCARD));
         }
         else
         {
            // On a late join the first snapshot resets the camera. Wait
            // for the host to confirm the ATV is under the crosshair.
            face(g, m->bike.pos);
            if (local->action != ACT_RIDE)
               return;
            CHECK(fw_game_press(g->game, TOSS));
         }
         printf("Result continuity wave=1 players=3 resumed=1 fresh=1\n");
         g->testStart = g->sim->now;
      }
      return;
   }
   if (m->phase == LOBBY)
   {
      g->input.local.actions = GO;
      return;
   }
   if (m->phase == PREP)
   {
      m->invulnerable = 1;
      begin_wave(g);
      printf("Waiting for late player\n");
      return;
   }
   // The interact edge arrives before this update. Check the revive or
   // pickup after the host has actually simulated the command.
   if (g->input.local.actions & USE)
      return;
   // Check the inventory through the shove while this player owns the
   // seat. A final departure must destroy it, unlike a reservation.
   if (g->coopSteps >= 8 && fresh->in)
      CHECK(held(fresh)->type == PISTOL);
   switch (g->coopSteps)
   {
      case 0:
         if (!p->in)
            break;
         CHECK(!p->hp && !p->kills && m->count == 1 && left(g) == 2);
         face(g, add(p->pos, up(-.49f)));
         CHECK(fw_game_tap(g->game, INTERACT));
         g->coopSteps++;
         break;
      case 1:
         CHECK(p->hp == 3);
         if (!p->shots)
            break;
         CHECK(give(p, equip(APPLE)));
         damage_bot(g, 0, 12, 1);
         printf("Interrupt wave connection\n");
         g->coopSteps++;
         break;
      case 2:
      case 5:
         if (!p->in)
         {
            const fw_player_t *reserved = fw_player_at(&g->input.players.roster, 1);
            CHECK(!p->seat && !p->hold && reserved && (reserved->flags & FW_PLAYER_RESERVED));
            printf("Reservation %d active\n", g->coopSteps == 2 ? 1 : 2);
            g->coopSteps++;
         }
         break;
      case 3:
         if (!p->in)
            break;
         CHECK(!p->hp && p->kills == 1 && p->shots == 1 && held(p)->ammo == 6 && p->gear[2].type == APPLE);
         face(g, add(p->pos, up(-.49f)));
         CHECK(fw_game_tap(g->game, INTERACT));
         g->coopSteps++;
         break;
      case 4:
         CHECK(p->hp == 3);
         if (m->phase == WAVE)
            damage_bot(g, 1, 12, 0);
         else if (m->clock < 3570)
         {
            printf("Interrupt break connection\n");
            g->coopSteps++;
         }
         break;
      case 6:
         if (!p->in)
            break;
         CHECK(p->hp == 6 && held(p)->ammo == 6 && p->kills == 1 && p->gear[2].type == APPLE);
         printf("Waiting for intermission player\n");
         g->coopSteps++;
         break;
      case 7:
         if (!fresh->in)
            break;
         m->bike = (Quad){.pos = {1.28f, .60f, 2.0f}, .grounded = true};
         // Make room for the returning guest's partially spent pistol.
         m->player[0].gear[0] = equip(AXE);
         CHECK(match_records(g));
         const fw_player_t *late = fw_player_at(&g->input.players.roster, 2);
         CHECK(late && late->id != g->testPlayer && late->id != g->input.players.local);
         CHECK(fresh->hp == 6 && held(fresh)->ammo == 7 && !fresh->kills && !fresh->gear[2].type);
         printf("Result continuity wave=1 players=3 resumed=1 fresh=1\n");
         g->testStart = g->sim->now;
         g->coopSteps++;
         break;
      case 8:
         for (int i = 0; i < DROPS; i++)
            if (m->loot[i].gear.type == PISTOL && m->loot[i].pos.y < .18f)
            {
               CHECK(!held(p)->type && m->loot[i].gear.ammo == 6);
               face(g, m->loot[i].pos);
               CHECK(fw_game_tap(g->game, INTERACT));
               g->coopSteps++;
               break;
            }
         CHECK(g->sim->now - g->testStart < 100);
         break;
      default:
         CHECK(g->sim->now - g->testStart < 300);
         if (g->sim->now - g->testStart > 100 && !fresh->joined && !p->joined)
         {
            CHECK(held(self(g))->type == PISTOL && held(self(g))->ammo == 6);
            printf("Host picked up the guest's six-round pistol\n");
            CHECK(m->bike.pos.x > 2 && !g->sim->pawn[2].value);
            printf("Guest ATV shove preserved inventory and departure released the seat\n");
            fw_game_exit(g->game, 0);
         }
   }
}

// Delayed snapshots leave the previous prompt on screen while an input is in flight.
static void interaction_check(App *g)
{
   Match *m = &g->sim->m;
   unsigned t = m->ticks;
   Player *p = m->player + 1;
   CHECK(t < 480);
   if (!g->guest)
   {
      if (t == 3)
      {
         fw_entity_teleport(g->reg, g->sim->pawn[0], v(2.25, .91, -1), &ZERO);
         fw_entity_teleport(g->reg, g->sim->pawn[1], v(3.45, .91, -1), &ZERO);
      }
      if (t == 55)
      {
         CHECK(p->action == ACT_SHOP);
         damage_player(g, 0, 20, ZERO);
      }
      if (t == 140)
      {
         CHECK(m->player[0].hp == 3 && g->input.menu == GAME);
         fw_entity_teleport(g->reg, g->sim->pawn[1], v(1.3, .92, 21), &ZERO);
      }
      // Publish a ride prompt, then move the ATV before the guest's press can arrive.
      if (p->action == ACT_RIDE && !g->testStart)
         g->testStart = t;
      if (g->testStart && t == g->testStart + 6)
         m->bike.pos = v(6, .56, 21);
      // Both E presses and both complete Q gestures must reach the authority in order.
      const unsigned expected[] = {USE, USE, SHOVE, DROP, THROW, DROP};
      unsigned edge = g->sim->cmd[1].actions & (USE | SHOVE | THROW | DROP);
      if (edge)
      {
         CHECK(g->coopSteps < COUNT(expected) && edge == expected[g->coopSteps]);
         if (edge == SHOVE)
            CHECK(g->testStart && t > g->testStart + 6 && p->action != ACT_RIDE);
         if (edge == DROP)
         {
            CHECK(!m->bike.shove && held(p)->type == PISTOL);
            CHECK(expected[g->coopSteps - 1] == SHOVE ? !p->throwTime : p->throwTime >= .4f);
         }
         g->coopSteps++;
      }
      if (g->coopSteps != COUNT(expected) || held(p)->type)
         return;
      if (!g->trial.since)
         g->trial.since = t;
      if (t - g->trial.since < 45)
         return;
   }
   else
   {
      switch (g->coopSteps)
      {
         case 0:
            face(g, g->map->controls[CONTROL_STORE]);
            if (m->player[0].hp || p->action != ACT_SHOP)
               return;
            face(g, add(m->player[0].pos, up(-.49f)));
            CHECK(fw_game_tap(g->game, INTERACT));
            break;
         case 1:
            CHECK(g->input.menu == GAME);
            if (m->player[0].hp != 3)
               return;
            face(g, g->map->controls[CONTROL_STORE]);
            if (p->action != ACT_SHOP)
               return;
            CHECK(fw_game_tap(g->game, INTERACT));
            g->testStart = g->sim->now;
            break;
         case 2:
            if (g->input.menu != SHOP)
               return;
            CHECK(g->sim->now - g->testStart > 1); // Waited for host confirmation.
            go(g, GAME);
            break;
         case 3:
            if (p->pos.z < 20)
               return;
            face(g, m->bike.pos);
            if (p->action != ACT_RIDE)
               return;
            CHECK(held(p)->type == PISTOL && fw_game_press(g->game, TOSS));
            g->testStart = g->sim->now;
            break;
         case 4:
         case 6:
            if (g->sim->now - g->testStart < 40)
               return;
            CHECK(p->action != ACT_RIDE && fw_game_release(g->game, TOSS));
            g->testStart = g->sim->now;
            break;
         case 5:
            if (g->sim->now - g->testStart < 30)
               return;
            CHECK(held(p)->type == PISTOL && fw_game_press(g->game, TOSS));
            g->testStart = g->sim->now;
            break;
         default:
            if (held(p)->type)
               return;
      }
      if (g->coopSteps++ < 7)
         return;
   }
   printf("Result interactions revive=1 shop=1 rejected-shove=1 throw=1\n");
   fw_game_exit(g->game, 0);
}

void coop_check(App *g)
{
   Match *m = &g->sim->m;
   Player *p = self(g);
   unsigned t = m->ticks;
   if (!g->guest && m->phase == WAVE && t % 900 == 0 && left(g) <= 3)
      for (int j = 0; j < ENEMIES; j++)
      {
         Robot *r = m->enemy + j;
         if (r->hp)
            printf(
                "Wave %d tick %u, remaining unit %d kind %d at %.2f %.2f %.2f nav %d\n",
                m->wave,
                t,
                j,
                r->kind,
                r->pos.x,
                r->pos.y,
                r->pos.z,
                fw_nav_status(bot_agent(g, j)));
      }
   if (g->sim->now > 24000)
   {
      fprintf(stderr, "Co-op timeout in run %u wave %d with %d enemies\n", m->run, m->wave, left(g));
      fw_game_exit(g->game, 8);
      return;
   }
   if (g->guest && !g->connected)
      return;
   if (!m->phase)
   {
      CHECK(!g->sim->group.value);
      if (g->guest)
      {
         if (!p->ready && g->readyRun != m->run + 1)
         {
            g->input.local.actions |= READY;
            g->readyRun = m->run + 1;
         }
      }
      else
      {
         const char *code = fw_net_room_name(g->net);
         if (*code && !g->testStart)
         {
            printf("Room %s\n", code);
            g->testStart = g->sim->now;
         }
         if (crew_lobby(g, false).ready == (unsigned)g->opts.clients)
            g->input.local.actions |= GO;
      }
      return;
   }
   CHECK(m->count == g->opts.clients + 1);
   if (g->opts.interactions)
   {
      interaction_check(g);
      return;
   }
   if (m->phase == WIN || m->phase == LOSS)
   {
      CHECK(m->run == 1 ? m->phase == WIN && m->wave == 5 : m->phase == LOSS);
      // The guest exits on the second result. Its live ID can disappear
      // before or after the host observes the first results tick.
      if (!g->guest && m->run == 2 && !fw_player_at(&g->input.players.roster, 1))
      {
         CHECK(!m->player[1].in && m->player[1].joined);
         CHECK(match_records(g));
      }
      if (!g->testStart)
      {
         g->testStart = g->sim->now;
         CHECK(match_records(g));
         int kills = 0, shots = 0;
         for (int i = 0; i < MAXP; i++)
         {
            kills += m->player[i].kills;
            shots += m->player[i].shots;
         }
         printf(
             "Result run=%u wave=%d players=%d kills=%d shots=%d balance=%d\n",
             m->run,
             m->wave,
             m->count,
             kills,
             shots,
             m->balance);
         if (m->run == 1)
         {
            CHECK(shots && kills && m->balance == 2);
            // The guest must actually have received host contacts during
            // the waves, including across loss, reordering and reconnects.
            const fw_surface_history_t *h = &g->level->tracks.marks;
            bool footprints = false;
            for (unsigned i = 0; i < h->serial && i < FW_SURFACE_MARKS; ++i)
               if (h->marks[i].pressure && (h->marks[i].brush == METAL_FOOT || h->marks[i].brush == HEAVY_FOOT))
                  footprints = true;
            CHECK(footprints);
            if (g->guest)
               CHECK(g->mp.ackSamples && g->mp.prediction.feedbackCount);
         }
         else
         {
            CHECK(!kills && !shots && !m->balance);
            if (g->guest)
               fw_game_exit(g->game, 0);
         }
      }
      if (!g->guest && g->sim->now - g->testStart > 75)
      {
         if (m->run == 1)
            g->input.local.actions |= STOP;
         else
            fw_game_exit(g->game, 0);
         g->testStart = 0;
      }
      return;
   }
   g->testStart = 0;
   if (m->run == 2)
   {
      CHECK(!p->shots && !m->balance);
      if (g->guest)
         CHECK(fw_game_set_button(g->game, MOVE_AHEAD, t >= 10 && t < 32));
      if (!g->guest && t == 80)
      {
         CHECK(m->player[1].pos.z < 1.5f);
         printf("Second run guest movement confirmed\n");
      }
      if (!g->guest && t == 90)
         for (int i = 0; i < MAXP; i++)
            damage_player(g, i, 20, ZERO);
      return;
   }
   if (m->phase == PREP)
   {
      if (!g->guest)
      {
         if (t == 3)
         {
            m->balance = 4;
            fw_entity_teleport(g->reg, g->sim->pawn[0], v(2.25, .91, -1), &ZERO);
            fw_entity_teleport(g->reg, g->sim->pawn[1], v(3.45, .91, -1), &ZERO);
         }
         if (t == 65)
         {
            CHECK(m->balance == 2 && m->player[1].gear[2].type == FRAG);
            damage_player(g, 0, 20, ZERO);
         }
         if (t == 130)
         {
            CHECK(p->hp == 3);
            fw_entity_teleport(g->reg, g->level->furn[1].id, v(3.45, .51, -2.34), &ZERO);
         }
         // Observe the actual impact, independent of friction or the chair settling.
         if (t > 140 && m->player[1].shots)
            for (int j = 0; j < COUNT(g->sim->fx); j++)
               if (g->sim->fx[j].kind == FX_TRACER && len(sub(g->sim->fx[j].b, m->prop[1].pos)) < .65f)
                  g->coopSteps |= 8;
         if (t == 215)
         {
            CHECK(m->player[1].shots == 1);
            CHECK(g->coopSteps & 8);
            fw_entity_teleport(g->reg, g->level->furn[1].id, g->level->furn[1].pos, &ZERO);
            fw_entity_teleport(g->reg, g->sim->pawn[0], v(-1.8, .91, 2), &ZERO);
            fw_entity_teleport(g->reg, g->sim->pawn[1], v(-.87, .91, 2), &ZERO);
            printf("Guest purchase, revive and chair shot passed\n");
            m->clock = 1;
         }
      }
      else if (g->input.me == 1)
      {
         if (t >= 20 && t < 65 && !(g->coopSteps & 1))
         {
            face(g, g->map->controls[CONTROL_STORE]);
            g->input.local.buy = FRAG;
            g->coopSteps |= 1;
         }
         if (t >= 80 && t < 130 && !(g->coopSteps & 2))
         {
            face(g, add(m->player[0].pos, up(-.49)));
            CHECK(fw_game_tap(g->game, INTERACT));
            g->coopSteps |= 2;
         }
         if (t >= 165 && !(g->coopSteps & 4))
         {
            CHECK(m->balance == 2 && m->player[0].hp == 3 && m->prop[1].pos.x > 3);
            face(g, add(m->prop[1].pos, up(-.04)));
            CHECK(fw_game_tap(g->game, FIRE_GUN));
            g->coopSteps |= 4;
         }
      }
      return;
   }
   if (m->phase == BREAK)
   {
      if (!g->guest && m->clock < 3570)
      {
         printf("Finished wave %d at tick %u\n", m->wave, t);
         for (int i = 0; i < MAXP; i++)
            if (m->player[i].in)
               refill(m->player + i, false);
         m->clock = 1;
      }
      return;
   }
   if (!p->hp)
      return;
   if (!held(p)->ammo)
   {
      if (!p->load && g->sim->now % 12 == 0)
         CHECK(fw_game_tap(g->game, RELOAD_GUN));
      return;
   }
   // Use the playtest sight line on headless guests too. Shooting through
   // walls wastes the party's magazines before the last heavy arrives.
   float best = 26;
   int pick = -1;
   for (int i = 0; i < ENEMIES; i++)
   {
      Robot *r = m->enemy + i;
      if (!r->hp)
         continue;
      V pos = add(r->pos, up(botHeight(r->kind) * .35f));
      float d = len(sub(pos, eye(p)));
      if (d < best && sightline(g, eye(p), pos))
      {
         pick = i;
         best = d;
         face(g, pos);
      }
   }
   // Aim down sights so the test shoots along the chosen sight line.
   // Let the host use the regular weapon cooldown as in defense_check.
   CHECK(fw_game_set_button(g->game, AIM_GUN, pick >= 0));
   if (pick >= 0 && (!g->guest || g->sim->now % 16 == 0))
      CHECK(fw_game_tap(g->game, FIRE_GUN));
}

// Validate the staged libraries without opening a window or touching installed assets.
typedef struct
{
   const char *directory;
   bool test_drops;
} AssetCheck;

static bool validate_file(fw_game_t *game, int i, const char *path, bool test_drops)
{
   size_t size;
   void *data = read_asset(game, path, &size);
   if (!data)
      return false;
   if (i < 0)
   {
      unsigned count;
      const fw_part_colliders_t *parts;
      const char *error = fw_part_decode_colliders(data, size, game->frame, &parts, &count);
      if (error)
         fprintf(stderr, "%s\n", error);
      return !error && count == (i == -2 ? 5 : 59);
   }
   fw_alloc_tmp_t rig = fw_alloc_tmp_begin(game->engine);
   bool ok = check_character(data, size, game->engine, game->frame, path, i == ACTORS, test_drops && i == AVATARS);
   fw_alloc_tmp_end(&rig);
   return ok;
}

// One asset per tick lets each decoder use the full frame arena.
static void validate_asset(fw_game_t *game, bool paused)
{
   (void)paused;
   const AssetCheck *check = game->launch;
   int i = (int)fw_game_completed_ticks(game) - 2;
   char name[32] = "grenville.glb", path[4096];
   if (i == -2)
      strcpy(name, "sights.glb");
   else if (i == ACTORS)
      strcpy(name, "arms.glb");
   else if (i >= 0)
      snprintf(name, sizeof name, "actor%02d.glb", i);
   int n = snprintf(path, sizeof path, "%s/%s", check->directory, name);
   bool ok = n > 0 && n < (int)sizeof path && validate_file(game, i, path, check->test_drops);
   if (!ok)
      fprintf(stderr, "Invalid Grenville asset %s\n", path);
   if (!ok || i == ACTORS)
      fw_game_exit(game, ok ? 0 : 1);
}

bool check_assets(const char *directory, bool test_drops)
{
   fw_game_config_t config = {.frame_bytes = 128u << 20, .fixed_frame = true, .worker_threads = -1};
   fw_game_module_t module = {.state_size = 1, .fixed_update = validate_asset};
   return fw_game_run_headless(&config, &module, &(AssetCheck){directory, test_drops}) == 0;
}
