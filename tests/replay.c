#include <SDL3/SDL.h>
#include "poses.h"
#include "fieldwork_world.h"
// Exercise the actual console parser, worker physics, world restoration and
// fatal signal handler in a disposable offscreen process.
#include <fieldwork/replay_contract.h>
#include <signal.h>

#define REQUIRE(c)                                                   \
   do                                                                \
   {                                                                 \
      if (!(c))                                                      \
      {                                                              \
         fprintf(stderr, "Replay test line %d: %s\n", __LINE__, #c); \
         exit(1);                                                    \
      }                                                              \
   } while (0)

static const char *mode;
static int frame, transitions;
static bool failRoom;

fw_net_stats_t test_net_stats(const fw_net_t *session)
{
   fw_net_stats_t stats = fw_net_session_stats(session);
   if (failRoom)
      return (fw_net_stats_t){.state = FW_NET_FAILED, .reason = "Test room closed"};
   return stats;
}

static void (*update_game)(fw_game_t *, bool);
static void (*present_game)(fw_game_t *, fw_frame_info_t);
static void (*publish_game)(fw_game_t *);
static V robotAtBlast, chairAtBlast;
static unsigned blastTick;

// The worker can still be solving at presentation. Compare against the
// published positions copied into the same tick of the rewind history.
static void capture_blast(fw_game_t *game)
{
   publish_game(game);
   App *g = game->state;
   Simulation *s = g->sim;
   if (s->impacts[0].kind == FALL_BLAST && s->m.ticks == s->impacts[0].tick + 1)
   {
      blastTick = s->m.ticks;
      REQUIRE(!s->m.enemy[0].hp && fw_ragdoll_center(g->fallen.scene, g->fallen.id[0], &robotAtBlast));
      chairAtBlast = s->m.prop[1].pos;
      REQUIRE(robotAtBlast.x > -1 && chairAtBlast.x < -2.5f);
   }
}

static void verify_grid(App *g, bool powered)
{
   const PowerGrid *grid = &g->sim->grid;
   fw_placement_id_t lodge = {1};
   REQUIRE(grid->powered == powered);
   REQUIRE(fw_entity_find_authored(g->reg, lodge, g->lighting.rig.skyId).value == grid->sky.value);
   fw_environment_values_t sky;
   REQUIRE(fw_environment_get(g->reg, grid->sky, &sky));
   REQUIRE(sky.effective.ambient.x == (powered ? .132f : .018f) * g->lighting.map.ambient[powered]);
   for (int i = 0; i < LAMP_COUNT; ++i)
   {
      Id id = fw_entity_find_authored(g->reg, lodge, g->lighting.rig.lampIds[i]);
      fw_light_values_t light;
      REQUIRE(id.value == grid->lamps[i].value && fw_has_tag(g->reg, id, grid->tag));
      REQUIRE(fw_light_get(g->reg, id, &light));
      REQUIRE(light.effective.enabled == (powered || !g->lighting.map.lamps[i].grid));
   }
}

static void verify_match(App *g, Id drop, Id shot, Id area)
{
   Simulation *s = g->sim;
   REQUIRE(fw_entity_lookup(g->reg, s->pawn[0]).object == s->m.player);
   REQUIRE(fw_entity_lookup(g->reg, s->botId[0]).object == s->m.enemy);
   REQUIRE(fw_entity_lookup(g->reg, s->atv).object == &s->m.bike);
   for (unsigned seat = 0; seat < 2; ++seat)
   {
      const fw_interaction_t *ride = fw_interaction_read(g->reg, s->atv, seat);
      REQUIRE(ride && ride->action == ACT_RIDE && ride->binding == INTERACT);
   }
   for (unsigned i = 0; i < CONTROL_COUNT; ++i)
   {
      Id id = fw_entity_find_authored(g->reg, (fw_placement_id_t){1}, g->map->controlIds[i]);
      REQUIRE(id.value == s->control[i].value && fw_entity_lookup(g->reg, id).body);
      for (unsigned j = 0; j < FW_INTERACTION_SLOTS; ++j)
      {
         const fw_interaction_t *rule = fw_interaction_read(g->reg, id, j);
         REQUIRE((rule ? rule->action : 0) == g->map->actions[i][j].action);
      }
   }
   REQUIRE(s->pool.drops[0].value == drop.value && fw_entity_lookup(g->reg, drop).object == s->m.loot);
   REQUIRE(s->pool.shots[0].value == shot.value && fw_entity_lookup(g->reg, shot).object == s->round);
   REQUIRE(s->pool.fields[0].value == area.value && fw_entity_lookup(g->reg, area).object == s->m.area);
   REQUIRE(attack_owner(g, drop, ENTITY_LOOT) == 0 && attack_owner(g, shot, ENTITY_SHOT) == 0);
   REQUIRE(attack_owner(g, area, ENTITY_AREA) == 0 && s->pool.live[0] == 1);
}

static void verify_furniture(App *g)
{
   fw_component_type_t type = fw_component_find(g->reg, "grenville.furniture");
   fw_tag_t tag = fw_tag_find(g->reg, "grenville.furniture");
   fw_placement_id_t lodge = {1};
   fw_query_t props = fw_entities_tagged_with(g->reg, lodge, tag, type);
   Id id;
   int count = 0;
   while (fw_query_next(&props, &id))
   {
      const LodgeProp *prop = fw_component_read(g->reg, id, type);
      REQUIRE(prop && prop->slot < PROPS);
      const Furniture *f = &g->level->furn[prop->slot];
      REQUIRE(id.value == f->id.value && prop->kind == (unsigned)f->kind);
      REQUIRE(fw_entity_find_authored(g->reg, lodge, g->map->propIds[prop->slot]).value == id.value);
      ++count;
   }
   REQUIRE(count == PROPS);
}

// Physical controls exercise the actual UI, shortcut and rebinding paths.
// Gameplay uses action IDs even when the user has changed the keys.
static void key(fw_game_t *game, fw_game_key_t code, bool down)
{
   REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = down ? FW_INPUT_DOWN : FW_INPUT_UP, .key = code}));
}

static void command(fw_game_t *game, const char *line)
{
   REQUIRE(fw_game_tap_key(game, FW_KEY_GRAVE));
   REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = line}));
   REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
}

// F12 suspends the presented callback. Drive the real timeline from the
// offscreen render pass, including a step beyond the last captured tick.
static void timeline_scene(const fw_scene_context_t *ctx, fw_scene_draw_t *scene)
{
   if (ctx->editor_mode == FW_EDITOR_MAP)
      draw_map(ctx, scene);
   else
      draw(ctx, scene);
   const App *g = ctx->state;
   if (!g->lighting.open)
      return;
   fw_game_t *game = g->game;
   static unsigned step, tick;
   unsigned now = g->sim->now;
   switch (++step)
   {
      case 1:
         REQUIRE(!fw_game_tap(game, FIRE_GUN));
         tick = now;
         key(game, FW_KEY_Z, false);
         REQUIRE(fw_game_tap_key(game, FW_KEY_TAB));
         break;
      case 2: REQUIRE(now == tick); REQUIRE(fw_game_tap_key(game, FW_KEY_LEFT)); break;
      case 3: REQUIRE(now == tick - 1); REQUIRE(fw_game_tap_key(game, FW_KEY_RIGHT)); break;
      case 4: REQUIRE(now == tick); REQUIRE(fw_game_tap_key(game, FW_KEY_RIGHT)); break;
      case 5: REQUIRE(now == tick + 1); REQUIRE(fw_game_tap_key(game, FW_KEY_LEFT)); break;
      case 6:
      {
         REQUIRE(now == tick);
         REQUIRE(fw_game_inject_input(game, (fw_game_input_t){
             .kind = FW_INPUT_DOWN, .key = FW_MOUSE_LEFT, .x = 640, .y = 626}));
         break;
      }
      case 7:
      {
         REQUIRE(now < tick - 5 && now > 10);
         REQUIRE(fw_game_inject_input(game, (fw_game_input_t){
             .kind = FW_INPUT_MOVE, .x = 1256, .y = 626}));
         break;
      }
      case 8:
      {
         REQUIRE(now == tick + 1);
         REQUIRE(fw_game_inject_input(game, (fw_game_input_t){
             .kind = FW_INPUT_UP, .key = FW_MOUSE_LEFT, .x = 1256, .y = 626}));
         REQUIRE(fw_game_tap_key(game, FW_KEY_LEFT));
         break;
      }
      case 9: REQUIRE(now == tick); REQUIRE(fw_game_tap_key(game, FW_KEY_F12)); break;
      default: REQUIRE(false);
   }
}

static void update(fw_game_t *game, bool paused)
{
   // The number of menu ticks depends on worker completion. Interrupt the
   // same gameplay tick regardless of when the queued start was published.
   App *g = game->state;
   if (!strcmp(mode, "crash") && playing(g) && g->sim->m.ticks == 12)
      raise(SIGABRT);
   update_game(game, paused);
   // A two-layer mark must survive a late seek and stream independently of
   // the shot. The guest receives no gameplay event for this fixture.
   if (!paused && (!strcmp(mode, "host-live") || !strcmp(mode, "host-verify")) &&
       g->sim->m.phase == PREP && g->sim->m.ticks == 2)
   {
      unsigned before = fw_decals_count(game->level);
      surface_mark(g, (Effect){.kind = FX_MOLOTOV, .a = {2, 0, 1}, .b = {0, 1, 0}});
      REQUIRE(fw_decals_count(game->level) == before + 2);
   }
   if (!strcmp(mode, "host-fault") && g->sim->now == 18)
      raise(SIGABRT);
}

// Record test decisions once. Verification consumes them through the SDK
// without running the scenario driver. Rotate while a second action waits.
static void fixture_restore(fw_game_t *game, void *root)
{
   replay_restored(game, root);
   App *g = game->state;
   if (g->opts.playback && !strcmp(g->opts.playback, "clip"))
   {
      Requests *q = &g->input.host.requests[1];
      REQUIRE(q->count == 1 && q->items[q->head].cmd.buy == GAS);
      REQUIRE(fw_player_connected(&g->input.players, 1) && g->input.host.input[1]);
      REQUIRE(g->level->downed[0].count == LIMBS);
      uint64_t gameplay = replay_digest(game, 0), restart = private_replay_digest(game, 0);
      q->count = 0;
      REQUIRE(gameplay == replay_digest(game, 0) && restart != private_replay_digest(game, 0));
      q->count = 1;
      puts("Restored pending purchase and guest input");
   }
}

static void fixture_event(fw_game_t *game, uint16_t type, const void *bytes, size_t size)
{
   App *g = game->state;
   Match *m = &g->sim->m;
   if (type == 100)
      m->clock = m->waves = 1;
   else if (type == 103)
      self(g)->hp = 0;
   else if (type == 104)
      g->input.local.actions |= FREE | TOOL;  // Add a camera target.
   else if (type == 105)
   {
      // The normal fixed update must kill the robot and move a real prop.
      m->enemy[0] = (Robot){.pos = {-1, .91f, 0}, .hp = 3};
      REQUIRE(fw_entity_teleport(g->reg, g->level->furn[1].id, v(-2.5f, .55f, 0), &ZERO));
      REQUIRE(drop_item(g, equip(FRAG), v(-1.7f, .7f, 0), ZERO, 0, true));
      for (int i = 0; i < DROPS; ++i)
         if (m->loot[i].armed)
            m->loot[i].timer = DT;
   }
   else if (type == 102)
   {
      Requests *q = &g->input.host.requests[1];
      REQUIRE(!q->count);
      // Include a live articulated island in the rotating checkpoint. The
      // headless verifier must restore it before the next worker tick.
      m->player[0].shield = 0;
      damage_player(g, 0, 99, m->player[1].pos);
      REQUIRE(g->level->downed[0].count == LIMBS);
      frag_impulse(g, add(m->player[0].pos, v(-1, -.4f, 0)));
      m->debug = true;  // Permit a remote order away from the counter.
      q->head = REQUESTS - 1;
      q->count = 2;
      q->items[q->head] = (Request){.run = m->run, .id = ++q->last};
      q->items[0] = (Request){.run = m->run, .id = ++q->last,
         .cmd = {.buy = GAS, .revision = m->player[1].revision, .wallet = m->balance}};
   }
   else if (type == 101)
   {
      for (int i = 0; i < ENEMIES; ++i)
         damage_bot(g, i, 99, -1);
      if (g->opts.offline && m->run == 3)
      {
         // Fill the remainder with previous waves. Exercise both ends of
         // the slot range and nonzero bits in both exact attribute blocks.
         for (int i = 0; i < FALLS && !g->sim->falls[FALLS - 1].serial; i++)
         {
            int slot = ENEMIES - 1 - i % ENEMIES;
            Robot saved = m->enemy[slot];
            V at = v(i % 16 - 8, 1.2f, 18 + i / 16);
            m->enemy[slot] = (Robot){.pos = at, .kind = i % DRONE, .yaw = i * .4f};
            record_fall(g, slot, add(at, up(.3f)), v(-2.5f, 4, 7.75f));
            m->enemy[slot] = saved;
         }
         frag_impulse(g, v(0, .5f, 20));
      }
   }
   else
      replay_menu_event(game, type, bytes, size);
}

