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
          "%d %d %f %f %f %f %f %d %f",
          g->palette,
          g->sim->toggle,
          g->sim->sens,
          g->vol,
          g->sfx,
          g->uiVol,
          g->nameSize,
          g->headphones,
          g->ambience);
      if (!fw_game_preferences_write(g->prefs, data))
         message(g, "Could not save settings");
   }
   else
   {
      int palette, toggle, headphones = 0;
      float sens, vol, sfx, ui, names, ambience;
      if (!fw_game_preferences_read(g->prefs, data, sizeof data))
         return;
      int fields = sscanf(data, "%d %d %f %f %f %f %f %d %f",
                          &palette, &toggle, &sens, &vol, &sfx, &ui, &names, &headphones, &ambience);
      if (fields >= 7)
      {
         set_palette(g, palette);
         g->sim->toggle = !!toggle;
         g->headphones = !!headphones;
         g->sim->sens = clamp(sens, .0003, .006);
         g->vol = clamp(vol, 0, 1);
         g->sfx = clamp(sfx, 0, 1);
         g->ambience = fields >= 9 ? clamp(ambience, 0, 1) : g->ambience * g->sfx;
         g->uiVol = clamp(ui, 0, 1);
         g->nameSize = clamp(names, .5, 2);
      }
   }
}
// The host fingerprints the exact map bytes for checkpoint compatibility.
// A different layout requires a new session and new physics, including on F9.
static bool load_lodge(fw_game_t *game, const void *bytes, size_t size)
{
   App *g = game->state;
   if (g->map)
      return false;
   g->game = game;
   g->mapRevision = fw_replay_hash_bytes(UINT64_C(14695981039346656037), bytes, size);
   return lodge_load(g, bytes, size);
}
static bool init(fw_game_t *game)
{
   App *g = game->state;
   g->game = game;
   g->opts = *(const Launch *)game->launch;
   if (!replay_init(g) || !grid_bind(g) || !load_survivor_rig(g))
      return false;
   if (!g->opts.headless && !g->opts.characters && g->lighting.source[0])
      fw_game_editor_scene(game, NULL, 0, g->lighting.source);
   g->sim->local = (Cmd){.waves = 5, .role = SUPPORT};
   g->sim->sens = .0024;
   g->vol = .7;
   g->ambience = .4f;
   g->sim->hover = -1;
   g->sfx = g->uiVol = g->nameSize = 1;
   set_palette(g, 0);
   preferences(g, false);
   g->liveSens = g->sim->sens;
   g->liveToggle = g->sim->toggle;
   char lighting_path[1024] = {0};
   if (!g->opts.headless)
      fw_game_preferences_path("Grenville", "GazNotIncluded", "lighting.txt", lighting_path, sizeof lighting_path);
   lighting_init(&g->lighting, lighting_path);
   if (!fw_particles_create(game->level, (fw_particle_limits_t){24576, 4096}, &g->sim->effectTick) ||
       !fw_decals_create(game->level, 768, &g->sim->effectTick))
      return false;
   if (!g->opts.headless && !media(g))
      return false;
   lobby(g);
   if (g->opts.review)
      return review_file(g);
   if (g->opts.hostViewer)
      return recording_begin(g);
   // Fieldwork budgets the recording stream against the initial world.
   // Prime physics and navigation before the first checkpoint on hosts
   // and in the smaller solo recorder so a writer can pin another image.
   if ((g->opts.host && g->opts.managed) || fw_game_rewind_info(game).capacity)
   {
      build_lodge(g, MAXP);
      if (!reset_world(g))
         return false;
      lobby(g);
   }
   if (g->opts.host || g->opts.code || g->opts.connect)
   {
      if (!network(g))
         return false;
      go(g, ROOM);
   }
   if (g->opts.joinMenu)
      go(g, JOIN);
   if (g->opts.solo || g->opts.style == 2)
      go(g, ROOM);
   if (g->opts.style == 3 || g->opts.style >= 5 || g->opts.solo)
      g->sim->local.actions = GO;
   if (g->opts.style == 4)
      go(g, WARDROBE);
   if (g->opts.style == 9)
      for (int i = 1; i <= 2; i++)
      {
         g->sim->m.player[i] = (Player){.in = 1, .joined = 1};
         g->sim->cmd[i] = (Cmd){.role = SUPPORT, .avatar = i == 1 ? 2 : 0, .yaw = PI, .actions = READY};
      }
   if (g->opts.style == 5)
   {
      g->sim->local.role = ENGINEER;
      g->sim->local.actions |= FREE;
   }
   return recording_begin(g);
}
// Integration harness uses the same command stream, admission and match code as a live room.
static void automatic(App *g)
{
   Match *m = &g->sim->m;
   int want = g->opts.clients + 1;
   if (g->sim->now > 1200)
   {
      fprintf(stderr, "Timed out in phase %d, roster %d\n", m->phase, m->count);
      fw_game_exit(g->game, 3);
      return;
   }
   if (g->guest)
   {
      if (g->connected && g->sim->me && !m->phase && !self(g)->ready && g->sim->now % 30 == 0)
         g->sim->local.actions |= READY;
      if (playing(g))
      {
         if (!self(g)->shots && m->ticks < 20)
            fw_game_tap(g->game, FIRE_GUN);
         fw_game_set_button(g->game, MOVE_AHEAD, m->ticks < 40);
      }
      if (m->phase == WIN)
      {
         bool ok = m->count == want && self(g)->shots == 1 && g->sim->lodge.doors == (want > 6 ? 4 : want > 3 ? 3 : 2);
         printf(
             "Guest %d received results for %d players, shots %d, doors %d\n",
             g->sim->me,
             m->count,
             self(g)->shots,
             g->sim->lodge.doors);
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
         g->sim->local.waves = 1;
         g->sim->local.actions |= GO;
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
         g->testStart = g->sim->now;
      if (g->testStart && g->sim->now > g->testStart + 60)
      {
         printf("Host verified %d players, authoritative guest motion and fire, wave and victory\n", m->count);
         fw_game_exit(g->game, m->count != want);
      }
   }
}
static void update(fw_game_t *game, bool paused)
{
   App *g = game->state;
   recording_tick(g);
   if (g->opts.hostViewer && fw_game_replay_info(game).state != FW_REPLAY_PLAYING)
   {
      if (g->wind || g->bed)
         stop_scene_sound(g);
      if (g->ttl)
         --g->ttl;
      return;
   }
   if (paused)
      return;
   resume_controls(g);
   g->sim->now++;
   g->sim->effectTick++;
   g->sim->time += DT;
   if (g->opts.characters)
   {
      if (g->opts.frames && g->sim->now >= (unsigned)g->opts.frames)
         fw_game_exit(game, 0);
      return;
   }
   if (g->ttl)
      g->ttl--;
   if (g->sim->leave)
   {
      close_net(g);
      g->sim->m = (Match){0};
      lobby(g);
      go(g, HOME);
      g->sim->leave = false;
      g->sim->oldphase = 0;
   }
   if (g->sim->menu == OPTIONS)
      g->sim->style = OPTIONS;
   else if (g->sim->style == OPTIONS)
   {
      if (!g->watching)
         preferences(g, true);
      g->sim->style = 0;
   }
   g->teleports = 0;
   receive(g);
   if (fw_game_quitting(game))
      return;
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
   if (g->opts.style == 5 && g->sim->now == 10)
   {
      begin_wave(g);
      grid_set_stage(g, POWER_BREAKER);
      for (int j = 0; j < 2; j++)
         g->sim->m.enemy[j].pos = v(j ? -4 : 0, .9, -9);
   }
   if (g->opts.style == 26 && g->sim->now == 6)
   {
      begin_wave(g);
      g->sim->m.invulnerable = true;
      g->sim->m.enemy[0] = (Robot){.kind = LASER, .hp = 3, .pos = {-5, .9, -5}};
      g->sim->m.enemy[1] = (Robot){.kind = HEAVY, .hp = 12, .pos = {-.9, 1.35, -2.3}};
      g->sim->m.enemy[2] = (Robot){.kind = BOMB, .hp = 2, .pos = {-3.3, .675, -3.4}};
      g->sim->m.enemy[3] = (Robot){.kind = DRONE, .hp = 3, .pos = {1.6, 2.4, -3.5}};
   }
   if ((g->opts.style == 27 || g->opts.style == 28) && g->sim->now == 6)
   {
      bool outside = g->opts.style == 27;
      fw_entity_teleport(g->reg, g->sim->pawn[0], outside ? v(4, .95, 28) : v(1, .95, 5), &ZERO);
      g->sim->yaw = outside ? -.29f : PI - .31f;
      g->sim->pitch = outside ? .16f : 0;
      if (!outside)
         grid_set_stage(g, POWER_BREAKER);
   }
   if (g->opts.style == 6 && g->sim->now == 5)
      go(g, SHOP);
   if (g->opts.style == 7 && g->sim->now == 5)
      go(g, OPTIONS);
   if (g->opts.style == 8 && g->sim->now == 5)
      go(g, ROLES);
   if (g->opts.style >= 10 && g->opts.style <= 22 && g->sim->now == 5)
      self(g)->gear[0] = equip(g->opts.style - 9);
   if (g->opts.style == 23 && g->sim->now == 5)
   {
      self(g)->gear[0] = equip(M4);
      self(g)->gear[0].ammo = 5;
      fw_game_tap(game, RELOAD_GUN);
   }
   if (g->opts.style == 24 && g->sim->now > 5)
      fw_game_press(game, AIM_GUN);
   if (g->opts.style == 25 && g->sim->now >= 5)
   {
      if (g->sim->now == 5)
         self(g)->gear[0] = equip(M4);
      fw_game_press(game, FIRE_GUN);
   }
   if (g->opts.style == 9 && g->sim->now >= 5 && g->reg)
   {
      if (g->sim->now == 5)
      {
         g->sim->m.player[1].gear[0] = equip(M4);
         fw_entity_teleport(g->reg, g->sim->pawn[1], v(-3.63, .92, -5.68), &ZERO);
         fw_entity_teleport(g->reg, g->sim->pawn[2], v(-.18, .92, -5.26), &ZERO);
      }
      for (int i = 1; i <= 2; i++)
      {
         g->sim->cmd[i].yaw = i == 1 ? PI - .176f : PI + .133f;
         g->sim->cmd[i].move = g->sim->now < 72 ? 1 : g->sim->now < 115 ? -1 : 0;
      }
   }
   Player *local = self(g);
   if (local->seat)
   {
      float heading = g->sim->m.bike.yaw + (local->seat == 2 ? PI : 0);
      g->sim->yaw =
          heading + (g->sim->lastSeat == local->seat ? clamp(remainderf(g->sim->yaw - heading, 2 * PI), -1.4835, 1.4835) : 0);
   }
   g->sim->lastSeat = local->seat;
   control(g);
   if (!g->guest)
      simulate(g);
   if (!g->guest && g->sim->group.value)
      sync_actors(g);
   int phase = g->sim->m.phase;
   if (g->sim->oldphase != phase)
   {
      if (playing(g) && (!g->sim->oldphase || g->sim->oldphase >= WIN))
      {
         g->sim->yaw = g->sim->pitch = g->sim->ads = 0;
         go(g, GAME);
      }
      if (!phase && g->sim->menu != HOME)
         go(g, ROOM);
      if (phase >= WIN)
      {
         // Clear live impacts at a deterministic boundary, including
         // during private replay, before the viewer can seek backwards.
         fw_decals_clear(game->level);
         fw_particles_clear(game->level);
         go(g, RESULTS);
      }
      int id = phase_sound(phase);
      if (id >= 0)
      {
         record_sound(g, id, ZERO);
         if (!g->reviewAudio.active)
            local_sound(g, id);
      }
      g->sim->oldphase = phase;
   }
   if (!playing(g))
      transmit(g);
   for (int i = 0; i < COUNT(g->sim->fx); i++)
      if (g->sim->fx[i].time > 0)
         g->sim->fx[i].time -= DT;
   float response = handling[held(local)->type].aimRate;
   g->sim->ads += (local->aim - g->sim->ads) * (local->aim ? response : .30f);
   if (local->aim && local->kick > 0)
      g->sim->ads = 1;  // An early trigger during raise must still be sighted.
   tick_falls(g);
   visuals_tick(g);
   // A headless host records footsteps for clients without opening a device.
   if (playing(g))
      movement_sound(g, g);
   if (g->audio && !g->scrubbing && !g->reviewAudio.active && !fw_game_match_view(game).active)
      sound(g);
   if (g->opts.frames && g->sim->now >= (unsigned)g->opts.frames)
      fw_game_exit(game, 0);
}
static fw_physics_t *physics(fw_game_t *game)
{
   App *g = game->state;
   return (!g->opts.hostViewer || fw_game_replay_info(game).state == FW_REPLAY_PLAYING) &&
          playing(g) && !g->guest ? g->sim->world : NULL;
}
static void published(fw_game_t *game)
{
   App *g = game->state;
   sync_props(g);
   sync_survivors(g);
   transmit(g);
}
static void presented(fw_game_t *game, fw_frame_info_t info)
{
   App *g = game->state;
   if (g->audio)
   {
      fw_match_view_t view = fw_game_match_view(game);
      if (!view.active || !view.frame || view.quality != FW_MATCH_EXACT_FRAME)
         review_audio(g, &view);
   }
   replay_presented(game, info);
   if (g->opts.hostViewer)
      host_playback_status(g);
   if (info.draws && g->charactersReady < CHARACTER_COUNT && !load_characters(g, false))
      fw_game_exit(game, 1);
}
static void shutdown_game(fw_game_t *game)
{
   App *g = game->state;
   if (!g->sim)
      return;
   if (g->sim->menu == OPTIONS && !g->watching)
      preferences(g, true);
   if (g->matchScene)
      clear_falls(g->matchScene);
   if (g->matchScene && g->matchScene->reg)
      fw_entity_registry_close(g->matchScene->reg);
   close_studio(g);
   close_net(g);
   release_world(g);
   if (g->audio)
      fw_audio_close(g->audio);
}
typedef struct
{
   fw_game_config_t config;
   fw_game_module_t module;
   Launch launch;
} Session;

// A Fieldwork session is either live or local for its entire lifetime.
// Change hosts at the menu boundary while retaining the same window and GPU.
static int play(fw_game_display_t *display, void *context)
{
   Session *session = context;
   Launch *o = &session->launch;
   fw_game_config_t *config = &session->config;
   const char *base = o->base;
   for (;;)
   {
      int result = 2;
      if (recording_config(o, config))
      {
         result = fw_game_run_on_display(display, config, &session->module, o);
         gren_recording_close(o);
      }
      if (result < OPEN_HOST || result > OPEN_HOME)
         return result;
      *o = (Launch){.port = 42000, .clients = 1, .threaded = o->threaded, .host = result == OPEN_HOST,
                    .joinMenu = result == OPEN_JOIN, .netStats = o->netStats, .noHistory = o->noHistory,
                    .base = base};
   }
}

int main(int argc, char **argv)
{
   if (argc == 3 && (!strcmp(argv[1], "--check-assets") || !strcmp(argv[1], "--check-import")))
      return check_assets(argv[2], !strcmp(argv[1], "--check-assets")) ? 0 : 1;
   if (argc == 3 && !strcmp(argv[1], "--check-lighting"))
   {
      if (lighting_check_map(argv[2]))
         return 0;
      fprintf(stderr, "Missing or invalid Grenville map GLB: %s\n", argv[2]);
      return 1;
   }
   Launch o = {.port = 42000, .clients = 1};
   bool legacyMatchFlag = false;
   setbuf(stdout, NULL);
   for (int j = 1; j < argc; j++)
   {
      const char *a = argv[j];
      if (!strcmp(a, "--host-replay") && j + 1 < argc)
      {
         o.hostViewer = true;
         o.playback = argv[++j];
      }
      else if (!strcmp(a, "--host-crash"))
         o.hostViewer = o.recover = true;
      else if (!strcmp(a, "--review") && j + 1 < argc)
         o.review = argv[++j];
      else if (!strcmp(a, "--history-base") && j + 1 < argc)
         o.base = argv[++j];
      else if (!strcmp(a, "--loopback"))
         o.loopback = true;
      else if (!strcmp(a, "--no-history"))
         o.noHistory = true;
      else if (!strcmp(a, "--record"))
         o.record = true;
      else if (!strcmp(a, "--rewind"))
         o.rewind = true;
      else if (!strcmp(a, "--share-matches") || !strcmp(a, "--record-matches"))
         legacyMatchFlag = true;  // Older host launch commands remain valid.
      else if (!strcmp(a, "--defense"))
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
      else if (!strcmp(a, "--interaction-test"))
         o.autoPlay = o.coopTest = o.interactions = true;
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
   if (((o.hostViewer || o.review) && (o.host || o.connect || o.code || o.solo || o.characters || o.style ||
                                      o.test || o.playtest || o.autoPlay || o.record ||
                                      (o.hostViewer && o.review) || (o.playback && o.recover))) ||
       (o.rewind && (o.host || o.connect || o.code || o.review || o.hostViewer || o.test || o.autoPlay ||
                     o.playtest || o.style || o.characters)) ||
       (o.record && (o.connect || o.code || o.characters || o.style || o.test || o.autoPlay || o.playtest)) ||
       (o.loopback && (!o.host || !o.cert)) || (legacyMatchFlag && !o.host) ||
       (o.characters && (o.headless || o.style || o.solo || o.host || o.code || o.connect)) ||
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
   static const fw_shader_request_t shaders[] = {{"ground_mist.frag", FW_SHADER_VOLUME}, {0}};
   static const char *const parts[] = {"assets/grenville.glb", "assets/equipment.glb", "assets/sights.glb", NULL};
   static const char *const images[] = {"assets/impacts.png", "assets/winter.png", NULL};
   fw_game_config_t config = {
       .preload = {.parts = parts, .images = images, .shaders = shaders,
                   .pipelines = FW_PIPELINE_SCENE | FW_PIPELINE_SKY | FW_PIPELINE_PARTS | FW_PIPELINE_SKINNED |
                                FW_PIPELINE_TONEMAP | FW_PIPELINE_BLOOM_DOWN | FW_PIPELINE_BLOOM_UP |
                                FW_PIPELINE_PARTICLES | FW_PIPELINE_DECALS | FW_PIPELINE_DECAL_LIGHT |
                                FW_PIPELINE_LOCAL_SHADOWS | FW_PIPELINE_VOLUME_UNIFORM | FW_PIPELINE_VOLUME_PLUME |
                                FW_PIPELINE_VOLUME_SHAFT | FW_PIPELINE_VOLUME_UPSAMPLE},
       .title = "Gaz Not Included",
       .ui_artwork = {"assets/supply.r8", 1024, 896},
       .width = 1280,
       .height = 720,
       .resizable = true,
       .instance_capacity = 10000,
       .frame_bytes = 64u << 20,
       .live_session = o.host || o.code || o.connect,
       .input.organization = "Grenville",
       .entity_capacity = ENTITY_CAPACITY,
       .group_capacity = 1,
       .gameplay_file = lodge_file(),
       .threaded_physics = o.threaded,
       .fixed_frame = (o.headless && (o.hostViewer || o.review)) || o.test || (o.playtest && !o.host && !o.connect),
       .hdr = &hdr};
   fw_game_module_t module = {
       .state_size = sizeof(App),
       .init = init,
       .load_data = load_lodge,
       .components = lodge_catalog(),
       .interactions = {actions, COUNT(actions)},
       .contact = interaction_contact,
       .editor_validate_source = lighting_check_map,
       .checkpoint_saving = replay_capture,
       .checkpoint_restored = replay_restored,
       .rewind_branched = rewind_branch,
       .timeline = &lodge_timeline,
       .replay_hash = replay_digest,
       .match_frame = gren_match_sample,
       .match_render = match_render(),
       .match_resume = match_resume,
       .external_event = replay_menu_event,
       .presented = presented,
       .event = event,
       .fixed_update = update,
       .physics_tick = physics,
       .physics_completed = published,
       .camera = camera,
       .build_scene = draw,
       .overlay = overlay,
       .editor_panel = o.characters ? NULL : lighting_panel,
       .editor_tool = o.characters ? character_tool : NULL,
       .editor_tool_label = "Animation",
       .editor_tool_dirty = o.characters ? character_dirty : NULL,
       .editor_select = o.characters ? select_character : NULL,
       .shutdown = shutdown_game};
   if (o.headless)
   {
      if (!recording_config(&o, &config))
         return 2;
      int result = fw_game_run_headless(&config, &module, &o);
      gren_recording_close(&o);
      return result;
   }
   Session session = {config, module, o};
   return fw_game_with_display(&config, play, &session);
}
