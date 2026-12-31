#include "grenville.h"
#include <fieldwork/features.h>
#include <fieldwork/paths.h>
#include <SDL3/SDL_error.h>
#if FW_HAS_COLLABORATION
#include <fieldwork/collaboration.h>
#include <SDL3/SDL_iostream.h>
#endif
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
          g->input.toggle,
          g->input.sens,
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
         g->input.toggle = !!toggle;
         g->headphones = !!headphones;
         g->input.sens = clamp(sens, .0003, .006);
         g->vol = clamp(vol, 0, 1);
         g->sfx = clamp(sfx, 0, 1);
         g->ambience = fields >= 9 ? clamp(ambience, 0, 1) : g->ambience * g->sfx;
         g->uiVol = clamp(ui, 0, 1);
         g->nameSize = clamp(names, .5, 2);
      }
   }
}
// Only development builds with an editable source can restart a private
// draft. Packaged gameplay and ordinary room clients retain their loaders.
static bool local_map(const Launch *o)
{
   return !o->shared && !o->host && !o->code && !o->connect && !o->joinMenu && !o->characters &&
          !o->headless && !o->review && !strncmp(lodge_file(), "map-source/", 11);
}

static bool init(fw_game_t *game)
{
   App *g = game->state;
   g->game = game;
   if (!fw_asset_pack_wait())
   {
      fprintf(stderr, "%s\n", SDL_GetError());
      return false;
   }
   g->opts = *(const Launch *)game->launch;
   g->input.chosen = g->opts.selected;
#if FW_HAS_COLLABORATION
   if (g->opts.editor && !fw_game_host_editor(game, lodge_file()))
      return false;
   if (g->opts.shared || g->opts.joinMenu || g->opts.code || g->opts.connect)
      fw_game_set_editor_maintenance(game, maintain_session);
#endif
   bool local = local_map(&g->opts);
   if (g->opts.shared || local)
   {
      if (local && !fw_game_asset_path(lodge_file(), g->lighting.source, sizeof g->lighting.source))
         return false;
      if (!fw_game_load_map(game, local ? g->lighting.source : lodge_file()))
         return false;
   }
#if FW_HAS_COLLABORATION
   else if (!g->map)
   {
      // A joining client can replace the local lodge with a server draft.
      // Keep the provisional map out of the permanent gameplay fingerprint.
      char path[4096];
      size_t size = 0;
      if (!fw_game_asset_path(lodge_file(), path, sizeof path))
         return false;
      void *bytes = SDL_LoadFile(path, &size);
      bool ok = bytes && load_lodge(game, bytes, size);
      SDL_free(bytes);
      if (!ok)
         return false;
   }
#endif
   if (!local && !g->opts.shared && !init_level(g, game->level, game->entities))
      return false;
   if (!load_survivor_rig(g))
      return false;
   if (!local && !g->opts.shared && !g->opts.headless && !g->opts.characters && g->lighting.source[0])
      fw_game_editor_scene(game, NULL, 0, g->lighting.source);
   g->input.local = (Cmd){.waves = 5, .role = SUPPORT};
   g->input.sens = .0024;
   g->vol = .7;
   g->ambience = .4f;
   g->input.hover = -1;
   g->sfx = g->uiVol = g->nameSize = 1;
   set_palette(g, 0);
   preferences(g, false);
   g->liveSens = g->input.sens;
   g->liveToggle = g->input.toggle;
   char lighting_path[1024] = {0};
   if (!g->opts.shared && !g->opts.headless)
      fw_game_preferences_path("Grenville", "GazNotIncluded", "lighting.txt", lighting_path, sizeof lighting_path);
   lighting_init(&g->lighting, lighting_path);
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
   if (g->opts.promptName || g->opts.joinMenu)
   {
      name_entry(g, false);
      return true;
   }
   if (g->opts.host || g->opts.code || g->opts.connect)
   {
      if (!network(g))
         return false;
      go(g, ROOM);
   }
   if (g->opts.solo)
      save_player_name(g);
   if (g->opts.solo || g->opts.style == 2)
      go(g, ROOM);
   if (g->opts.style == 3 || g->opts.style >= 5 || g->opts.solo)
      g->input.local.actions = GO;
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
      g->input.local.role = ENGINEER;
      g->input.local.actions |= FREE;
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
      if (g->connected && g->input.me && !m->phase && !self(g)->ready && g->sim->now % 30 == 0)
         g->input.local.actions |= READY;
      if (playing(g))
      {
         if (!self(g)->shots && m->ticks < 20)
            fw_game_tap(g->game, FIRE_GUN);
         fw_game_set_button(g->game, MOVE_AHEAD, m->ticks < 40);
      }
      if (m->phase == WIN)
      {
         bool ok = m->count == want && self(g)->shots == 1 && g->level->lodge.doors == (want > 6 ? 4 : want > 3 ? 3 : 2);
         printf(
             "Guest %d received results for %d players, shots %d, doors %d\n",
             g->input.me,
             m->count,
             self(g)->shots,
             g->level->lodge.doors);
         fw_game_exit(g->game, ok ? 0 : 4);
      }
   }
   else
   {
      if (!m->phase && crew_lobby(g, false).ready == (unsigned)g->opts.clients)
      {
         g->input.local.waves = 1;
         g->input.local.actions |= GO;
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
static void advance_round(App *g)
{
   fw_game_t *game = g->game;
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
          heading + (g->input.lastSeat == local->seat ? clamp(remainderf(g->sim->yaw - heading, 2 * PI), -1.4835, 1.4835) : 0);
   }
   g->input.lastSeat = local->seat;
   control(g);
   if (!g->guest)
      simulate(g);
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
   if (g->input.leave)
   {
      if (g->opts.shared && g->guest)
      {
         fw_game_exit(game, OPEN_HOME);
         return;
      }
      close_net(g);
      g->input.chosen = (fw_name_t){0};
      g->nameSaved = false;
      g->sim->m = (Match){0};
      lobby(g);
      go(g, HOME);
      g->input.leave = false;
      g->sim->oldphase = 0;
   }
   if (g->input.menu == OPTIONS)
      g->input.style = OPTIONS;
   else if (g->input.style == OPTIONS)
   {
      if (!g->watching)
         preferences(g, true);
      g->input.style = 0;
   }
   g->sim->teleports = 0;
   receive(g);
   // The local integration harness compares the exact roster at each change,
   // including the ID retained across a reconnect. Never log names in play.
   if ((g->opts.coopTest || g->opts.continuity || g->opts.interactions) &&
       (g->testedRun != g->sim->m.run ||
        memcmp(&g->testedRoster, &g->input.players.roster, sizeof g->testedRoster)))
   {
      g->testedRoster = g->input.players.roster;
      g->testedRun = g->sim->m.run;
      for (unsigned i = 0; i < MAXP; ++i)
      {
         const fw_player_t *p = fw_player_at(&g->testedRoster, i);
         if (p)
            printf("Test roster %u %u %u %s\n", g->testedRun, i, p->id, fw_name_text(&p->name));
      }
   }
   if (fw_game_quitting(game))
      return;
   if (!loading(g))
      advance_round(g);
   else if (!g->guest)
      advance_loading(g);
   if (loading(g))
   {
      transmit(g);
      if (g->opts.frames && g->sim->now >= (unsigned)g->opts.frames)
         fw_game_exit(game, 0);
      return;
   }
   if (!g->guest && g->sim->group.value)
      sync_actors(g);
   int phase = g->sim->m.phase;
   if (g->sim->oldphase != phase)
   {
      if (playing(g) && (!g->sim->oldphase || g->sim->oldphase >= WIN))
      {
         g->sim->yaw = g->sim->pitch = camera_motion(g)->ads = 0;
         go(g, GAME);
      }
      if (!phase && g->input.menu != HOME)
         go(g, ROOM);
      // The recorder samples the final tick after this update. Keep its
      // impacts alive through results and reset them with the round.
      if (phase >= WIN)
         go(g, RESULTS);
      int id = phase_sound(phase);
      if (id >= 0)
      {
         if (!record_sound(g, id, ZERO) && !g->reviewAudio.active)
            local_sound(g, id);
      }
      g->sim->oldphase = phase;
   }
   if (!playing(g))
      transmit(g);
   publish_roster(g);
   age_effects(g->sim);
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
          playing(g) && !g->guest ? g->level->world : NULL;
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
   fw_text_edit_clear(&g->nameDraft);
   if (!g->sim)
      return;
   if (g->input.menu == OPTIONS && !g->watching)
      preferences(g, true);
   if (g->matchScene)
      clear_falls(g->matchScene);
   if (g->matchScene && g->matchScene->reg)
      fw_entity_registry_close(g->matchScene->reg);
   close_studio(g);
   if (g->matchScene && g->matchScene->reviewLevel)
      fw_alloc_release(g->matchScene->reviewLevel);
   close_net(g);
   release_world(g);
   if (g->audio && g->audio != fw_game_effect_audio(game))
      fw_audio_close(g->audio);
   g->sim = NULL;
}
typedef struct
{
   fw_game_config_t config;
   fw_game_module_t module;
   Launch launch;
} Session;

// A guest might be invited into the room editor after startup. The map
// callbacks must already be registered when the invitation arrives.
static void configure_lodge(Session *session)
{
   Launch *o = &session->launch;
   bool maps = local_map(o) || o->shared || (FW_HAS_COLLABORATION && (o->joinMenu || o->code || o->connect));
   session->config.gameplay_file = maps ? NULL : lodge_file();
   session->module.maps = maps ? &lodge_maps : NULL;
   session->module.manual_map_entities = maps;
}

// A Fieldwork session is either live or local for its entire lifetime.
// Change hosts at the menu boundary while retaining the same window and GPU.
static int play(fw_game_display_t *display, void *context)
{
   Session *session = context;
   Launch *o = &session->launch;
   fw_game_config_t *config = &session->config;
   const char *base = o->base;
   fw_name_t pending = {0};
   for (;;)
   {
      o->pendingName = &pending;
      int result = 2;
      if (recording_config(o, config))
      {
         result = fw_game_run_on_display(display, config, &session->module, o);
         gren_recording_close(o);
      }
      if (result == OPEN_NAMED && (o->solo || pending.utf8[0]))
      {
         o->selected = pending;
         o->rawName = NULL;
         o->promptName = false;
         continue;
      }
      if (o->shared && result >= OPEN_HOST && result <= OPEN_HOME)
         return 0;
      if (result < OPEN_HOST || result > OPEN_HOME)
         return result;
      Launch next = launch_defaults();
      next.threaded = o->threaded;
      next.host = result == OPEN_HOST;
      next.promptName = next.host;
      if (result != OPEN_HOME && !o->host && !o->connect && !o->code)
         next.rawName = o->rawName;
      next.joinMenu = result == OPEN_JOIN;
      next.netStats = o->netStats;
      next.noHistory = o->noHistory;
      next.base = base;
      *o = next;
      configure_lodge(session);
   }
}

int main(int argc, char **argv)
{
   if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")))
   {
      launch_help();
      return 0;
   }
   if (argc == 3 && (!strcmp(argv[1], "--check-assets") || !strcmp(argv[1], "--check-import")))
      return check_assets(argv[2], !strcmp(argv[1], "--check-assets")) ? 0 : 1;
   if (argc == 3 && !strcmp(argv[1], "--check-lighting"))
   {
      if (lighting_check_map(argv[2]))
         return 0;
      fprintf(stderr, "Missing or invalid Grenville map GLB: %s\n", argv[2]);
      return 1;
   }
   setbuf(stdout, NULL);
   Launch o;
   if (!parse_launch(&o, argc, argv))
   {
      fprintf(stderr, "Run grenville --help for launch options.\n");
      return 2;
   }

   bool configured = getenv("FW_SHARED_F12") || getenv("FW_F12_SERVER");
   if (o.editor && configured)
   {
      fprintf(stderr, "--editor cannot be combined with FW_SHARED_F12 or FW_F12_SERVER.\n");
      return 2;
   }
   o.shared = o.editor || configured;
   if (o.shared)
      o.threaded = true;
   if (o.shared && (!FW_HAS_COLLABORATION || o.characters || o.review || o.hostViewer || o.rewind || o.record))
   {
      fprintf(stderr, "Shared F12 requires a collaboration build and a playable session without recording or rewind.\n");
      return 2;
   }
   fw_hdr_t hdr = {.tone_mapper = FW_TONE_MAP_ACES, .exposure_ev = 0, .bloom_strength = .15, .bloom_threshold = 1, .pbr = true};
   static const fw_shader_request_t shaders[] = {{"ground_mist.frag", FW_SHADER_VOLUME}, {0}};
   static const char *const parts[] = {"assets/grenville.glb", "assets/equipment.glb", "assets/sights.glb",
                                       "assets/IMN1.glb", "assets/desert_eagle.glb", NULL};
   static const char *const images[] = {"assets/impacts.png", "assets/winter.png", NULL};
   fw_game_config_t config = {
       .preload = {.parts = parts, .images = images, .shaders = shaders,
                   .pipelines = FW_PIPELINE_SCENE | FW_PIPELINE_SKY | FW_PIPELINE_PARTS | FW_PIPELINE_SKINNED |
                                FW_PIPELINE_TONEMAP | FW_PIPELINE_BLOOM_DOWN | FW_PIPELINE_BLOOM_UP |
                                FW_PIPELINE_PARTICLES | FW_PIPELINE_DECALS | FW_PIPELINE_DECAL_LIGHT |
                                FW_PIPELINE_LOCAL_SHADOWS | FW_PIPELINE_VOLUME_UNIFORM | FW_PIPELINE_VOLUME_PLUME |
                                FW_PIPELINE_VOLUME_SHAFT | FW_PIPELINE_VOLUME_UPSAMPLE | FW_PIPELINE_GTAO |
                                FW_PIPELINE_PROBE_SCENE | FW_PIPELINE_PROBE_MAP | FW_PIPELINE_PROBE_PARTS |
                                FW_PIPELINE_PROBE_SKINNED | FW_PIPELINE_PROBE_FILTER},
       .title = o.shared ? "Grenville - Shared Playtest" : "Gaz Not Included",
       .ui_artwork = {"assets/supply.r8", 1024, 896},
       .player_names = true,
       .width = 1280,
       .height = 720,
       .resizable = true,
       .instance_capacity = 10000,
       .frame_bytes = 64u << 20,
       .live_session = o.host || o.code || o.connect,
       .input.organization = "Grenville",
       .entity_capacity = ENTITY_CAPACITY,
       .group_capacity = 1,
       .threaded_physics = o.threaded,
       .fixed_frame = (o.headless && (o.hostViewer || o.review)) || o.test || (o.playtest && !o.host && !o.connect),
       .hdr = &hdr};
   fw_game_module_t module = {
       .state_size = sizeof(App),
       .replay_input_offset = offsetof(App, input),
       .replay_input_bytes = sizeof(InputAdapter),
       .init = init,
       .load_data = o.shared ? NULL : load_lodge,
       .components = lodge_catalog(),
       .editor_groups = "Surfaces",
       .interactions = {actions, COUNT(actions)},
       .contact = interaction_contact,
       .editor_validate_source = lighting_check_map,
       .checkpoint_saving = replay_capture,
       .checkpoint_restored = replay_restored,
       .rewind_branched = rewind_branch,
       .timeline = &lodge_timeline,
       .replay_hash = private_replay_digest,
       .match_frame = gren_match_sample,
       .network_sample = gren_network_sample,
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
       .editor_build_map = o.characters ? NULL : draw_map,
       .editor_decode_map = o.characters ? NULL : decode_map_preview,
       .overlay = overlay,
       .editor_panel = o.characters || o.shared ? NULL : lighting_panel,
       .editor_tool = o.characters ? character_tool : NULL,
       .editor_tool_label = "Animation",
       .editor_tool_dirty = o.characters ? character_dirty : NULL,
       .editor_select = o.characters ? select_character : NULL,
       .shutdown = shutdown_game};
   configure_audio(&config);
   Session session = {config, module, o};
   configure_lodge(&session);
   if (!fw_asset_pack_start("grenville"))
   {
      fprintf(stderr, "%s\n", SDL_GetError());
      return 2;
   }
   int result = 2;
   if (!o.headless)
      result = fw_game_with_display(&session.config, play, &session);
   else if (recording_config(&session.launch, &session.config))
   {
      result = fw_game_run_headless(&session.config, &session.module, &session.launch);
      gren_recording_close(&session.launch);
   }
   fw_asset_pack_stop();
   return result;
}