static const App *review_scene(const App *g)
{
   fw_match_view_t vwr = fw_game_match_view(g->game);
   return vwr.frame && vwr.quality == FW_MATCH_EXACT_FRAME ? g->matchScene : NULL;
}

// Both one- and two-player layouts place the replay button here at 1280 x 720.
static void open_results_replay(App *g)
{
   fw_match_view_t view = fw_game_match_view(g->game);
   REQUIRE(g->input.menu == RESULTS && !view.active && !view.frame && view.can_open);
   REQUIRE(fw_game_click(g->game, 435, 445));
}

static void guest_review(fw_game_t *game, fw_frame_info_t info)
{
   App *g = game->state;
   present_game(game, info);
   REQUIRE(fw_game_match_view(g->game).available && !fw_game_record_status(game).permitted && !fw_game_rewind_info(game).capacity);
   static int stage;
   static fw_audio_playback_t preview;
   static uint32_t shotSound;
   static uint64_t shot;
   static float shotX;
   if (stage == 0 && g->connected && g->input.me && g->input.menu == ROOM)
   {
      REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
      stage++;
   }
   if (stage == 1 && g->input.menu == GAME)
   {
      REQUIRE(fw_game_tap(game, FIRE_GUN));
      stage++;
   }
   if (stage == 2 && !g->checks && g->input.menu == RESULTS)
   {
      REQUIRE(self(g)->shots == 1 && !fw_game_match_view(game).active);
      shotSound = sound_id(shot_sound(held(self(g))->type, 1));
      REQUIRE(shotSound);
      if (fw_game_match_view(game).can_open)
      {
         open_results_replay(g);
         g->checks++;
      }
      return;
   }
   if (stage == 10 && !fw_game_match_view(g->game).active)
   {
      REQUIRE(g->input.menu == RESULTS && g->connected && fw_net_replay_review_active(g->net));
      REQUIRE(fw_game_match_view(game).can_open && self(g)->shots == 1);
      FILE *done = fopen(getenv("GREN_REVIEW_DONE"), "w");
      REQUIRE(done && !fclose(done));
      stage++;
   }
   if (stage == 11 && !fw_net_replay_review_active(g->net))
   {
      REQUIRE(!fw_game_match_view(g->game).active && g->input.menu == RESULTS && g->connected);
      puts("Guest returned to live results");
      fw_game_exit(game, 0);
      return;
   }
   fw_match_view_t viewer = fw_game_match_view(game);
   if (stage == 6 || stage == 7)
   {
      // A held drag must resolve the recorded scene before button-up.
      REQUIRE(viewer.paused && viewer.frame);
      if (stage == 6)
      {
         REQUIRE(viewer.frame->tick == shot - 1);
         if (viewer.quality == FW_MATCH_LOADING)
            return;
         REQUIRE(viewer.quality == FW_MATCH_EXACT_FRAME && viewer.frame->world_bytes);
         REQUIRE(!fw_game_effect_playback(game, shotSound));
         REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_MOVE, .x = shotX, .y = 630}));
      }
      else
      {
         REQUIRE(viewer.frame->tick == shot);
         fw_audio_playback_t voice = fw_game_effect_playback(game, shotSound);
         if (!preview)
         {
            REQUIRE(voice && fw_audio_playing(g->audio, voice));
            preview = voice;
         }
         REQUIRE(!g->reviewAudio.running && !g->wind && !g->bed);
         // Even after the preview fades out, arriving detail must not
         // play the shot a second time on release.
         if (voice)
         {
            REQUIRE(voice == preview);
            return;
         }
         REQUIRE(!fw_audio_playing(g->audio, preview));
         if (viewer.quality == FW_MATCH_LOADING)
            return;
         REQUIRE(viewer.quality == FW_MATCH_EXACT_FRAME && viewer.frame->world_bytes && viewer.effects);
         REQUIRE(fw_game_inject_input(game, (fw_game_input_t){
             .kind = FW_INPUT_UP, .key = FW_MOUSE_LEFT, .x = shotX, .y = 630}));
      }
      stage++;
      return;
   }
   const App *scene = review_scene(g);
   if (!scene)
      return;
   REQUIRE(!fw_game_press(game, MOVE_AHEAD));
   REQUIRE(stage >= 2 && g->sim->m.phase == WIN && g->input.menu == RESULTS);
   REQUIRE(scene->reg != g->reg && scene->sim != g->sim && !scene->level->world && info.draws);
   const fw_match_info_t *match = viewer.info;
   if (stage == 2 || (stage == 6 && scene->sim->m.phase == WIN))
   {
      static const char *const labels[] = {"山田🔥", "André👩🏽‍🚀"};
      for (unsigned i = 0; i < COUNT(labels); ++i)
      {
         const fw_player_t *live = fw_player_at(&g->input.players.roster, i);
         const fw_player_t *shared = fw_player_at(viewer.frame->players, i);
         const fw_player_t *world = fw_player_at(&scene->sim->roster, i);
         REQUIRE(live && shared && world && live->id == shared->id && shared->id == world->id);
         REQUIRE(!strcmp(fw_name_text(&live->name), labels[i]));
         REQUIRE(!memcmp(&live->name, &shared->name, sizeof live->name));
         REQUIRE(!memcmp(&live->name, &world->name, sizeof live->name));
      }
   }
   static V initial;
   if (stage == 2)
   {
      REQUIRE(viewer.paused && viewer.frame->tick == match->first && scene->sim->m.phase == PREP);
      for (int i = 0; i < SOUNDS; ++i)
         REQUIRE(sound_id(i) && g->sounds[i] && g->sounds[i] == fw_game_effect_clip(game, sound_id(i)));
      REQUIRE(viewer.mode == FW_MATCH_EYES && viewer.target == 1);
      unsigned count;
      const fw_match_favorite_t *stars = fw_game_match_favorites(game, &count);
      if (!count)
         return;
      REQUIRE(count == 1 && !stars[0].mine && stars[0].color == 0xffb254ff);
      const fw_player_t *host = fw_player_host(viewer.frame->players);
      REQUIRE(host && viewer.player == host->id && viewer.player != g->input.players.local);
      REQUIRE(stars[0].author == host->id && !strcmp(stars[0].name, fw_name_text(&host->name)));
      // The guest marks the timeline while looking through the host's eyes.
      REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_MOUSE_RIGHT, .x = 940, .y = 630}));
      REQUIRE(fw_game_tap_key(game, FW_KEY_TAB));
      stage++;
   }
   else if (stage == 3)
   {
      Player *p = &scene->sim->m.player[1];
      REQUIRE(viewer.mode == FW_MATCH_EYES && viewer.target == 2 && scene->input.me == 1);
      REQUIRE(viewer.player == g->input.players.local);
      REQUIRE(len(sub(viewer.camera.eye, eye(p))) < .001f);
      REQUIRE(viewer.camera.yaw == p->yaw && viewer.camera.pitch == p->pitch);
      initial = viewer.camera.eye;
      REQUIRE(fw_game_tap_key(game, FW_KEY_C));
      key(game, FW_KEY_W, true);
      stage++;
   }
   else if (stage == 4)
   {
      REQUIRE(viewer.mode == FW_MATCH_FREE && viewer.paused && len(sub(viewer.camera.eye, initial)) > .1f);
      REQUIRE(viewer.frame->tick == match->first && !g->input.buttons[MOVE_AHEAD]);
      key(game, FW_KEY_W, false);
      REQUIRE(fw_game_tap_key(game, FW_KEY_C));
      stage++;
   }
   else if (stage == 5)
   {
      REQUIRE(viewer.mode == FW_MATCH_ORBIT && viewer.target == 2);
      for (unsigned i = 0; i < viewer.marker_count; ++i)
         if (viewer.markers[i].kind == MARK_SHOT)
            shot = viewer.markers[i].tick;
      REQUIRE(shot > match->first + 1 && shot < match->last);
      float width = 1072.f / (match->last - match->first);
      shotX = 104 + (shot - match->first) * width;
      REQUIRE(fw_game_inject_input(game, (fw_game_input_t){
          .kind = FW_INPUT_DOWN, .key = FW_MOUSE_LEFT, .x = shotX - width, .y = 630}));
      stage++;
   }
   else if (stage == 8)
   {
      REQUIRE(viewer.paused && viewer.frame->tick == shot && viewer.frame->effect_bytes > FW_MATCH_EFFECT_HEADER);
      REQUIRE(viewer.effects && !scene->sim->nextCue);
      REQUIRE(fw_particles_count_at(viewer.effects, scene->sim->effectTick, scene->sim->fx[0].b) == 9);
      REQUIRE(fw_decals_count(viewer.effects) >= 2);
      REQUIRE(shotSound == sound_id(scene->sim->fx[0].sound) && !fw_game_effect_playback(game, shotSound));
      REQUIRE(!g->reviewAudio.running && !g->wind && !g->bed);
      puts("Guest previewed a shot during a drag without repeating it on release");
      REQUIRE(fw_game_match_seek(g->game, match->last));
      stage++;
   }
   else if (stage == 9 && scene->sim->m.phase == WIN)
   {
      REQUIRE(viewer.frame->tick == match->last);
      unsigned count;
      const fw_match_favorite_t *stars = fw_game_match_favorites(game, &count);
      if (count < 2)
         return;
      REQUIRE(count == 2 && stars[1].mine && stars[1].color == 0x67d9f7ff);
      const fw_player_t *local = fw_player_local(&g->input.players);
      REQUIRE(local && stars[1].author == local->id && !strcmp(stars[1].name, fw_name_text(&local->name)));
      REQUIRE(fw_game_tap_key(game, FW_KEY_ESCAPE));
      stage++;
   }
}

// Play consecutive rounds on the same display, with and without a listener.
static void compare_effects(App *g, fw_match_view_t view);

static void match_results(App *g)
{
   fw_game_t *game = g->game;
   Match *m = &g->sim->m;
   static uint64_t previous;
   static V initial;
   bool solo = g->opts.offline;
   REQUIRE(solo == !g->net && fw_game_match_view(g->game).available);
   if (m->phase == LOBBY && (solo || fw_net_session_telemetry(g->net).state == FW_NET_ONLINE))
   {
      if (m->run == 2 && !m->bots)
         REQUIRE(fw_game_external_event(g->game, 104, NULL, 0));
      else if (!g->startWhenReady)
         REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
   }
   if (m->phase == PREP && m->ticks == 3)
   {
      REQUIRE(fw_game_record_status(g->game).match_id);
      if (m->run == 1)
         REQUIRE(fw_game_tap_key(game, FW_KEY_ESCAPE));
      else if (m->run == 2)
         REQUIRE(fw_game_external_event(g->game, 103, NULL, 0));
      else
         REQUIRE(fw_game_external_event(g->game, 100, NULL, 0));
   }
   if (m->phase == WAVE && m->run == 3)
      REQUIRE(fw_game_external_event(g->game, 101, NULL, 0));
   if (g->input.menu == PAUSE && m->ticks == 4)
      REQUIRE(fw_game_click(game, 640, 472));  // End run
   if (m->phase < WIN)
      return;
   REQUIRE(m->phase == (m->run == 1 ? ENDED : m->run == 2 ? LOSS : WIN));
   REQUIRE(g->input.menu == RESULTS);
   fw_match_view_t view = fw_game_match_view(game);
   if (!g->checks)
   {
      REQUIRE(!view.active);
      if (view.can_open)
      {
         open_results_replay(g);
         g->checks = -1;
      }
      return;
   }
   const App *scene = review_scene(g);
   if (g->checks == -1 && scene)
   {
      fw_match_view_t vwr = fw_game_match_view(g->game);
      const fw_match_info_t *match = vwr.info;
      REQUIRE(vwr.paused && vwr.frame->tick == match->first && scene->sim->m.phase == PREP);
      REQUIRE(vwr.mode == FW_MATCH_EYES && vwr.target == 1 && scene->sim != g->sim);
      REQUIRE(vwr.frame->players && vwr.player == g->input.players.local);
      REQUIRE(match->last - match->first == m->ticks + (m->phase == ENDED));
      REQUIRE(match->id != previous);
      previous = match->id;
      if (solo && m->run == 1)
         compare_effects(g, vwr);
      REQUIRE(fw_game_match_add_favorite(game, match->first));
      if (m->run == 3)
         key(game, FW_KEY_TAB, true);
      REQUIRE(fw_game_match_seek(g->game, match->last));
      g->checks = 1;
   }
   else if (g->checks == 1 && scene && scene->sim->m.phase == m->phase)
   {
      REQUIRE(scene->sim->m.ticks == m->ticks);
      if (m->run == 3)
      {
         REQUIRE(scene->sim->falls[0].serial && scene->fallen.id[0].value);
         if (solo)
         {
            REQUIRE(fw_ragdoll_stats(scene->fallen.scene).bursts == FALLS);
            REQUIRE(!memcmp(scene->sim->falls, g->sim->falls, sizeof g->sim->falls));
            REQUIRE(scene->sim->impacts[0].kind == FALL_BLAST);
            REQUIRE(!memcmp(scene->sim->impacts, g->sim->impacts, sizeof g->sim->impacts));
            REQUIRE(scene->fallen.applied[0] == g->sim->impacts[0].serial);
         }
         key(game, FW_KEY_TAB, false);
         REQUIRE(fw_game_match_view(g->game).target == 2 && scene->input.me == 1);
         initial = fw_game_match_view(g->game).camera.eye;
         REQUIRE(fw_game_tap_key(game, FW_KEY_C));
         key(game, FW_KEY_W, true);
      }
      else
         REQUIRE(fw_game_tap_key(game, FW_KEY_ESCAPE));
      g->checks++;
   }
   else if (g->checks == 2 && scene)
   {
      REQUIRE(fw_game_match_view(g->game).mode == FW_MATCH_FREE && fw_game_match_view(g->game).paused);
      REQUIRE(len(sub(fw_game_match_view(g->game).camera.eye, initial)) > .1f && !g->input.buttons[MOVE_AHEAD]);
      key(game, FW_KEY_W, false);
      REQUIRE(fw_game_tap_key(game, FW_KEY_SPACE));
      g->checks++;
   }
   else if (g->checks == 3 && scene)
   {
      REQUIRE(!fw_game_match_view(g->game).paused && scene->sim->m.phase == PREP && m->phase == WIN);
      REQUIRE(fw_game_tap_key(game, FW_KEY_ESCAPE));
      g->checks++;
   }
   else if (g->checks == 5)
   {
      if (!scene)
         return;
      REQUIRE(view.paused && view.info->id == previous);
      unsigned count;
      const fw_match_favorite_t *stars = fw_game_match_favorites(game, &count);
      REQUIRE(count == 1 && stars[0].mine && stars[0].color == 0xffb254ff);
      const fw_player_t *local = fw_player_local(&g->input.players);
      REQUIRE(local && stars[0].author == local->id && !strcmp(stars[0].name, fw_name_text(&local->name)));
      if (m->run != 3)
         REQUIRE(view.frame->tick == view.info->last);
      REQUIRE(fw_game_click(game, 125, 40));  // Fieldwork's Back button
      g->checks++;
   }
   else if (g->checks >= 2 && !view.active)
   {
      REQUIRE(view.can_open && !view.info && (solo || fw_net_replay_review_active(g->net)));
      if (g->checks < 5)
      {
         open_results_replay(g);
         g->checks = 5;
         return;
      }
      if (m->run == (solo ? 3 : 2))
      {
         puts(solo ? "Verified solo end, defeat, victory and first-person target switching" :
                     "Verified manual end, return to lobby and defeat review from results");
         fw_game_exit(g->game, 0);
      }
      else
      {
         REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
         g->checks = 0;
      }
   }
}

