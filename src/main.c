#include "grenville.h"
static void preferences(App *g, bool save)
{
   if (g->opts.headless || g->opts.style)
      return;
   if (!g->prefs[0] &&
       !fw_game_preferences_path("Grenville", "GazNotIncluded", "settings.txt", g->prefs, sizeof g->prefs))
      return;
   char data[160];
   if (save)
   {
      snprintf(
          data,
          sizeof data,
          "%d %d %f %f %f %f %f %d",
          g->palette,
          g->toggle,
          g->sens,
          g->vol,
          g->sfx,
          g->uiVol,
          g->nameSize,
          g->headphones);
      if (!fw_game_preferences_write(g->prefs, data))
         message(g, "Could not save settings");
   }
   else
   {
      int palette, toggle, headphones = 0;
      float sens, vol, sfx, ui, names;
      if (fw_game_preferences_read(g->prefs, data, sizeof data) &&
          sscanf(data, "%d %d %f %f %f %f %f %d", &palette, &toggle, &sens, &vol, &sfx, &ui, &names, &headphones) >= 7)
      {
         g->palette = clamp(palette, 0, 4);
         g->toggle = !!toggle;
         g->headphones = !!headphones;
         g->sens = clamp(sens, .0003, .006);
         g->vol = clamp(vol, 0, 1);
         g->sfx = clamp(sfx, 0, 1);
         g->uiVol = clamp(ui, 0, 1);
         g->nameSize = clamp(names, .5, 2);
      }
   }
}
static bool init(fw_game_t *game)
{
   App *g = game->state;
   g->game = game;
   g->opts = *(Launch *)game->launch;
   g->local = (Cmd){.waves = 5, .role = SUPPORT};
   g->sens = .0024;
   g->vol = .7;
   g->hover = -1;
   g->sfx = g->uiVol = g->nameSize = 1;
   preferences(g, false);
   if (!lodge_load(g))
      return false;
   char lighting_path[1024] = {0};
   if (!g->opts.headless)
      fw_game_preferences_path("Grenville", "GazNotIncluded", "lighting.txt", lighting_path, sizeof lighting_path);
   lighting_init(&g->lighting, lighting_path);
   if (!fw_particles_create(game->level, (fw_particle_limits_t){24576, 4096}, &g->effectTick) ||
       !fw_decals_create(game->level, 768, &g->effectTick))
      return false;
   if (!g->opts.headless && !media(g))
      return false;
   lobby(g);
   if (g->opts.host || g->opts.code || g->opts.connect)
   {
      if (!network(g))
         return false;
      go(g, ROOM);
   }
   if (g->opts.solo || g->opts.style == 2)
      go(g, ROOM);
   if (g->opts.style == 3 || g->opts.style >= 5 || g->opts.solo)
      g->local.actions = GO;
   if (g->opts.style == 4)
      go(g, WARDROBE);
   if (g->opts.style == 9)
      for (int i = 1; i <= 2; i++)
      {
         g->m.player[i] = (Player){.in = 1, .joined = 1};
         g->cmd[i] = (Cmd){.role = SUPPORT, .avatar = i == 1 ? 2 : 0, .yaw = PI, .actions = READY};
      }
   if (g->opts.style == 5)
   {
      g->local.role = ENGINEER;
      g->local.actions |= FREE;
   }
   return true;
}
// Integration harness uses the same command stream, admission and match code as a live room.
static void automatic(App *g)
{
   Match *m = &g->m;
   int want = g->opts.clients + 1;
   if (g->now > 1200)
   {
      fprintf(stderr, "Timed out in phase %d, roster %d\n", m->phase, m->count);
      fw_game_exit(g->game, 3);
      return;
   }
   if (g->guest)
   {
      if (g->connected && g->me && !m->phase && !self(g)->ready && g->now % 30 == 0)
         g->local.actions |= READY;
      if (playing(g))
      {
         if (!self(g)->shots && m->ticks < 20)
            g->local.actions |= DOWN;
         g->keys[FW_KEY_W] = m->ticks < 40;
      }
      if (m->phase == WIN)
      {
         bool ok = m->count == want && self(g)->shots == 1 && g->lodge.doors == (want > 6 ? 4 : want > 3 ? 3 : 2);
         printf(
             "Guest %d received results for %d players, shots %d, doors %d\n",
             g->me,
             m->count,
             self(g)->shots,
             g->lodge.doors);
         fw_game_exit(g->game, ok ? 0 : 4);
      }
   }
   else
   {
      int ready = 1;
      for (int i = 1; i < MAXP; i++)
         ready += m->player[i].in && m->player[i].ready;
      if (!m->phase && ready == want)
      {
         g->local.waves = 1;
         g->local.actions |= GO;
      }
      if (m->phase == PREP && m->ticks == 50)
         begin_wave(g);
      if (m->phase == WAVE && m->ticks >= 110)
      {
         for (int i = 1; i < want; i++)
         {
            if (m->player[i].shots != 1 || m->player[i].pos.z >= 1.8 + (i / 5) * 1.3)
            {
               fprintf(
                   stderr, "Input error for guest %d: %d shots, z=%.2f\n", i, m->player[i].shots, m->player[i].pos.z);
               fw_game_exit(g->game, 5);
               return;
            }
         }
         for (int i = 0; i < ENEMIES; i++)
            damage_bot(g, i, 12, 0);
      }
      if (m->phase == WIN && !g->testStart)
         g->testStart = g->now;
      if (g->testStart && g->now > g->testStart + 60)
      {
         printf("Host verified %d players, authoritative guest motion and fire, wave and victory\n", m->count);
         fw_game_exit(g->game, m->count != want);
      }
   }
}
static void update(fw_game_t *game, bool paused)
{
   (void)paused;
   App *g = game->state;
   // Freeze the solo scene for comparisons. A network session must keep ticking.
   if (g->lighting.open && !g->net)
   {
      // Preview pulse and sway without advancing the match or the weather.
      if (g->lighting.page == LIGHT_POWER && !g->lighting.inspector)
         g->lighting.previewTime += DT;
      return;
   }
   g->now++;
   g->effectTick++;
   g->time += DT;
   if (g->opts.characters)
   {
      if (g->opts.frames && g->now >= (unsigned)g->opts.frames)
         fw_game_exit(game, 0);
      return;
   }
   if (g->ttl)
      g->ttl--;
   if (g->leave)
   {
      close_net(g);
      g->m = (Match){0};
      lobby(g);
      go(g, HOME);
      g->leave = false;
      g->oldphase = 0;
   }
   if (g->menu == OPTIONS)
      g->style = OPTIONS;
   else if (g->style == OPTIONS)
   {
      preferences(g, true);
      g->style = 0;
   }
   receive(g);
   if (g->opts.playtest)
      playtest(g);
   else if (g->opts.continuity)
      continuity_check(g);
   else if (g->opts.coopTest)
      coop_check(g);
   else if (g->opts.autoPlay)
      automatic(g);
   if (g->opts.defense)
      defense_check(g);
   else if (g->opts.test)
      test_tick(g);
   if (g->opts.style == 5 && g->now == 10)
   {
      begin_wave(g);
      g->m.power = 1;
      for (int j = 0; j < 2; j++)
         g->m.enemy[j].pos = v(j ? -4 : 0, .9, -9);
   }
   if (g->opts.style == 26 && g->now == 6)
   {
      begin_wave(g);
      g->m.invulnerable = true;
      g->m.enemy[0] = (Robot){.kind = LASER, .hp = 3, .pos = {-5, .9, -5}};
      g->m.enemy[1] = (Robot){.kind = HEAVY, .hp = 12, .pos = {-.9, 1.35, -2.3}};
      g->m.enemy[2] = (Robot){.kind = BOMB, .hp = 2, .pos = {-3.3, .675, -3.4}};
      g->m.enemy[3] = (Robot){.kind = DRONE, .hp = 3, .pos = {1.6, 2.4, -3.5}};
   }
   if ((g->opts.style == 27 || g->opts.style == 28) && g->now == 6)
   {
      bool outside = g->opts.style == 27;
      fw_entity_teleport(g->reg, g->pawn[0], outside ? v(4, .95, 28) : v(1, .95, 5), &ZERO);
      g->yaw = outside ? -.29f : PI - .31f;
      g->pitch = outside ? .16f : 0;
      if (!outside)
         g->m.power = 1;
   }
   if (g->opts.style == 6 && g->now == 5)
      go(g, SHOP);
   if (g->opts.style == 7 && g->now == 5)
      go(g, OPTIONS);
   if (g->opts.style == 8 && g->now == 5)
      go(g, ROLES);
   if (g->opts.style >= 10 && g->opts.style <= 22 && g->now == 5)
      self(g)->gear[0] = equip(g->opts.style - 9);
   if (g->opts.style == 23 && g->now == 5)
   {
      self(g)->gear[0] = equip(M4);
      self(g)->gear[0].ammo = 5;
      g->local.actions |= RELOAD;
   }
   if (g->opts.style == 24 && g->now > 5)
      g->mouse[3] = g->aiming = true;
   if (g->opts.style == 25 && g->now >= 5)
   {
      if (g->now == 5)
         self(g)->gear[0] = equip(M4);
      g->mouse[1] = true;
   }
   if (g->opts.style == 9 && g->now >= 5 && g->reg)
   {
      if (g->now == 5)
      {
         g->m.player[1].gear[0] = equip(M4);
         fw_entity_teleport(g->reg, g->pawn[1], v(-3.63, .92, -5.68), &ZERO);
         fw_entity_teleport(g->reg, g->pawn[2], v(-.18, .92, -5.26), &ZERO);
      }
      for (int i = 1; i <= 2; i++)
      {
         g->cmd[i].yaw = i == 1 ? PI - .176f : PI + .133f;
         g->cmd[i].move = g->now < 72 ? 1 : g->now < 115 ? -1 : 0;
      }
   }
   Player *local = self(g);
   if (local->seat)
   {
      float heading = g->m.bike.yaw + (local->seat == 2 ? PI : 0);
      g->yaw =
          heading + (g->lastSeat == local->seat ? clamp(remainderf(g->yaw - heading, 2 * PI), -1.4835, 1.4835) : 0);
   }
   g->lastSeat = local->seat;
   control(g);
   if (!g->guest)
      simulate(g);
   int phase = g->m.phase;
   if (g->oldphase != phase)
   {
      if (playing(g) && (!g->oldphase || g->oldphase >= WIN))
      {
         g->yaw = g->pitch = g->ads = 0;
         go(g, GAME);
      }
      if (!phase && g->menu != HOME)
         go(g, ROOM);
      if (phase >= WIN)
         go(g, RESULTS);
      g->oldphase = phase;
   }
   if (!playing(g))
      transmit(g);
   for (int i = 0; i < COUNT(g->fx); i++)
      if (g->fx[i].time > 0)
         g->fx[i].time -= DT;
   float response = handling[held(local)->type].aimRate;
   g->ads += (local->aim - g->ads) * (local->aim ? response : .30f);
   if (local->aim && local->kick > 0)
      g->ads = 1;  // An early trigger during raise must still be sighted.
   visuals_tick(g);
   if (g->audio)
      sound(g);
   if (g->opts.frames && g->now >= (unsigned)g->opts.frames)
      fw_game_exit(game, 0);
}
static fw_physics_t *physics(fw_game_t *game)
{
   App *g = game->state;
   return playing(g) && !g->guest && (!g->lighting.open || g->net) ? g->world : NULL;
}
static void published(fw_game_t *game)
{
   App *g = game->state;
   sync_props(g);
   transmit(g);
}
static void shutdown_game(fw_game_t *game)
{
   App *g = game->state;
   if (g->menu == OPTIONS)
      preferences(g, true);
   close_net(g);
   release_world(g);
   if (g->audio)
      fw_audio_close(g->audio);
}
int main(int argc, char **argv)
{
   if (argc == 3 && !strcmp(argv[1], "--check-assets"))
      return check_assets(argv[2]) ? 0 : 1;
   if (argc == 3 && !strcmp(argv[1], "--check-lighting"))
   {
      if (lighting_check_map(argv[2]))
         return 0;
      fprintf(stderr, "Missing or invalid Grenville map GLB: %s\n", argv[2]);
      return 1;
   }
   Launch o = {.port = 42000, .clients = 1};
   setbuf(stdout, NULL);
   for (int j = 1; j < argc; j++)
   {
      const char *a = argv[j];
      if (!strcmp(a, "--defense"))
         o.test = o.headless = o.defense = true;
      else if (!strcmp(a, "--playtest"))
         o.playtest = o.headless = true;
      else if (!strcmp(a, "--test"))
         o.test = o.headless = true;
      else if (!strcmp(a, "--headless"))
         o.headless = true;
      else if (!strcmp(a, "--threaded"))
         o.threaded = true;
      else if (!strcmp(a, "--characters"))
         o.characters = true;
      else if (!strcmp(a, "--solo"))
         o.solo = true;
      else if (!strcmp(a, "--host"))
         o.host = true;
      else if (!strcmp(a, "--autoplay"))
         o.autoPlay = true;
      else if (!strcmp(a, "--continuity-test"))
         o.autoPlay = o.continuity = true;
      else if (!strcmp(a, "--coop-test"))
         o.autoPlay = o.coopTest = true;
      else if (!strcmp(a, "--local-directory") && j + 1 < argc)
      {
         o.directoryPort = atoi(argv[++j]);
         if (o.directoryPort < 1024 || o.directoryPort > 65535)
            return 2;
      }
      else if (!strcmp(a, "--net-stats"))
         o.netStats = true;
      else if (!strcmp(a, "--relay"))
         o.relay = true;
      else if (!strcmp(a, "--connect") && j + 1 < argc)
         o.connect = argv[++j];
      else if (!strcmp(a, "--join") && j + 1 < argc)
         o.code = argv[++j];
      else if (!strcmp(a, "--cert") && j + 1 < argc)
         o.cert = argv[++j];
      else if (!strcmp(a, "--key") && j + 1 < argc)
         o.key = argv[++j];
      else if (!strcmp(a, "--ca") && j + 1 < argc)
         o.roots = argv[++j];
      else if (!strcmp(a, "--clients") && j + 1 < argc)
         o.clients = clamp(atoi(argv[++j]), 1, 9);
      else if (!strcmp(a, "--port") && j + 1 < argc)
         o.port = atoi(argv[++j]);
      else if (!strcmp(a, "--preview") && j + 1 < argc)
      {
         o.frames = 320;
         o.style = atoi(argv[++j]);
      }
      else if (!strcmp(a, "--ticks") && j + 1 < argc)
         o.frames = atoi(argv[++j]);
      else
      {
         fprintf(stderr, "Unknown or incomplete option %s\n", a);
         return 2;
      }
   }
   if ((o.characters && (o.headless || o.style || o.solo || o.host || o.code || o.connect)) ||
       (o.playtest && (o.test || o.autoPlay || o.style || o.frames || o.solo || o.code || (o.host && !o.cert))) ||
       (o.autoPlay && (!o.headless || (!o.cert && !o.connect && !o.directoryPort))) ||
       (o.directoryPort && (!o.roots || (!o.host && !o.code) || o.connect || o.cert)) || (o.relay && !o.code) ||
       ((o.test || o.style) && (o.host || o.connect || o.code)) || (o.solo && (o.host || o.connect || o.code)) ||
       (o.host && (o.connect || o.code)) || (o.connect && o.code))
   {
      fprintf(
          stderr,
          "Select one launch mode. Automated sessions require headless direct or local directory connections. --relay "
          "requires --join.\n");
      return 2;
   }
   fw_hdr_t hdr = {.tone_mapper = FW_TONE_MAP_ACES, .exposure_ev = 0, .bloom_strength = .15, .bloom_threshold = 1};
   fw_game_config_t config = {
       .title = "Gaz Not Included",
       .ui_artwork = {"assets/supply.r8", 1024, 896},
       .width = 1280,
       .height = 720,
       .resizable = true,
       .instance_capacity = 10000,
       .frame_bytes = 64u << 20,
       .live_session = !o.characters,
       .threaded_physics = o.threaded,
       .fixed_frame = o.test || (o.playtest && !o.host && !o.connect),
       .hdr = &hdr};
   fw_game_module_t module = {
       .state_size = sizeof(App),
       .init = init,
       .event = event,
       .fixed_update = update,
       .physics_tick = physics,
       .physics_completed = published,
       .camera = camera,
       .build_scene = draw,
       .overlay = overlay,
       .editor_tool = o.characters ? character_tool : NULL,
       .editor_tool_label = "Animation",
       .editor_select = o.characters ? select_character : NULL,
       .shutdown = shutdown_game};
   return o.headless ? fw_game_run_headless(&config, &module, &o) : fw_game_run(&config, &module, &o);
}