static void interrupted_room(App *g)
{
   fw_game_t *game = g->game;
   static uint64_t id;
   if (g->net)
   {
      if (g->input.menu == ROOM && fw_net_session_telemetry(g->net).state == FW_NET_ONLINE)
         REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
      if (playing(g) && g->sim->m.ticks == 10)
      {
         id = fw_game_record_status(g->game).match_id;
         REQUIRE(id);
         failRoom = true;
      }
      return;
   }
   if (transitions == 2)
   {
      REQUIRE(g->input.menu == HOME);
      fw_game_exit(g->game, 0);
      return;
   }
   REQUIRE(transitions == 1 && !g->opts.review);
   fw_match_view_t view = fw_game_match_view(g->game);
   if (!view.frame || view.quality == FW_MATCH_LOADING)
      return;
   REQUIRE(view.info->id == id && view.paused);
   if (view.frame->tick != view.info->last)
      REQUIRE(fw_game_match_seek(g->game, view.info->last));
   else
   {
      REQUIRE(g->matchScene->sim->m.ticks == 10 && g->matchScene->sim->m.phase == PREP);
      puts("Verified offline review of the interrupted run");
      REQUIRE(fw_game_tap_key(game, FW_KEY_ESCAPE));
      failRoom = false;
   }
}

static unsigned active_effects(const App *g, int kind)
{
   unsigned count = 0;
   for (int i = 0; i < COUNT(g->sim->fx); ++i)
      if (g->sim->fx[i].kind == kind && g->sim->fx[i].time > 0)
         ++count;
   return count;
}

// Capture the same simulated tick twice. Vary only session state, including
// a transient route which disappears before the match ends.
static void check_sharing(fw_game_t *game, fw_match_sample_t *a, fw_match_sample_t *b)
{
   App *live = game->state;
   InputAdapter saved = live->input;
   memset(a, 0, sizeof *a);
   memset(b, 0, sizeof *b);
   gren_match_sample(game, a);
   live->input.sens = 89.75f;
   live->input.buttons[0] = true;
   live->input.menu = 17;
   live->input.players.routes[1] = live->sim->now == 37 ? 0x3a5d21bc : 0x71c0de12;
   live->input.host.input[1] = UINT64_C(0x1a775492ca3d51ab);
   gren_match_sample(game, b);
   live->input = saved;
   REQUIRE(a->world_bytes > FW_SHARED_BYTES && b->world_bytes == a->world_bytes);
   REQUIRE(!memcmp(a->world, b->world, a->world_bytes));
   REQUIRE(a->count == b->count && a->event_count == b->event_count);
   REQUIRE(fw_roster_hash(&a->players, 0) == fw_roster_hash(&b->players, 0));
   for (unsigned i = 0; i < a->count; i++)
      REQUIRE(!memcmp(&a->poses[i], &b->poses[i], sizeof a->poses[i]));
}

// Borrow the same immutable art and viewport, but build submissions from
// independent levels, registries, motion, particle systems and frame storage.
static fw_replay_observation_t submissions(App *app, fw_alloc_t *level, const fw_view_t *view)
{
   fw_render_frame_t output = {.view = *view, .scene = {.level = level, .alpha = 1}};
   fw_scene_context_t ctx = {.state = app, .entities = app->reg, .view = view, .alpha = 1, .frame = app->game->frame};
   fw_alloc_tmp_t mark = fw_alloc_tmp_begin(ctx.frame);
   REQUIRE(fw_replay_guard_begin(level));
   if (app->reviewLevel)
   {
      match_render().draw(&ctx, &output.scene);
      match_render().overlay(app, view, &output.overlay);
   }
   else
   {
      draw(&ctx, &output.scene);
      viewmodel(app, view, ctx.alpha, &output.overlay);
      combat_overlay(app, view, &output.overlay);
   }
   const char *violation = fw_replay_guard_end();
   if (violation)
      fprintf(stderr, "Presentation at tick %u, player %d used %s\n", app->sim->now, app->input.me, violation);
   REQUIRE(!violation);
   fw_replay_observation_t sample = fw_replay_observe(&output);
   fw_alloc_tmp_end(&mark);
   return sample;
}

// Minimal pose-era frames for the same viewer entry point as a real file.
// Release 4 adds per-camera hands and body records to the older pose layout.
static void legacy_frames(App *g, fw_match_view_t view)
{
   // File offsets from the pose-era releases, independent of today's pools.
   enum { bike = 51, drops = 96, fields = 224, hands = 248, body = 258,
          falls = 272, cues = 41232, impacts_base = 42256 };
   fw_match_pose_t poses[6] = {
       {.id = CREW, .flags = FW_MATCH_PLAYER, .attributes = {3, PISTOL}},
       {.id = bike, .generation = 1, .score = 121, .attributes = {0, 121, WAVE | 1u << 16}},
       {.id = hands, .pitch = .125f}, {.id = body, .eye_height = 3}};
   fw_match_info_t info = *view.info;
   fw_match_frame_t sample = {.tick = 121, .poses = poses};
   view.info = &info;
   view.frame = &sample;
   view.mode = FW_MATCH_EYES;
   view.target = CREW;
   view.marker_count = 0;
   view.paused = true;
   info.version.schema = 1;
   for (int release = 1; release <= 4; release++)
   {
      info.id++;
      info.version.release = release;
      sample.pose_count = release < 4 ? 2 : 4;
      fw_match_scene_t scene = {0};
      REQUIRE(match_render().prepare(g->game, &view, &scene));
      App *viewer = g->matchScene;
      REQUIRE(viewer->sim->m.ticks == 121 && self(viewer)->in && held(self(viewer))->type == PISTOL);
      REQUIRE(release < 4 || viewer->sim->view.drawTime == .125f);
   }
   info.id++;
   info.version.release = 7;
   sample.pose_count = 6;
   poses[4] = (fw_match_pose_t){.id = drops, .position = {1, 2, 3}, .score = PISTOL};
   poses[5] = (fw_match_pose_t){.id = fields, .yaw = 5, .score = 120, .attributes = {0, FIRE, SMOKE}};
   fw_match_scene_t packed = {0};
   REQUIRE(match_render().prepare(g->game, &view, &packed));
   REQUIRE(g->matchScene->sim->m.loot[0].gear.type == PISTOL && g->matchScene->sim->m.loot[0].pos.z == 3);
   REQUIRE(g->matchScene->sim->m.area[0].type == FIRE && g->matchScene->sim->tails[0].type == SMOKE &&
           g->matchScene->sim->tails[0].pos.x == 5);
   info.id++;
   info.version.release = 8;
   sample.pose_count = 5;
   poses[4] = (fw_match_pose_t){.id = impacts_base,
       .generation = 3, .score = 120, .attributes = {FALL_BLAST}, .eye_height = 2};
   fw_match_scene_t impacts = {0};
   REQUIRE(match_render().prepare(g->game, &view, &impacts));
   const FallImpact *impact = g->matchScene->sim->impacts;
   REQUIRE(impact->serial == 3 && impact->kind == FALL_BLAST && impact->tick == 120 && impact->radius == 2);
   // A corrupt late row must not replace the last valid scene, change the
   // power grid, or discard its camera and fall history.
   uint64_t previous = g->matchScene->reviewId;
   bool powered = g->matchScene->sim->grid.powered;
   info.id++;
   poses[1].score = 122;
   poses[1].attributes[2] = WAVE | POWER_BREAKER << 4 | 7u << 16;
   poses[4].eye_height = 1000;
   REQUIRE(!match_render().prepare(g->game, &view, &impacts));
   REQUIRE(g->matchScene->reviewId == previous && g->matchScene->sim->m.ticks == 121 &&
           g->matchScene->sim->m.count == 1 && g->matchScene->level->lodge.doors == 2 &&
           g->matchScene->sim->grid.powered == powered && impact->serial == 3);
   poses[1].score = 121;
   poses[1].attributes[2] = WAVE | 1u << 16;
   info.id++;
   poses[1].attributes[1] = 0;
   info.version.release = 3;
   sample.pose_count = 3;
   poses[2] = (fw_match_pose_t){.id = hands, .generation = 1, .score = 121, .attributes = {S_BUY}};
   fw_match_scene_t audio = {0};
   REQUIRE(match_render().prepare(g->game, &view, &audio));
   for (unsigned release = 3; release <= 6; ++release)
   {
      unsigned slots = release == 4 ? 64 : 128;
      unsigned id = release == 3 ? hands : falls + 2 * (slots * 40 - 1);
      info.id++;
      info.version.release = release;
      poses[2] = (fw_match_pose_t){.id = id, .generation = 2, .score = 120, .position = {1, 1, 1}};
      poses[3] = (fw_match_pose_t){.id = id + 1, .generation = 2, .position = {1, 1, 1}};
      sample.pose_count = 4;
      if (release == 3)
         poses[sample.pose_count++] = (fw_match_pose_t){.id = id + 2, .generation = 2};
      if (release == 6)
         poses[sample.pose_count++] = (fw_match_pose_t){.id = cues,
             .generation = 1, .score = 121, .attributes = {S_BUY}};
      fw_match_scene_t scene = {0};
      REQUIRE(match_render().prepare(g->game, &view, &scene));
      RobotFall f = g->matchScene->sim->falls[release == 3 ? 0 : slots - 1];
      REQUIRE(f.serial == 2 && f.tick == 120 && (release == 3 || f.slot == 39));
   }
   puts("OBSERVE legacy viewer releases 1 through 8 including both layouts of releases 3 and 4");
}

// Compare a live effects level with a fresh read-only projection. Include
// silent cues and an older decal that must survive a seek without bursting.
static void compare_effects(App *g, fw_match_view_t view)
{
   fw_match_view_t original = view;
   unsigned particles = fw_particles_count(g->game->level), marks = fw_decals_count(g->game->level);
   App *live = calloc(1, sizeof *live), *scene = g->matchScene;
   REQUIRE(live);
   fw_game_t host = {.state = live, .level = fw_world_create(4u << 20)};
   REQUIRE(host.level);
   host.frame = g->game->frame;
   live->game = &host;
   live->level = fw_world_new(host.level, Level);
   REQUIRE(live->level);
   Simulation *s = live->sim = &live->level->sim;
   REQUIRE(create_effects(host.level, s));
   s->m = (Match){.phase = WAVE, .count = 1, .wave = 1};
   s->m.player[0] = (Player){.in = 1, .hp = 1.5f, .generation = 1, .flash = .5f, .hitDir = 1.3f,
       .charge = .6f, .throwTime = .27f, .cool = 1, .gear = {{.type = AXE}}};
   s->m.enemy[0] = (Robot){.hp = 3, .kind = LASER, .pos = {1, 2, 3}, .timer = .35f, .rest = .2f, .flash = .08f};
   s->m.area[0] = (Field){.type = FIRE, .serial = 1, .pos = {4, 0, 4}, .time = 4};
   s->m.area[1] = (Field){.type = SMOKE, .serial = 2, .pos = {2, 0, 2}, .time = 6};
   live->map = g->map;
   live->mist = g->mist;
   live->lighting = g->lighting;
   live->actors = g->actors;
   live->animations = g->animations;
   live->charactersReady = g->charactersReady;
   memcpy(live->model, g->model, sizeof live->model);
   live->reg = fw_entity_registry_create_with_groups(g->game->frame, ENTITY_CAPACITY, 1);
   REQUIRE(live->reg && grid_bind(live) && open_match(live));
   build_lodge(live, s->m.count);
   s->view.hands.release = .21f;
   s->view.weaponMotion.offset = v(.01f, -.02f, .33f);
   s->hitTime = .12f;
   s->killTime = .25f;
   s->gait[0] = (Gait){.hurt = .3f, .weight = .8f, .stride = 2};
   fw_match_sample_t *pair = calloc(2, sizeof *pair);
   REQUIRE(pair);
   V at = v(2, 1, -2), end = v(-2, 1, 2);
   for (unsigned n = 1; n <= 240; ++n)
   {
      s->effectTick = s->now = s->m.ticks = n;
      s->time = n * DT;
      if (n == 1)
         effect(live, (Effect){at, up(1), FX_BULLET, -1, 0});
      if (n == 220)
      {
         record_fall(live, 0, s->m.enemy[0].pos, v(1, 0, 0));
         live->sim->tails[1] = (FieldTail){s->m.area[1].pos, SMOKE, n};
         s->m.area[1] = (Field){0};
      }
      if (n == 229)
      {
         fw_surface_layer_t layer = ground_layer(live->level);
         fw_surface_history_t *marks = &live->level->tracks.marks;
         REQUIRE(fw_surface_stamp(marks, &layer, SOLE, v(4,-.1f,25), 0, .9f));
         REQUIRE(fw_surface_stamp(marks, &layer, PUNCTURE, v(5,-.1f,25), 0, 1));
         REQUIRE(fw_surface_stroke(marks, &layer, TREAD, v(6,-.1f,25), v(6,-.1f,25.25f), 0, .8f, 0));
         REQUIRE(fw_surface_stamp(marks, &layer, CRATER, v(8,-.1f,25), 0, 1));
      }
      if (n == 240)
      {
         // Every new kind must have a representative case.
         static const int sounds[] = {S_BUY, -1, -1, S_HURT, S_BREAK, -1, S_LASER, S_DEPOSIT, -1, S_FRAG, S_MOLOTOV, S_SMOKE};
         _Static_assert(COUNT(sounds) == FX_COUNT, "Add the new visual to the replay parity fixture");
         for (int kind = 0; kind < FX_COUNT; ++kind)
            effect(live, (Effect){at, kind >= FX_BULLET ? up(1) : end, kind, sounds[kind], 0});
      }
      age_effects(s);
      ambient_tick(live, 0);
      tick_falls(live);
      check_sharing(&host, pair, pair + 1);
   }
   s->m.player[1] = (Player){.in = 1, .generation = 2, .avatar = 3, .hp = 2, .pos = {3, 1, -1},
                             .gear = {{.type = PISTOL}}};
   // Real recordings carry nonzero actor IDs from the host registry.
   for (int i = 0; i < 2; ++i)
      REQUIRE(bind_player(live, i, fw_entity_register_in(live->reg, s->group, s->m.player + i, ENTITY_PLAYER)));
   s->cameras[1].view.drawTime = .0875f;
   s->m.player[1].gear[3].ammo = 17;
   s->m.player[0].shield = .875f;
   fw_match_sample_t sample = {0};
   gren_match_sample(&host, &sample);
   REQUIRE(memcmp(pair->world, sample.world, FW_SHARED_BYTES));
   free(pair);
   fw_match_frame_t f = {.tick = s->now, .poses = sample.poses, .pose_count = sample.count,
      .world = sample.world, .world_bytes = sample.world_bytes};
   fw_match_scene_t out = {0};
   view.frame = &f;
   view.mode = FW_MATCH_EYES;
   view.target = CREW;
   REQUIRE(view.info->version.release == 14);
   REQUIRE(!match_render().prepare(g->game, &view, &out)); // Missing engine effects.
   // Existing release 10 files use the same world and a legacy sound list.
   fw_match_info_t oldInfo = *view.info;
   oldInfo.version.release = 10;
   fw_match_view_t oldView = view;
   oldView.info = &oldInfo;
   REQUIRE(match_render().prepare(g->game, &oldView, &out));
   REQUIRE(out.sound_count && out.sounds[0].id == sound_id(S_BUY));
   // Exercise the last contact-based visual importer with the same live
   // definitions. Current frames are checked against engine pools below.
   oldInfo.version.release = 11;
   view.info = &oldInfo;
   out = (fw_match_scene_t){0};
   for (int pass = 0; pass < 2; ++pass)
   {
      REQUIRE(match_render().prepare(g->game, &view, &out));
      REQUIRE(out.state == scene && scene->recordedMotion && !out.sound_count);
      REQUIRE(s->pawn[1].value && s->botId[0].value && !scene->sim->pawn[1].value && !scene->sim->botId[0].value);
      fw_debris_shape_t before[LIMBS], after[LIMBS];
      REQUIRE(fw_ragdoll_shapes(live->fallen.scene, live->fallen.id[0], before, LIMBS) == LIMBS);
      REQUIRE(fw_ragdoll_shapes(scene->fallen.scene, scene->fallen.id[0], after, LIMBS) == LIMBS);
      for (int i = 0; i < LIMBS; i++)
      {
         REQUIRE(len(sub(before[i].shape.center, after[i].shape.center)) < .00001f);
         for (int j = 0; j < 3; j++)
            REQUIRE(len(sub(before[i].shape.axes[j], after[i].shape.axes[j])) < .00001f);
      }
      fw_surface_layer_t layer = ground_layer(scene->level);
      fw_surface_layer_t originalLayer = ground_layer(live->level);
      // Sample the same tread groove in the live and restored record.
      float pressed = fw_surface_compression(&originalLayer, v(4,-.1f,25));
      REQUIRE(pressed > .6f && scene->level->tracks.marks.serial == 4);
      REQUIRE(fw_surface_compression(&layer, v(4,-.1f,25)) == pressed);
      REQUIRE(fw_particles_count(host.level) > 1000);
      REQUIRE(fw_particles_count(scene->reviewLevel) == fw_particles_count(host.level));
      REQUIRE(fw_decals_count(host.level) == 6 && fw_decals_count(scene->reviewLevel) == 6);
      for (int kind = 1; kind < FX_COUNT; ++kind)
         REQUIRE(active_effects(live, kind) == active_effects(scene, kind));
      REQUIRE(scene->sim->nextFx == FX_COUNT - 1);
      for (int i = 0; i < scene->sim->nextFx; ++i)
      {
         Effect a = s->fx[i+1], b = scene->sim->fx[i];
         REQUIRE(a.kind == b.kind && a.sound == b.sound && fabsf(a.time - b.time) < .0001f);
         REQUIRE(len(sub(a.a, b.a)) < .001f && len(sub(a.b, b.b)) < .001f);
      }
      const Robot *r = scene->sim->m.enemy;
      REQUIRE(r->timer == .35f && r->rest == .2f && r->flash == .08f && r->kind == LASER);
      REQUIRE(scene->sim->gait[0].hurt > .29f && scene->sim->gait[0].stride == 2);
      REQUIRE(self(scene)->flash > .49f && self(scene)->hp == 1.5f && self(scene)->charge > .59f);
      REQUIRE(scene->sim->view.hands.release == .21f && scene->sim->view.weaponMotion.offset.z == .33f);
      REQUIRE(scene->sim->m.player[0].shield == .875f && scene->sim->m.player[1].gear[3].ammo == 17);
      REQUIRE(scene->sim->hitTime > .11f && scene->sim->killTime > .24f);
      fw_frame_overlay_t overlay = {0};
      fw_view_t eye_view = fw_game_view(g->game, (fw_camera_t){.eye = eye(self(live)), .vertical_fov = view_fov(live)});
      combat_overlay(scene, &eye_view, &overlay);
      REQUIRE(overlay.ui && overlay.ui->count > 90);
      live->game = g->game;
      fw_replay_observation_t a = submissions(live, host.level, &eye_view);
      live->game = &host;
      fw_replay_observation_t b = submissions(scene, scene->reviewLevel, &eye_view);
      const char *difference = fw_replay_difference(&a, &b);
      if (difference)
         fprintf(stderr, "Live vs cold seek, tick %u player 1 alpha 1: %s\n", s->now, difference);
      REQUIRE(!difference);
   }
   // Rebuild this exact tick with the sole changed to its companion scuff.
   // Other effects, including snowfall and impacts, remain identical.
   unsigned all = fw_particles_count(scene->reviewLevel);
   uint8_t *brush = sample.world + FW_SHARED_BYTES + offsetof(fw_surface_history_t, marks) +
                    offsetof(fw_surface_mark_t, brush);
   REQUIRE(*brush == SOLE);
   *brush = SCUFF;
   REQUIRE(match_render().prepare(g->game, &view, &out));
   unsigned quiet = fw_particles_count(scene->reviewLevel);
   REQUIRE(all > quiet && all - quiet < 20);
   *brush = SOLE;
   REQUIRE(match_render().prepare(g->game, &view, &out));
   REQUIRE(fw_particles_count(scene->reviewLevel) == all);

   view.target = CREW + 1;
   REQUIRE(match_render().prepare(g->game, &view, &out));
   REQUIRE(scene->input.me == 1 && self(scene)->gear[3].ammo == 17 && scene->sim->view.drawTime == .0875f);
   REQUIRE(!scene->sim->hitTime && !scene->sim->killTime && scene->sim->m.player[0].shield == .875f);
   view.target = CREW;
   REQUIRE(match_render().prepare(g->game, &view, &out));
   REQUIRE(scene->input.me == 0 && scene->sim->hitTime == .12f && scene->sim->killTime == .25f);
   // Rewind through a power cut twice. Profile changes require a
   // monotonic clock even when the replay's particle clock moves back.
   for (int pass = 0; pass < 4; ++pass)
   {
      bool lit = pass % 2;
      s->m.power = lit ? POWER_MAINS : POWER_BREAKER;
      s->m.powerTick = lit ? 0 : OUTAGE_TICK;
      f.tick = s->m.ticks = s->now = lit ? 240 : OUTAGE_TICK + 1;
      s->time = s->now * DT;
      sample = (fw_match_sample_t){0};
      gren_match_sample(&host, &sample);
      f.pose_count = sample.count;
      REQUIRE(match_render().prepare(g->game, &view, &out));
      verify_grid(scene, lit);
      REQUIRE(scene->sim->effectTick == f.tick);
   }
   // Silent contacts must also be present when a dedicated host has no renderer.
   live->opts.headless = true;
   for (unsigned i = 0; i < CUE_HISTORY + 5; ++i)
      effect(live, (Effect){at, end, FX_TRACER, -1, 0});
   sample = (fw_match_sample_t){0};
   gren_match_sample(&host, &sample);
   REQUIRE(sample.world_bytes == f.world_bytes && f.world_bytes > FW_SHARED_BYTES);
   f.pose_count = sample.count;
   REQUIRE(match_render().prepare(g->game, &view, &out));
   REQUIRE(active_effects(scene, FX_TRACER) == COUNT(s->fx));
   // Release 9 is the exact generated prefix. It cannot inherit marks from
   // a later recording, and it must reject unrecognized trailing data.
   fw_match_info_t prior = *view.info;
   prior.version.release = 9;
   fw_match_view_t old = view;
   old.info = &prior;
   REQUIRE(!match_render().prepare(g->game, &old, &out));
   f.world_bytes = FW_SHARED_BYTES;
   REQUIRE(match_render().prepare(g->game, &old, &out));
   REQUIRE(scene->level->tracks.marks.serial == 0);
   REQUIRE(!match_render().prepare(g->game, &view, &out));

   // Exercise a wrapped journal alongside the complete generated world.
   fw_surface_history_t *tracks = &live->level->tracks.marks;
   fw_surface_mark_t sole = tracks->marks[0];
   sole.tick = 1;
   for (unsigned i = 0; i < FW_SURFACE_MARKS; ++i)
   {
      sole.pressure = 1 + i % 255;
      tracks->marks[i] = sole;
   }
   tracks->serial = FW_SURFACE_MARKS + 1;
   sample = (fw_match_sample_t){0};
   gren_match_sample(&host, &sample);
   REQUIRE(!sample.failed && sample.world_bytes == FW_SHARED_BYTES + sizeof(*tracks));
   f.world_bytes = sample.world_bytes;
   REQUIRE(match_render().prepare(g->game, &view, &out));
   REQUIRE(!memcmp(&scene->level->tracks.marks, tracks, sizeof *tracks));
   *brush = PRINT_TYPES;
   REQUIRE(!match_render().prepare(g->game, &view, &out));
   REQUIRE(!memcmp(&scene->level->tracks.marks, tracks, sizeof *tracks));
   *brush = SOLE;
   puts("OBSERVE footstep spray, silent scuffs, release 9, full contact journal and rejected update");
   s->impacts[0] = (FallImpact){.serial = 1, .kind = FALL_BLAST, .radius = 1000};
   REQUIRE(fw_shared_encode(s, sample.world, sizeof sample.world));
   REQUIRE(!match_render().prepare(g->game, &view, &out));
   s->impacts[0] = (FallImpact){0};
   s->cues[0].effect.kind = FX_COUNT;
   REQUIRE(fw_shared_encode(s, sample.world, sizeof sample.world));
   REQUIRE(!match_render().prepare(g->game, &view, &out));
   REQUIRE(active_effects(scene, FX_TRACER) == COUNT(s->fx));
   legacy_frames(g, view);
   REQUIRE(match_render().prepare(g->game, &original, &out));
   REQUIRE(fw_particles_count(g->game->level) == particles && fw_decals_count(g->game->level) == marks);
   puts("OBSERVE live and cold render submissions, 240 paired session variations, inventory, shield and headless cues");
   clear_falls(live);
   fw_entity_registry_close(live->reg);
   fw_alloc_release(host.level);
   free(live);
}

// Count the recorded birth, including its smoke after the light expires.
// A current file must have no parallel game-side contact recording.
static unsigned muzzle_particles(App *g, fw_match_view_t view)
{
   const Simulation *s = g->matchScene->sim;
   REQUIRE(view.effects && !s->nextCue && !g->matchScene->legacyVisuals);
   for (unsigned i = 0; i < view.marker_count; ++i)
   {
      const fw_match_marker_t *m = view.markers + i;
      if (m->kind != MARK_SHOT || m->tick > view.frame->tick)
         continue;
      uint64_t age = view.frame->tick - m->tick;
      return age <= s->effectTick ? fw_particles_count_at(view.effects, s->effectTick - age, s->fx[0].b) : 0;
   }
   return 0;
}

// A valid container can still contain an incompatible generated payload.
// A rejected seek must leave the last good shot on screen, paused.
static bool checked_prepare(const fw_game_t *game, const fw_match_view_t *viewer, fw_match_scene_t *out)
{
   if (frame == 12 && viewer->frame->tick == viewer->info->last)
   {
      fw_match_frame_t truncated = *viewer->frame;
      truncated.world_bytes--;
      fw_match_view_t bad = *viewer;
      bad.frame = &truncated;
      return match_render().prepare(game, &bad, out);
   }
   return match_render().prepare(game, viewer, out);
}

// Check the submitted skins across camera switches, including shared review.
static void review_characters(const fw_scene_context_t *ctx, fw_scene_draw_t *out)
{
   const App *scene = ctx->state;
   REQUIRE(fw_replay_guard_begin(scene->reviewLevel));
   match_render().draw(ctx, out);
   REQUIRE(!fw_replay_guard_end());
   REQUIRE(out->level && out->level != scene->game->level);
   unsigned expected[AVATARS] = {0}, drawn[AVATARS] = {0};
   for (int i = 0; i < MAXP; ++i)
   {
      const Player *p = scene->sim->m.player + i;
      if (p->in && (scene->thirdPerson || i != scene->input.me))
         ++expected[p->avatar];
   }
   for (unsigned i = 0; i < out->model_batch_count; ++i)
   {
      const fw_model_batch_t *batch = out->models + i;
      for (int avatar = 0; avatar < AVATARS; ++avatar)
         if (batch->model == scene->animations[avatar].model)
            drawn[avatar] += batch->count;
   }
   for (int avatar = 0; avatar < AVATARS; ++avatar)
      REQUIRE(drawn[avatar] == expected[avatar]);
}

// Inspect what the renderer actually receives for the single-shot match.
static void review_draw(const fw_scene_context_t *ctx, fw_scene_draw_t *out)
{
   const App *scene = ctx->state;
   review_characters(ctx, out);
   unsigned lights = 0;
   for (unsigned i = 0; i < out->light_count; ++i)
   {
      const fw_light_t *l = out->lights + i;
      if (l->type == FW_LIGHT_POINT && l->radius == 3 && l->intensity == 1.3f && l->color.y == .62f)
         ++lights;
   }
   REQUIRE(lights == active_effects(scene, FX_MUZZLE));
   REQUIRE(!fw_particles_count(scene->game->level));
   // Frame 4 is a direct seek to the shot. Frame 10 returns after expiry.
   // Frame 11 is the same paused view with only the point light disabled.
   unsigned next = frame + 1;
   if (next == 4 || next == 10 || next == 11)
   {
      static fw_replay_observation_t first;
      fw_replay_observation_t sample = fw_replay_observe(&(fw_render_frame_t){.view = *ctx->view, .scene = *out});
      if (next == 4)
         first = sample;
      const char *diff = fw_replay_difference(&first, &sample);
      if (diff)
         fprintf(stderr, "Shot scene differs in %s at frame %u, tick %u\n", diff, next, scene->sim->now);
      REQUIRE(!diff && lights == 1);
      REQUIRE(out->particle_origin_count == 1 && out->level != scene->reviewLevel);
      REQUIRE(fw_particles_count_at(out->level, out->particle_origins->tick, out->particle_origins->world) == 9);
      if (next == 11)
      {
         fw_light_t *copy = fw_alloc_push_struct_array(ctx->frame, fw_light_t, out->light_count);
         REQUIRE(copy);
         memcpy(copy, out->lights, sizeof(*copy) * out->light_count);
         for (unsigned i = 0; i < out->light_count; i++)
            if (copy[i].type == FW_LIGHT_POINT && copy[i].radius == 3 && copy[i].intensity == 1.3f && copy[i].color.y == .62f)
               copy[i].intensity = 0;
         out->lights = copy;
      }
      fw_renderer_capture_next(scene->game->renderer, false);
   }
}

// Persist evidence outside the test profile, which is deleted on failure.
static void failed_image(const char *name, fw_frame_info_t info, const uint8_t *pixels, const uint8_t *other)
{
   const char *report = getenv("FW_CONTRACT_REPORT");
   char path[4096];
   if (!report || snprintf(path, sizeof path, "%s-%s.ppm", report, name) >= (int)sizeof path)
      return;
   FILE *file = fopen(path, "wb");
   if (!file)
      return;
   fprintf(file, "P6\n%u %u\n255\n", (unsigned)info.width, (unsigned)info.height);
   for (size_t i = 0; i < (size_t)info.width * info.height * 4; i += 4)
      for (unsigned c = 0; c < 3; c++)
         fputc(other ? abs(pixels[i+c] - other[i+c]) : pixels[i+c], file);
   fclose(file);
   fprintf(stderr, "Saved %s\n", path);
}

static void shot_pixels(fw_game_t *game, fw_frame_info_t info)
{
   static uint8_t *lit;
   static size_t capacity;
   if (frame != 4 && frame != 10 && frame != 11)
      return;
   size_t n = (size_t)info.width * info.height * 4;
   uint8_t *pixels = malloc(n);
   REQUIRE(pixels && n && fw_renderer_read_capture(game->renderer, info.width, info.height, pixels, n));
   if (frame == 4)
   {
      lit = pixels;
      capacity = n;
      return;
   }
   REQUIRE(capacity == n);
   size_t brighter = 0, different = 0;
   for (size_t i = 0; i < n; i += 4)
   {
      int delta = 0, total = 0;
      for (unsigned c = 0; c < 3; c++)
      {
         int d = lit[i+c] - pixels[i+c];
         delta += d;
         total += abs(d);
      }
      brighter += delta > 12;
      different += total > 12;
   }
   printf("OBSERVE Shot pixels frame %u: %zu brighter, %zu different of %zu\n", frame, brighter, different, n/4);
   if (frame == 10 ? different * 100 >= n/4 : brighter < 32)
   {
      fprintf(stderr, "Muzzle light, player 2, first person, tick %u\n", ((App *)game->state)->matchScene->sim->m.ticks);
      failed_image("reference", info, lit, NULL);
      failed_image("actual", info, pixels, NULL);
      failed_image("difference", info, lit, pixels);
   }
   // Allow minor quantization variance. A missing light must visibly darken the scene.
   if (frame == 10)
   {
      REQUIRE(different * 100 < n/4);
      memcpy(lit, pixels, n);
   }
   else
   {
      REQUIRE(brighter >= 32);
      free(lit);
      lit = NULL;
   }
   free(pixels);
}

static void network_frame(fw_game_t *game, fw_frame_info_t info)
{
   App *g = game->state;
   static unsigned presentations;
   REQUIRE(++presentations < 1800);
   // Advance the scripted assertions only when the requested scene is ready.
   if (g->opts.review && fw_game_match_view(game).quality == FW_MATCH_LOADING)
      return;
   ++frame;
   fw_game_replay_info_t r = fw_game_replay_info(game);
   REQUIRE(r.state != FW_REPLAY_DESYNC && r.state != FW_REPLAY_ERROR);
   if (!strcmp(mode, "host-interrupted"))
   {
      present_game(game, info);
      interrupted_room(g);
      return;
   }
   if (!strcmp(mode, "host-guest"))
   {
      guest_review(game, info);
      return;
   }
   if (g->opts.review)
   {
      shot_pixels(game, info);
      fw_match_view_t vwr = fw_game_match_view(g->game);
      const fw_match_info_t *match = vwr.info;
      REQUIRE(!g->net && !g->level->world && info.draws);
      App *scene = g->matchScene;
      REQUIRE(scene && scene != g);
      if (!strcmp(mode, "host-dedicated"))
      {
         REQUIRE(vwr.frame && vwr.frame->players && !fw_player_host(vwr.frame->players));
         REQUIRE(scene->sim->m.count == 1 && scene->sim->m.player[1].in);
         REQUIRE(vwr.frame->effect_bytes >= FW_MATCH_EFFECT_HEADER + FW_MATCH_CUE_HEADER);
         REQUIRE(vwr.mode == FW_MATCH_EYES && fw_match_player_slot(vwr.frame, vwr.target) == 1);
         REQUIRE(vwr.effects && fw_particles_count(vwr.effects) > 0 && !scene->legacyPools);
         puts("Dedicated replay follows the only participant");
         fw_game_exit(game, 0);
         return;
      }
      static uint64_t shot;
      static V muzzle;
      unsigned particles = vwr.paused ? muzzle_particles(g, vwr) : 0;
      unsigned flashes = active_effects(scene, FX_MUZZLE);
      static uint32_t shotId;
      static fw_audio_playback_t shotVoice;
      static fw_audio_playback_t air;
      REQUIRE(g->audio && g->reviewAudio.active);
      if (frame == 1)
      {
         REQUIRE(scene->sim->m.count == 2 && scene->sim->m.player[1].in);
         REQUIRE(vwr.paused && vwr.mode == FW_MATCH_EYES);
         REQUIRE(!g->reviewAudio.running && !g->wind && !g->bed);
         REQUIRE(!particles && !flashes);
         REQUIRE(!fw_decals_count(vwr.effects));
         REQUIRE(fw_game_match_seek(g->game, match->last));
      }
      if (frame == 2)
      {
         REQUIRE(scene->sim->m.phase == WIN);
         REQUIRE(fw_decals_count(vwr.effects) >= 2);
         REQUIRE(fw_particles_count(vwr.effects) > 1000 && vwr.frame->effect_bytes < 16 * 1024);
         const fw_ragdoll_snapshot_t *body = scene->sim->bodies;
         REQUIRE(body->count == LIMBS && fw_ragdoll_snapshot_valid(body));
         fw_model_instance_t instance = {0};
         REQUIRE(fw_ragdoll_snapshot_pose(body, character_rig(scene, scene->sim->m.player[0].avatar),
                                          game->frame, &instance));
         REQUIRE(!scene->level->downed[0].count);
         puts("Recovered solved survivor pose from hosted match without physics handles");
         REQUIRE(vwr.markers && vwr.marker_count >= 5);
         REQUIRE(fw_game_match_seek(g->game, match->first));
      }
      if (frame == 3)
      {
         REQUIRE(playing(scene) && vwr.frame->tick == match->first);
         REQUIRE(!fw_decals_count(vwr.effects));
         unsigned n = vwr.marker_count;
         const fw_match_marker_t *markers = vwr.markers;
         unsigned i = 0;
         while (i < n && markers[i].kind != MARK_SHOT)
            i++;
         REQUIRE(i < n && markers[i].actor == 2 && fw_game_match_seek(g->game, markers[i].tick));
         shot = markers[i].tick;
         REQUIRE(fw_game_tap_key(game, FW_KEY_TAB));
      }
      if (frame == 4)
      {
         REQUIRE(vwr.target == 2 && scene->input.me == 1 && self(scene)->kick > .14f);
         REQUIRE(vwr.paused && !g->reviewAudio.running && !g->wind && !g->bed);
         REQUIRE(vwr.frame->effect_bytes > FW_MATCH_EFFECT_HEADER);
         shotId = sound_id(scene->sim->fx[0].sound);
         shotVoice = fw_game_effect_playback(game, shotId);
         REQUIRE(shotId && shotVoice && fw_audio_playing(g->audio, shotVoice));
         REQUIRE(len(sub(g->reviewAudio.listener, vwr.camera.eye)) < .001f);
         REQUIRE(particles == 9 && flashes == 1);
         muzzle = scene->sim->fx[0].a;
         REQUIRE(len(sub(muzzle, vwr.camera.eye)) < 1.5f);
         REQUIRE(fw_game_tap_key(game, FW_KEY_SPACE));
      }
      if (frame == 5)
      {
         REQUIRE(!vwr.paused && self(scene)->kick > 0 && self(scene)->kick < .14f);
         REQUIRE(g->reviewAudio.running && fw_game_effect_playback(game, shotId) == shotVoice);
         REQUIRE(fw_audio_playing(g->audio, g->wind) && fw_audio_playing(g->audio, g->bed));
         REQUIRE(len(sub(g->reviewAudio.listener, vwr.camera.eye)) < .001f);
         air = g->wind;
         REQUIRE(fw_game_tap_key(game, FW_KEY_SPACE));
      }
      if (frame == 6)
      {
         REQUIRE(vwr.paused && !g->reviewAudio.running && !g->wind && !g->bed);
         REQUIRE(!fw_audio_playing(g->audio, air));
         REQUIRE(fw_game_match_seek(game, shot + 6));
      }
      if (frame == 7)
      {
         REQUIRE(vwr.paused && particles == 4 && !flashes);
         REQUIRE(fw_game_match_seek(game, shot + MUZZLE_TICKS - 1));
      }
      if (frame == 8)
      {
         REQUIRE(particles == 4 && !flashes);
         REQUIRE(fw_game_match_seek(game, shot + MUZZLE_TICKS));
      }
      if (frame == 9)
      {
         REQUIRE(!particles && !flashes);
         REQUIRE(fw_game_match_seek(game, shot));
      }
      if (frame == 10 || frame == 11)
      {
         REQUIRE(vwr.paused && particles == 9 && flashes == 1);
         REQUIRE(len(sub(muzzle, scene->sim->fx[0].a)) < .001f);
         fw_audio_playback_t voice = fw_game_effect_playback(game, shotId);
         REQUIRE(voice && (frame == 10 ? voice != shotVoice : voice == shotVoice));
         shotVoice = voice;
         if (frame == 11)
            REQUIRE(fw_game_tap_key(game, FW_KEY_C));
      }
      if (frame == 12)
      {
         REQUIRE(vwr.mode == FW_MATCH_FREE && particles == 9 && flashes == 1);
         REQUIRE(fw_game_effect_playback(game, shotId) == shotVoice);
         REQUIRE(len(sub(scene->sim->fx[0].a, scene->sim->fx[0].b)) < .001f);
         compare_effects(g, vwr);
         puts("Matched all live effect kinds, ambient particles, decals, robot attacks and camera feedback");
         REQUIRE(fw_game_match_seek(game, match->last));
      }
      if (frame == 13)
      {
         REQUIRE(vwr.paused && vwr.frame->tick == shot && vwr.error == FW_MATCH_FORMAT);
         REQUIRE(flashes == 1 && particles == 9);
         puts("Match viewer verified seeks, bad-frame recovery, muzzle flash, smoke, lighting, recoil, positional audio and pause");
         fw_game_exit(game, 0);
      }
      return;
   }
   if (g->opts.hostViewer)
   {
      if (frame == 6)
      {
         REQUIRE(fw_game_replay_seek(game, 0));
         REQUIRE(fw_game_replay_seek(game, 3));
      }
      if (r.state == FW_REPLAY_FINISHED)
      {
         REQUIRE(r.ticks >= 10);
         if (!g->opts.recover)
            REQUIRE(g->sim->m.purchases == 1 && g->sim->m.upgrades == 1);
         else
            REQUIRE(r.ticks == 17);
         printf("Offline host verified %llu intervals, phase=%d\n", (unsigned long long)r.ticks, g->sim->m.phase);
         fw_game_exit(game, 0);
      }
      else
         REQUIRE(r.state == FW_REPLAY_PLAYING);
      return;
   }
   present_game(game, info);
   if (!strcmp(mode, "host-results"))
   {
      match_results(g);
      return;
   }
   fw_record_status_t st = fw_game_record_status(game);
   REQUIRE(st.permitted && st.automatic && st.peak <= st.limit && st.limit == (128u << 20));
   Match *m = &g->sim->m;
   if (frame == 1 || m->ticks == 2 || frame % 60 == 0)
      printf("Host frame %d level=%zu used=%zu peak=%zu retained=%llu\n", frame, fw_alloc_pos(game->level),
             st.used, st.peak, (unsigned long long)(st.end-st.first));
   if (m->phase == LOBBY && m->player[1].ready)
      REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
   if (m->phase == PREP && m->ticks == 2)
   {
      REQUIRE(st.match_id && m->count == 2);
      REQUIRE(fw_game_external_event(game, 100, NULL, 0));
   }
   if (m->phase == WAVE && m->ticks > 30 && m->player[1].shots == 1 && !m->debug &&
       st.end % FW_TICK_RATE == FW_TICK_RATE - 1)
   {
      REQUIRE(fw_game_external_event(game, 102, NULL, 0));
      g->readyRun = st.end + 1;
   }
   if (m->phase == WAVE && g->readyRun && st.end == g->readyRun + FW_TICK_RATE + 4)
   {
      REQUIRE(m->purchases == 1 && m->upgrades == 1);
      const fw_ragdoll_actor_t *actor = g->level->downed;
      const fw_ragdoll_rig_t *rig = character_rig(g, m->player[0].avatar);
      const fw_ragdoll_snapshot_t *body = g->sim->bodies;
      REQUIRE(body->count == LIMBS && actor->bones == body->bones);
      fw_model_instance_t a = {0}, b = {0};
      fw_pose_t *physical = fw_ragdoll_actor_pose(actor, rig, g->reg, 1, game->frame, &a);
      fw_pose_t *recorded = fw_ragdoll_snapshot_pose(body, rig, game->frame, &b);
      REQUIRE(physical && recorded);
      for (unsigned j = 0; j < actor->bones; ++j)
         for (int axis = 0; axis < 4; ++axis)
         {
            V pt = v(axis == 1, axis == 2, axis == 3), x, y;
            REQUIRE(fw_pose_point_world(physical, j, pt, &x) && fw_pose_point_world(recorded, j, pt, &y));
            REQUIRE(len(sub(x, y)) < .00001f);
         }
      REQUIRE(g->input.host.input[1] && st.manual && !st.exporting);
      REQUIRE(fw_game_replay_save(game, 1, NULL));
      REQUIRE(fw_game_external_event(game, 101, NULL, 0));
   }
   if (m->phase == WIN && !st.exporting && frame > 1)
   {
      REQUIRE(!st.export_failed && st.saved_ticks && !st.match_id);
      REQUIRE(fw_game_match_view(g->game).available && !fw_game_rewind_info(game).capacity);
      if (!g->checks)
      {
         REQUIRE(g->input.menu == RESULTS && !fw_game_match_view(game).active);
         REQUIRE(m->player[1].joined && m->player[1].shots == 1);
         if (fw_game_match_view(game).can_open)
         {
            open_results_replay(g);
            g->checks = -1;
         }
         return;
      }
      if (g->checks == -1 && review_scene(g))
      {
         fw_match_view_t vwr = fw_game_match_view(g->game);
         REQUIRE(review_scene(g)->sim->m.phase == PREP && g->sim->m.phase == WIN);
         REQUIRE(vwr.paused && vwr.mode == FW_MATCH_EYES && vwr.target == 1);
         REQUIRE(vwr.frame->tick == vwr.info->first);
         const char *path = getenv("GREN_REVIEW_DONE");
         unsigned count;
         const fw_match_favorite_t *stars = fw_game_match_favorites(game, &count);
         if (path && !count)
            REQUIRE(fw_game_match_add_favorite(game, vwr.info->first));
         FILE *done = path ? fopen(path, "r") : NULL;
         if (path && !done)
            return;
         if (done)
         {
            fclose(done);
            REQUIRE(count == 2 && !stars[1].mine && stars[1].color == 0x67d9f7ff);
            const fw_player_t *guest = fw_player_at(vwr.frame->players, 1);
            REQUIRE(guest && stars[1].author == guest->id && !strcmp(stars[1].name, fw_name_text(&guest->name)));
         }
         REQUIRE(fw_game_tap_key(game, FW_KEY_ESCAPE));
         g->checks = 1;
      }
      if (g->checks < 1 || fw_game_match_view(g->game).active)
         return;
      if (!g->testStart)
      {
         REQUIRE(fw_game_match_view(game).can_open && fw_net_replay_review_active(g->net));
         fw_game_match_end_review(game);
         g->testStart = frame;
      }
      REQUIRE(!fw_net_replay_review_active(g->net) && g->input.menu == RESULTS);
      REQUIRE(m->player[1].joined && m->player[1].shots == 1);
      if (frame - g->testStart > 45)
      {
         REQUIRE(fw_game_replay_stop(game));
         REQUIRE(fw_game_record_status(game).automatic);
         fw_game_exit(game, 0);
      }
   }
}

static void (*name_overlay)(fw_game_t *, const fw_view_t *, const fw_scene_draw_t *, fw_frame_overlay_t *);

// Draw the same slot at maximum label size, once healthy and once downed.
// Compare the submitted glyphs with an independent label in the same atlas.
static void check_teammate_label(App *g, bool down)
{
   fw_ui_canvas_t room = g->ui, expected = {0};
   Player *mate = &g->sim->m.player[1];
   Player saved = *mate;
   mate->pos = v(0, 0, -6);
   mate->hp = down ? 0 : 1;
   fw_view_t view = fw_game_view(g->game, (fw_camera_t){.eye = {0, 1, 0}});
   fw_frame_overlay_t out = {0};
   combat_overlay(g, &view, &out);
   fw_game_ui_begin(g->game, &expected);
   if (down)
      fw_ui_text(&expected, 0, 0, FW_UI_HEADING, 30, 0, 0xffffffff, "02   REVIVE");
   else
      REQUIRE(fw_ui_name(&expected, (fw_ui_rect_t){0, 0, 540, 42}, 30, .5f, 0xffffffff,
                         "02   Player 2"));
   REQUIRE(expected.count && out.ui && out.ui->count >= expected.count);
   for (unsigned j = 0; j < expected.count; ++j)
   {
      const fw_ui_quad_t *q = &out.ui->quads[j], *ref = &expected.quads[j];
      REQUIRE(!memcmp(&q->uv, &ref->uv, sizeof q->uv) && q->rect.w == ref->rect.w && q->rect.h == ref->rect.h);
      REQUIRE(q->rect.x >= 0 && q->rect.x + q->rect.w <= room.width);
   }
   *mate = saved;
   g->ui = room;
}

static void capture_names(fw_game_t *game, const fw_view_t *view, const fw_scene_draw_t *scene, fw_frame_overlay_t *out)
{
   name_overlay(game, view, scene, out);
   if (!strcmp(mode, "names-roster") && (frame == 3 || frame == 4))
      check_teammate_label(game->state, frame == 4);
   if (getenv("GREN_NAME_CAPTURE") && frame == 4)
      fw_renderer_capture_next(game->renderer, true);
}

static void name_test(fw_game_t *game, fw_frame_info_t info)
{
   App *g = game->state;
   const char *chosen = "山田🔥";
   const char *draft = g->nameDraft.text ? g->nameDraft.text : "";
   if (frame == 5 && getenv("GREN_NAME_CAPTURE"))
   {
      SDL_Surface *image = SDL_CreateSurface(info.width, info.height, SDL_PIXELFORMAT_RGBA32);
      REQUIRE(image && fw_renderer_read_capture(game->renderer, info.width, info.height, image->pixels, image->pitch * info.height));
      REQUIRE(SDL_SavePNG(image, getenv("GREN_NAME_CAPTURE")));
      SDL_DestroySurface(image);
   }
   if (!strcmp(mode, "names-roster"))
   {
      if (frame == 1)
      {
         REQUIRE(fw_window_set_mode(game->window, (fw_window_size_t){680, 720}, false));
         g->nameSize = 2;
         static const char *labels[] = {"山田🔥", "Ольга", "ليلى", "किरण", "André🎮", "[Clan]👩🏽‍🚀",
            "Maximilian the Extraordinary", "A", "Zoë", "12345678901234567890123456789012"};
         REQUIRE(fw_player_set_name(&g->input.players, 0, labels[0]));
         for (int i = 1; i < MAXP; ++i)
         {
            REQUIRE(fw_players_add_bot(&g->input.players, labels[i]));
            // Model nine guest seats without creating nine network processes.
            g->input.players.roster.slots[i].flags = 0;
            g->sim->m.player[i] = (Player){.in = 1, .joined = 1, .ready = i % 2};
         }
         go(g, ROOM);
      }
      if (frame == 6)
      {
         REQUIRE(g->ui.width <= 700 && g->ui.count > 0 && g->ui.count < g->ui.capacity);
         // Results preserve the departed occupant even if a new player
         // gets the same slot before the next publication.
         REQUIRE(crew_lobby(g, false).players == MAXP);
         fw_player_t left = g->sim->roster.slots[2];
         g->input.players.roster.slots[2].flags = FW_PLAYER_BOT;
         REQUIRE(left.id && fw_players_remove_bot(&g->input.players, left.id));
         const fw_player_t *next = fw_players_add_bot(&g->input.players, "Successor");
         REQUIRE(next && next->slot == 2 && next->id != left.id);
         g->sim->m.phase = WIN;
         publish_roster(g);
         REQUIRE(g->sim->roster.slots[2].id == left.id);
         REQUIRE(!strcmp(fw_name_text(&g->sim->roster.slots[2].name), "ليلى"));
         g->sim->m.phase = LOBBY;
         publish_roster(g);
         REQUIRE(g->sim->roster.slots[2].id == next->id);
         fw_game_exit(game, 0);
      }
      return;
   }
   if (!strcmp(mode, "names-review"))
   {
      if (frame == 6)
      {
         fw_match_view_t view = fw_game_match_view(game);
         REQUIRE(view.active && view.frame && g->matchScene);
         const fw_player_t *host = fw_player_host(&g->matchScene->sim->roster);
         REQUIRE(host && !strcmp(fw_name_text(&host->name), getenv("GREN_EXPECT_NAME")));
         fw_game_exit(game, 0);
      }
      return;
   }
   if (!strcmp(mode, "names-retry"))
   {
      if (g->nameRefused && g->input.menu == JOIN && !strcmp(draft, "NOVA"))
      {
         if (g->opts.connect)
            REQUIRE(!strcmp(g->opts.connect, "127.0.0.1"));
         else
            REQUIRE(g->opts.code && !strcmp(g->code, getenv("GREN_EXPECT_NAME")));
         REQUIRE(!g->nameSaved && !g->net);
         REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = "🔥"}));
         REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
      }
      if (g->connected && g->nameSaved)
      {
         REQUIRE(g->nameRefused && g->guest);
         const fw_player_t *p = fw_player_local(&g->input.players);
         REQUIRE(p && !strcmp(fw_name_text(&p->name), "NOVA🔥"));
         fw_game_exit(game, 0);
      }
      return;
   }
   if (!strcmp(mode, "names-host"))
   {
      if (transitions == 1)
      {
         REQUIRE(!g->net && g->input.menu == JOIN);
         if (frame == 2)
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
         if (frame == 3)
         {
            REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = "Nova"}));
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
         }
      }
      else
      {
         REQUIRE(g->net && !g->guest && g->input.menu == ROOM);
         REQUIRE(!strcmp(fw_name_text(&fw_player_host(&g->input.players.roster)->name), "Nova"));
         if (g->nameSaved)
            fw_game_exit(game, 0);
      }
      return;
   }
   if (!strcmp(mode, "names-invalid"))
   {
      REQUIRE(g->input.menu == JOIN && !g->net && !strcmp(draft, "!!!"));
      if (frame == 1)
         REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
      if (frame == 3)
         fw_game_exit(game, 0);
      return;
   }
   if (!strcmp(mode, "names-code"))
   {
      REQUIRE(g->input.menu == JOIN && !g->net && !strcmp(g->code, "ABCD"));
      if (frame == 1)
         REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
      if (frame == 2)
      {
         REQUIRE(!*draft);
         REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = "André👩🏽‍🚀"}));
      }
      if (frame == 6)
      {
         REQUIRE(!strcmp(draft, "André👩🏽‍🚀"));
         REQUIRE(fw_name_set(&g->input.chosen, draft, strlen(draft)));
         name_entry(g, true);
         REQUIRE(g->nameRefused && !strcmp(g->code, "ABCD"));
         REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
      }
      if (frame == 7)
         fw_game_exit(game, 0);
      return;
   }
   if (frame == 2)
      REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
   if (frame == 3)
   {
      REQUIRE(g->input.menu == JOIN && !g->net);
      if (!strcmp(mode, "names-prefill"))
      {
         REQUIRE(!strcmp(draft, chosen));
         REQUIRE(fw_game_tap_key(game, FW_KEY_BACKSPACE));
         REQUIRE(fw_game_tap_key(game, FW_KEY_ESCAPE));
      }
      else
      {
         REQUIRE(!*draft);
         REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = "!!!"}));
         REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
      }
   }
   if (frame == 4)
   {
      if (!strcmp(mode, "names-prefill"))
      {
         REQUIRE(g->input.menu == HOME);
         fw_game_exit(game, 0);
         return;
      }
      REQUIRE(g->input.menu == JOIN && !strcmp(draft, "!!!"));
      for (unsigned i = 0; i < 3; ++i)
         REQUIRE(fw_game_tap_key(game, FW_KEY_BACKSPACE));
      REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TEXT, .text = chosen}));
   }
   if (frame == 5)
   {
      REQUIRE(!strcmp(draft, chosen));
      REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
   }
   if (frame == 7)
   {
      REQUIRE(g->input.menu == ROOM && !strcmp(fw_name_text(&g->input.chosen), chosen));
      g->input.local.avatar = 2;
   }
   if (frame == 10)
   {
      REQUIRE(!strcmp(fw_name_text(&fw_player_host(&g->input.players.roster)->name), chosen));
      REQUIRE(!strcmp(fw_name_text(&fw_player_host(&g->sim->roster)->name), chosen));
      fw_game_exit(game, 0);
   }
}

static void presented(fw_game_t *game, fw_frame_info_t info)
{
   if (!strncmp(mode, "host-", 5))
   {
      network_frame(game, info);
      return;
   }
   App *g = game->state;
   int before = g->charactersReady;
   if (!frame && g->opts.offline && !g->opts.solo)
      REQUIRE(!before && !g->charactersQueued && info.draws && !info.skinned_visible);
   present_game(game, info);
   REQUIRE(g->charactersReady - before <= 1);
   REQUIRE(g->charactersQueued - g->charactersReady <= 3);
   Simulation *s = g->sim;
   fw_game_replay_info_t r = fw_game_replay_info(game);
   REQUIRE(++frame < 1200);
   if (!strncmp(mode, "names-", 6))
   {
      name_test(game, info);
      return;
   }
   if (!strcmp(mode, "solo-verify"))
   {
      REQUIRE(!fw_game_match_view(g->game).active && !g->net);
      if (frame == 1)
         REQUIRE(fw_game_replay_play(game, NULL));
      else if (r.state == FW_REPLAY_FINISHED)
      {
         REQUIRE(s->m.run == 3 && s->m.phase == WIN && g->input.menu == RESULTS);
         puts("Verified private playback across solo reviews without starting another review");
         fw_game_exit(game, 0);
      }
      else
         REQUIRE(r.state == FW_REPLAY_PLAYING);
      return;
   }
   if (!strcmp(mode, "solo-results") || !strcmp(mode, "solo-rewind"))
   {
      REQUIRE(g->opts.offline && fw_game_match_view(game).available);
      match_results(g);
      return;
   }
   if (!strcmp(mode, "bindings"))
   {
      switch (frame)
      {
         case 1: REQUIRE(fw_game_click(game, 170, 501)); break;
         case 2: REQUIRE(g->input.menu == OPTIONS); REQUIRE(fw_game_click(game, 610, 575)); break;
         case 3: REQUIRE(g->editing); REQUIRE(fw_game_click(game, 630, 151)); break;
         case 4: REQUIRE(fw_bindings_listening(game->input)); REQUIRE(fw_game_tap_key(game, FW_KEY_D)); break;
         case 5:
            REQUIRE(fw_bindings_listening(game->input) && *fw_bindings_message(game->input));
            REQUIRE(fw_game_tap_key(game, FW_KEY_Z));
            break;
         case 6: REQUIRE(fw_game_click(game, 820, 151)); break;
         case 7: REQUIRE(fw_game_tap_key(game, FW_KEY_X)); break;
         case 8: REQUIRE(fw_game_click(game, 815, 645)); break;
         case 9:
            REQUIRE(!g->editing && fw_bindings_get(game->input, MOVE_AHEAD, false)->key == FW_KEY_Z);
            fw_game_exit(game, 0);
            break;
      }
      return;
   }
   if (!strcmp(mode, "rewind-play") || !strcmp(mode, "rewind-clip"))
   {
      if (frame == 2)
      {
         char path[1100];
         snprintf(path, sizeof path, "%s.clip.replay", g->opts.history);
         REQUIRE(fw_game_replay_play(game, !strcmp(mode, "rewind-clip") ? path : NULL));
      }
      if (frame > 2)
      {
         REQUIRE(r.state != FW_REPLAY_DESYNC && r.state != FW_REPLAY_ERROR);
         if (r.state == FW_REPLAY_FINISHED)
         {
            REQUIRE(self(g)->shots == 1 && s->impactSerial && s->impacts[0].kind == FALL_BLAST);
            puts(!strcmp(mode, "rewind-clip") ? "PASS post-branch clip" : "PASS pre-branch replay under different bindings");
            fw_game_exit(game, 0);
         }
      }
      return;
   }
   if (!strcmp(mode, "rewind"))
   {
      fw_game_rewind_info_t h = fw_game_rewind_info(game);
      fw_record_status_t st = fw_game_record_status(game);
      REQUIRE(h.capacity == 40u << 20 && st.limit == 128u << 20 && st.peak <= st.limit);
      static uint64_t round;
      if (frame == 2)
         round = st.match_id;
      if (frame >= 2)
         REQUIRE(round && st.match_id == round && !fw_game_match_view(game).active);
      REQUIRE(r.state != FW_REPLAY_ERROR && r.state != FW_REPLAY_DESYNC);
      static unsigned tick;
      switch (frame)
      {
         case 2:
            printf("Rewind level=%zu image=%zu worker=%zu record=%zu used=%zu\n",
                   fw_alloc_pos(game->level), h.image_bytes, h.worker_bytes, r.image_bytes, st.used);
            REQUIRE(st.automatic && fw_game_replay_record(game, NULL));
            REQUIRE(fw_bindings_get(game->input, MOVE_AHEAD, false)->alternate == FW_KEY_X);
            key(game, FW_KEY_W, true);
            break;
         case 3: REQUIRE(!g->input.buttons[MOVE_AHEAD]); key(game, FW_KEY_W, false); key(game, FW_KEY_Z, true); break;
         case 4: REQUIRE(g->input.buttons[MOVE_AHEAD]); key(game, FW_KEY_X, true); key(game, FW_KEY_Z, false); break;
         case 5: REQUIRE(g->input.buttons[MOVE_AHEAD]); key(game, FW_KEY_X, false); break;
         case 6:
            REQUIRE(!g->input.buttons[MOVE_AHEAD]);
            REQUIRE(fw_game_press(game, MOVE_AHEAD));
            break;
         case 7:
            REQUIRE(g->input.buttons[MOVE_AHEAD] && fw_game_action_down(game, MOVE_AHEAD));
            key(game, FW_KEY_X, true);
            REQUIRE(fw_game_release(game, MOVE_AHEAD));
            break;
         case 8:
            REQUIRE(g->input.buttons[MOVE_AHEAD] && fw_game_action_down(game, MOVE_AHEAD));
            key(game, FW_KEY_X, false);
            break;
         case 9: REQUIRE(!g->input.buttons[MOVE_AHEAD] && !fw_game_action_down(game, MOVE_AHEAD)); break;
         case 15:
            REQUIRE(fw_game_external_event(game, 105, NULL, 0));
            REQUIRE(fw_game_tap(game, FIRE_GUN));
            break;
         case 18: REQUIRE(fw_game_tap(game, RELOAD_GUN)); break;
         case 20:
            printf("Rewind image=%zu worker=%zu ticks=%u history=%zu\n", h.image_bytes, h.worker_bytes, h.ticks, h.history_bytes);
            REQUIRE(self(g)->shots == 1 && self(g)->load > 0 && h.ticks >= 10);
            tick = s->now;
            key(game, FW_KEY_BACKSPACE, true);
            break;
         case 26:
            REQUIRE(h.active && s->now == tick - 6 && self(g)->shots == 0);
            REQUIRE(!s->impacts[0].serial && !g->fallen.id[0].value);
            verify_furniture(g);
            key(game, FW_KEY_TAB, true);
            break;
         case 29:
         {
            REQUIRE(h.active && s->now == tick - 3 && self(g)->shots == 1 && !self(g)->load);
            V restored;
            REQUIRE(fw_ragdoll_center(g->fallen.scene, g->fallen.id[0], &restored));
            REQUIRE(s->m.ticks == blastTick && len(sub(restored, robotAtBlast)) < .0001f);
            REQUIRE(len(sub(s->m.prop[1].pos, chairAtBlast)) < .0001f);
            puts("PASS grenade kill, robot and chair positions across backward and forward rewind");
            key(game, FW_KEY_TAB, false);
            key(game, FW_KEY_BACKSPACE, false);
            break;
         }
         case 30: REQUIRE(!h.active && s->now == tick - 2 && self(g)->shots == 1); break;
         case 41: REQUIRE(!st.manual && st.automatic && st.end > st.first); break;
         case 42: key(game, FW_KEY_Z, true); break;
         case 45: REQUIRE(g->input.buttons[MOVE_AHEAD]); tick = s->now; REQUIRE(fw_game_tap_key(game, FW_KEY_F12)); break;
         case 46: REQUIRE(!g->lighting.open && !g->input.buttons[MOVE_AHEAD] && s->now >= tick && s->now <= tick + 1); break;
         case 55: REQUIRE(!g->lighting.open && s->now > tick && st.automatic); break;
         case 265:
            printf("Post-branch history %llu intervals, rewind %u ticks, %zu bytes\n",
                   (unsigned long long)(st.end - st.first), h.ticks, h.history_bytes);
            REQUIRE(h.ticks >= 150 && st.end > st.first && fw_game_replay_save(game, 0, NULL));
            break;
      }
      if (frame > 265 && !st.exporting)
      {
         REQUIRE(!st.export_failed && st.saved_ticks);
         fw_game_exit(game, 0);
      }
      return;
   }
   if (!strcmp(mode, "history") || !strcmp(mode, "opted-out"))
   {
      bool enabled = !strcmp(mode, "history");
      fw_record_status_t status = fw_game_record_status(game);
      REQUIRE(status.permitted && status.peak <= status.limit);
      if (frame == 1)
      {
         REQUIRE(status.automatic == enabled);
         key(game, FW_KEY_Z, true);  // Excluded key must not enter a checkpoint.
         REQUIRE(fw_game_click(game, 110, 32));
      }
      if (frame == 2)
      {
         REQUIRE(g->input.menu == HOME && !memcmp(g->input.buttons, (bool[GAME_BUTTONS]){0}, GAME_BUTTONS));
         key(game, FW_KEY_Z, false);
         REQUIRE(fw_game_record_automatic(game, !enabled));
      }
      if (frame == 3)
      {
         REQUIRE(status.automatic != enabled);
         REQUIRE(fw_game_replay_record(game, NULL));
      }
      if (frame == 6)
      {
         REQUIRE(status.manual);
         REQUIRE(fw_game_replay_save(game, 30, NULL));
      }
      if (frame > 6 && !status.exporting)
      {
         REQUIRE(status.saved_ticks && !status.export_failed);
         if (status.manual)
            REQUIRE(fw_game_replay_stop(game));
         else
         {
            REQUIRE(status.automatic != enabled);
            fw_game_exit(game, 0);
         }
      }
      return;
   }
   if (!strcmp(mode, "switch"))
   {
      // Open the join screen without connecting, then return to a new
      // local session on the same display and start solo from the menu.
      if (frame == 4)
      {
         if (transitions == 1)
         {
            REQUIRE(g->opts.offline && g->input.menu == HOME);
            REQUIRE(fw_game_tap_key(game, FW_KEY_DOWN));
            REQUIRE(fw_game_tap_key(game, FW_KEY_DOWN));
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
         }
         else if (transitions == 2)
         {
            REQUIRE(!g->opts.offline && g->opts.joinMenu && g->input.menu == JOIN);
            REQUIRE(!fw_game_record_status(game).permitted && !fw_game_record_status(game).used);
            REQUIRE(fw_game_tap_key(game, FW_KEY_ESCAPE));
         }
         else
         {
            REQUIRE(transitions == 3 && g->opts.offline && g->input.menu == HOME);
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
         }
      }
      if (frame == 5 || frame == 9)
      {
         REQUIRE(g->input.menu == JOIN);
         REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
      }
      if (frame == 6)
      {
         REQUIRE(g->input.menu == ROOM);
         REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
      }
      if (frame == 7)
      {
         REQUIRE(g->startWhenReady && !playing(g));
         REQUIRE(fw_game_tap_key(game, FW_KEY_ESCAPE));
      }
      if (frame == 8)
      {
         REQUIRE(g->input.menu == HOME && !g->startWhenReady);
         REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
      }
      if (frame == 10)
         REQUIRE(fw_game_click(game, 900, 300));
      if (frame == 12)
      {
         REQUIRE(g->input.menu == WARDROBE && g->charactersReady < CHARACTER_COUNT);
         REQUIRE(fw_game_tap_key(game, FW_KEY_ESCAPE));
      }
      if (frame == 13)
      {
         REQUIRE(g->input.menu == ROOM);
         REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
      }
      if (playing(g))
      {
         REQUIRE(g->input.menu == GAME && g->charactersReady == CHARACTER_COUNT && !g->startWhenReady);
         fw_game_exit(game, 0);
      }
      return;
   }
   if (!strcmp(mode, "crash"))
   {
      REQUIRE(r.state == FW_REPLAY_RECORDING && r.memory_limit);
      if (frame == 2 || frame == 3 || frame == 5)
         REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
      if (playing(g) && s->m.ticks == 3)
      {
         REQUIRE(g->input.menu == GAME && g->charactersReady == CHARACTER_COUNT);
         REQUIRE(fw_game_tap(game, FIRE_GUN));
      }
      return;
   }
   static uint64_t before_load;
   if (frame == 8 && !strcmp(mode, "record"))
   {
      uint64_t restored = fw_game_record_status(game).match_id;
      REQUIRE(restored && restored != before_load && !fw_game_match_view(game).active);
   }
   if (frame == 7)
   {
      if (!strcmp(mode, "record"))
      {
         REQUIRE(playing(g));
         verify_furniture(g);
         // Rotate a match before capture. The same registry must be reusable.
         Id sky = s->grid.sky, oldPlayer = s->pawn[0], oldBot = s->botId[0], oldATV = s->atv;
         Id oldMatch = g->level->match;
         grid_set_stage(g, POWER_BREAKER);
         verify_grid(g, false);
         lobby(g);
         verify_grid(g, true);
         REQUIRE(g->sim->grid.sky.value == sky.value);
         REQUIRE(!fw_entity_find_authored(g->reg, (fw_placement_id_t){1}, g->map->propIds[0]).value);
         start(g);
         verify_furniture(g);
         const int controls = CONTROL_EYE + g->map->eyeCount;
         const int matchEntities = 3; // Player, ATV and shared graph progress.
         REQUIRE(playing(g) && fw_entity_registry_available(g->reg) ==
                 ENTITY_CAPACITY - g->level->lodge.fixedCount - controls - PROPS - ENEMIES - matchEntities - LIGHT_ENTITIES);
         REQUIRE(!fw_entity_lookup(g->reg, oldMatch).object);
         REQUIRE(fw_entity_lookup(g->reg, g->level->match).kind == ENTITY_MATCH);
         REQUIRE(!fw_entity_lookup(g->reg, oldPlayer).object && !fw_entity_lookup(g->reg, oldBot).object);
         REQUIRE(!fw_entity_lookup(g->reg, oldATV).object);
         REQUIRE(drop_item(g, equip(APPLE), v(4, .5, 2), ZERO, 0, false));
         REQUIRE(fire_round(g, (Round){.pos = {0, 1, 1}, .dir = {0, 1, 0}, .left = 1, .gun = PISTOL}));
         set_area(g, 0, (Field){.type = SMOKE, .pos = {5, .4, 2}, .time = 7, .serial = spawn_serial(g)});
         Id drop = s->pool.drops[0], shot = s->pool.shots[0], area = s->pool.fields[0];
         verify_match(g, drop, shot, area);
         s->m.ticks = 315;
         grid_set_stage(g, POWER_BREAKER);
         grid_set_stage(g, POWER_GENERATOR);
         REQUIRE(fw_game_quicksave(game));
         unsigned tick = s->now;
         set_round(g, 0, (Round){0});
         set_drop(g, 0, (Drop){0});
         set_area(g, 0, (Field){0});
         drain_removals(g);
         REQUIRE(!fw_entity_lookup(g->reg, shot).object && !fw_entity_lookup(g->reg, area).object);
         grid_set_stage(g, POWER_RESTORED);
         verify_grid(g, true);
         before_load = fw_game_record_status(game).match_id;
         REQUIRE(before_load && fw_game_quickload(game));
         REQUIRE(!fw_game_record_status(game).match_id && !fw_game_match_view(game).active);
         REQUIRE(g->sim->now == tick && g->sim->m.power == POWER_GENERATOR && g->sim->m.powerTick == 315);
         verify_grid(g, false);
         verify_match(g, drop, shot, area);
         fw_alloc_t *old = game->level;
         REQUIRE(fw_game_reallocate_world(game, fw_alloc_reserved(old)) && old != game->level);
         REQUIRE(g->sim == fw_world_root(game->level) && g->reg == game->entities);
         verify_furniture(g);
         verify_grid(g, false);
         verify_match(g, drop, shot, area);
         // Record the real automatic outage and play it through in a fresh process.
         g->sim->m.ticks = 290;
         grid_set_stage(g, POWER_MAINS);
         verify_grid(g, true);
         begin_wave(g);
         command(game, "replay record");
      }
      else
         command(game, !strcmp(mode, "recover") ? "replay crash" : "replay play");
      return;
   }
   if (frame < 8)
      return;
   if (!strcmp(mode, "reject"))
   {
      REQUIRE(r.state == FW_REPLAY_ERROR && s->m.phase == PREP && playing(g));
      fw_game_exit(game, 0);
      return;
   }
   REQUIRE(r.state != FW_REPLAY_ERROR && r.state != FW_REPLAY_DESYNC);
   if (!strcmp(mode, "record"))
   {
      if (frame < 46)
         REQUIRE(r.state == FW_REPLAY_RECORDING);
      if (frame == 10)
         REQUIRE(fw_game_press(game, MOVE_AHEAD));
      if (frame == 12)
         REQUIRE(fw_game_tap(game, FIRE_GUN));
      if (frame == 16)
         REQUIRE(fw_game_release(game, MOVE_AHEAD));
      if (frame == 18)
         REQUIRE(fw_game_tap_key(game, FW_KEY_ESCAPE));
      if (frame == 21)
      {
         REQUIRE(g->input.menu == PAUSE);
         REQUIRE(fw_game_click(game, 640, 345));
      }
      if (frame == 24)
      {
         REQUIRE(g->input.menu == GAME);
         REQUIRE(fw_game_tap(game, RELOAD_GUN));
      }
      if (frame == 45)
         command(game, "replay stop");
      if (frame == 47)
      {
         REQUIRE(r.state == FW_REPLAY_IDLE && r.ticks > 25 && self(g)->shots == 1);
         REQUIRE(s->m.powerTick == 300);
         verify_grid(g, false);
         fw_game_exit(game, 0);
      }
      return;
   }
   if (r.state == FW_REPLAY_FINISHED || r.state == FW_REPLAY_RETRIED)
   {
      REQUIRE(playing(g) && g->input.menu == GAME && self(g)->shots == 1);
      if (!strcmp(mode, "recover"))
         REQUIRE(r.state == FW_REPLAY_RETRIED && r.ticks == s->now && s->m.ticks == 13);
      else
      {
         REQUIRE(r.state == FW_REPLAY_FINISHED && r.ticks > 25 && s->m.phase == WAVE);
         REQUIRE(s->m.power == POWER_BREAKER && s->m.powerTick == 300);
         REQUIRE(!s->pool.live[0] && !s->pool.shots[0].value);
         REQUIRE(attack_owner(g, s->pool.drops[0], ENTITY_LOOT) == 0);
         REQUIRE(attack_owner(g, s->pool.fields[0], ENTITY_AREA) == 0);
         verify_grid(g, false);
      }
      fw_game_exit(game, 0);
   }
}

void replay_test_setup(fw_game_module_t *module, const char *scenario)
{
   transitions++;
   frame = 0;
   mode = scenario;
   if (!strncmp(mode, "names-", 6))
   {
      name_overlay = module->overlay;
      module->overlay = capture_names;
   }
   update_game = module->fixed_update;
   present_game = module->presented;
   if (!strncmp(mode, "host-", 5) || !strncmp(mode, "solo-", 5))
   {
      module->external_event = fixture_event;
      module->checkpoint_restored = fixture_restore;
   }
   if (!strncmp(mode, "rewind", 6))
      module->external_event = fixture_event;
   if (!strcmp(mode, "rewind"))
   {
      module->build_scene = module->editor_build_map = timeline_scene;
      publish_game = module->physics_completed;
      module->physics_completed = capture_blast;
   }
   if (!strcmp(mode, "host-verify"))
   {
      module->match_render.prepare = checked_prepare;
      module->match_render.draw = review_draw;
   }
   if (!strcmp(mode, "host-guest"))
      module->match_render.draw = review_characters;
   module->fixed_update = update;
   module->presented = presented;
}
