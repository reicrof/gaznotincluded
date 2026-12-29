// Exercise the actual console parser, worker physics, world restoration and
// fatal signal handler in a disposable offscreen process.
#include "grenville.h"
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
      const Furniture *f = &g->sim->furn[prop->slot];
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
      Requests *q = &g->sim->host.requests[1];
      REQUIRE(q->count == 1 && q->items[q->head].cmd.buy == GAS);
      REQUIRE(fw_player_connected(&g->sim->players, 1) && g->sim->host.input[1]);
      REQUIRE(g->sim->downed[0].count == LIMBS);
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
      g->sim->local.actions |= FREE | TOOL;  // Add a camera target.
   else if (type == 105)
   {
      // The normal fixed update must kill the robot and move a real prop.
      m->enemy[0] = (Robot){.pos = {-1, .91f, 0}, .hp = 3};
      REQUIRE(fw_entity_teleport(g->reg, g->sim->furn[1].id, v(-2.5f, .55f, 0), &ZERO));
      REQUIRE(drop_item(g, equip(FRAG), v(-1.7f, .7f, 0), ZERO, 0, true));
      for (int i = 0; i < DROPS; ++i)
         if (m->loot[i].armed)
            m->loot[i].timer = DT;
   }
   else if (type == 102)
   {
      Requests *q = &g->sim->host.requests[1];
      REQUIRE(!q->count);
      // Include a live articulated island in the rotating checkpoint. The
      // headless verifier must restore it before the next worker tick.
      m->player[0].shield = 0;
      damage_player(g, 0, 99, m->player[1].pos);
      REQUIRE(g->sim->downed[0].count == LIMBS);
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
   REQUIRE(g->sim->menu == RESULTS && !view.active && !view.frame && view.can_open);
   REQUIRE(fw_game_click(g->game, 435, 445));
}

static void guest_review(fw_game_t *game, fw_frame_info_t info)
{
   App *g = game->state;
   present_game(game, info);
   REQUIRE(fw_game_match_view(g->game).available && !fw_game_record_status(game).permitted && !fw_game_rewind_info(game).capacity);
   static int stage;
   if (stage == 0 && g->connected && g->sim->me && g->sim->menu == ROOM)
   {
      REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
      stage++;
   }
   if (stage == 1 && g->sim->menu == GAME)
   {
      REQUIRE(fw_game_tap(game, FIRE_GUN));
      stage++;
   }
   if (stage == 2 && !g->checks && g->sim->menu == RESULTS)
   {
      REQUIRE(self(g)->shots == 1 && !fw_game_match_view(game).active);
      if (fw_game_match_view(game).can_open)
      {
         open_results_replay(g);
         g->checks++;
      }
      return;
   }
   if (stage == 7 && !fw_game_match_view(g->game).active)
   {
      REQUIRE(g->sim->menu == RESULTS && g->connected && fw_net_replay_review_active(g->net));
      REQUIRE(fw_game_match_view(game).can_open && self(g)->shots == 1);
      FILE *done = fopen(getenv("GREN_REVIEW_DONE"), "w");
      REQUIRE(done && !fclose(done));
      stage++;
   }
   if (stage == 8 && !fw_net_replay_review_active(g->net))
   {
      REQUIRE(!fw_game_match_view(g->game).active && g->sim->menu == RESULTS && g->connected);
      puts("Guest returned to live results");
      fw_game_exit(game, 0);
      return;
   }
   const App *scene = review_scene(g);
   if (!scene)
      return;
   REQUIRE(!fw_game_press(game, MOVE_AHEAD));
   REQUIRE(stage >= 2 && g->sim->m.phase == WIN && g->sim->menu == RESULTS);
   REQUIRE(scene->reg != g->reg && scene->sim != g->sim && !scene->sim->world && info.draws);
   fw_match_view_t viewer = fw_game_match_view(g->game);
   const fw_match_info_t *match = viewer.info;
   static V initial;
   if (stage == 2)
   {
      REQUIRE(viewer.paused && viewer.frame->tick == match->first && scene->sim->m.phase == PREP);
      REQUIRE(viewer.mode == FW_MATCH_EYES && viewer.target == 1);
      unsigned count;
      const fw_match_favorite_t *stars = fw_game_match_favorites(game, &count);
      if (!count)
         return;
      REQUIRE(count == 1 && !stars[0].mine && stars[0].color == 0xffb254ff);
      const fw_player_t *host = fw_player_host(viewer.frame->players);
      REQUIRE(host && viewer.player == host->id && viewer.player != g->sim->players.local);
      REQUIRE(stars[0].author == host->id && !strcmp(stars[0].name, host->name));
      // The guest marks the timeline while looking through the host's eyes.
      REQUIRE(fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_MOUSE_RIGHT, .x = 940, .y = 630}));
      REQUIRE(fw_game_tap_key(game, FW_KEY_TAB));
      stage++;
   }
   else if (stage == 3)
   {
      Player *p = &scene->sim->m.player[1];
      REQUIRE(viewer.mode == FW_MATCH_EYES && viewer.target == 2 && scene->sim->me == 1);
      REQUIRE(viewer.player == g->sim->players.local);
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
      REQUIRE(viewer.frame->tick == match->first && !g->sim->buttons[MOVE_AHEAD]);
      key(game, FW_KEY_W, false);
      REQUIRE(fw_game_tap_key(game, FW_KEY_C));
      stage++;
   }
   else if (stage == 5)
   {
      REQUIRE(viewer.mode == FW_MATCH_ORBIT && viewer.target == 2);
      REQUIRE(fw_game_match_seek(g->game, match->last));
      stage++;
   }
   else if (stage == 6 && scene->sim->m.phase == WIN)
   {
      REQUIRE(viewer.frame->tick == match->last);
      unsigned count;
      const fw_match_favorite_t *stars = fw_game_match_favorites(game, &count);
      if (count < 2)
         return;
      REQUIRE(count == 2 && stars[1].mine && stars[1].color == 0x67d9f7ff);
      const fw_player_t *local = fw_player_local(&g->sim->players);
      REQUIRE(local && stars[1].author == local->id && !strcmp(stars[1].name, local->name));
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
   if (g->sim->menu == PAUSE && m->ticks == 4)
      REQUIRE(fw_game_click(game, 640, 472));  // End run
   if (m->phase < WIN)
      return;
   REQUIRE(m->phase == (m->run == 1 ? ENDED : m->run == 2 ? LOSS : WIN));
   REQUIRE(g->sim->menu == RESULTS);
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
      REQUIRE(vwr.frame->players && vwr.player == g->sim->players.local);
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
         REQUIRE(fw_game_match_view(g->game).target == 2 && scene->sim->me == 1);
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
      REQUIRE(len(sub(fw_game_match_view(g->game).camera.eye, initial)) > .1f && !g->sim->buttons[MOVE_AHEAD]);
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
      const fw_player_t *local = fw_player_local(&g->sim->players);
      REQUIRE(local && stars[0].author == local->id && !strcmp(stars[0].name, local->name));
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
      if (g->sim->menu == ROOM && fw_net_session_telemetry(g->net).state == FW_NET_ONLINE)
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
      REQUIRE(g->sim->menu == HOME);
      fw_game_exit(g->game, 0);
      return;
   }
   REQUIRE(transitions == 1 && !g->opts.review);
   fw_match_view_t view = fw_game_match_view(g->game);
   if (!view.frame)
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
   live->game = &host;
   Simulation *s = live->sim = fw_world_new(host.level, Simulation);
   REQUIRE(create_effects(host.level, s));
   s->m = (Match){.phase = WAVE, .count = 1, .wave = 1};
   s->m.player[0] = (Player){.in = 1, .hp = 1.5f, .generation = 1, .flash = .5f, .hitDir = 1.3f,
       .charge = .6f, .throwTime = .27f, .cool = 1, .gear = {{.type = AXE}}};
   s->m.enemy[0] = (Robot){.hp = 3, .kind = LASER, .pos = {1, 2, 3}, .timer = .35f, .rest = .2f, .flash = .08f};
   s->m.area[0] = (Field){.type = FIRE, .serial = 1, .pos = {4, 0, 4}, .time = 4};
   s->m.area[1] = (Field){.type = SMOKE, .serial = 2, .pos = {2, 0, 2}, .time = 6};
   s->lodge = g->sim->lodge;
   s->grid.powered = true;
   s->view.hands.release = .21f;
   s->view.weaponMotion.offset = v(.01f, -.02f, .33f);
   s->hitTime = .12f;
   s->killTime = .25f;
   s->gait[0] = (Gait){.hurt = .3f, .weight = .8f, .stride = 2};
   V at = v(2, 1, -2), end = v(-2, 1, 2);
   for (unsigned n = 1; n <= 240; ++n)
   {
      s->effectTick = s->now = s->m.ticks = n;
      s->time = n * DT;
      if (n == 1)
         effect(live, (Effect){at, up(1), FX_BULLET, -1, 0});
      if (n == 220)
      {
         live->tails[1] = (FieldTail){s->m.area[1].pos, SMOKE, n};
         s->m.area[1] = (Field){0};
      }
      if (n == 229)
      {
         fw_surface_layer_t layer = ground_layer(s);
         fw_surface_history_t *marks = &s->tracks.marks;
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
   }
   fw_match_sample_t sample = {0};
   gren_match_sample(&host, &sample);
   fw_match_frame_t f = {.tick = s->now, .poses = sample.poses, .pose_count = sample.count,
                         .world = sample.world, .world_bytes = sample.world_bytes};
   fw_match_scene_t out = {0};
   view.frame = &f;
   view.mode = FW_MATCH_EYES;
   view.target = CREW;
   REQUIRE(view.info->version.release == 10);
   for (int pass = 0; pass < 2; ++pass)
   {
      REQUIRE(match_render().prepare(g->game, &view, &out));
      REQUIRE(out.state == scene && scene->recordedMotion);
      fw_surface_layer_t layer = ground_layer(scene->sim);
      fw_surface_layer_t originalLayer = ground_layer(s);
      // Sample the same tread groove in the live and restored record.
      float pressed = fw_surface_compression(&originalLayer, v(4,-.1f,25));
      REQUIRE(pressed > .6f && scene->sim->tracks.marks.serial == 4);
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
      REQUIRE(scene->sim->hitTime > .11f && scene->sim->killTime > .24f);
      fw_frame_overlay_t overlay = {0};
      combat_overlay(scene, &overlay);
      REQUIRE(overlay.ui && overlay.ui->count > 90);
   }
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
   // Fill all three positions of the packed loot rows, including the
   // partial last row, and reuse a field while its old smoke still lingers.
   for (int i = 0; i < DROPS; ++i)
      s->m.loot[i] = (Drop){.pos = v(i * .25f, .5f, -i * .125f), .gear.type = i % (ITEMS - 1) + 1};
   s->m.area[1] = (Field){.type = FIRE, .serial = 3, .pos = {5, 0, 1}, .time = 4};
   sample = (fw_match_sample_t){0};
   gren_match_sample(&host, &sample);
   f.pose_count = sample.count;
   REQUIRE(match_render().prepare(g->game, &view, &out));
   for (int i = 0; i < DROPS; ++i)
   {
      const Drop *d = scene->sim->m.loot + i;
      REQUIRE(d->gear.type == s->m.loot[i].gear.type && len(sub(d->pos, s->m.loot[i].pos)) == 0);
   }
   REQUIRE(scene->sim->m.area[1].type == FIRE && scene->sim->m.area[1].pos.x == 5);
   REQUIRE(scene->tails[1].type == SMOKE && scene->tails[1].pos.x == 2 && scene->tails[1].ended == 220);
   // Silent contacts must also be present when a dedicated host has no renderer.
   live->opts.headless = true;
   for (unsigned i = 0; i < CUE_HISTORY + 5; ++i)
      effect(live, (Effect){at, end, FX_TRACER, -1, 0});
   sample = (fw_match_sample_t){0};
   gren_match_sample(&host, &sample);
   REQUIRE(sample.count == FW_MATCH_POSES && match_effect_pose(sample.poses + sample.count - 1, FX_TRACER));
   f.pose_count = sample.count;
   REQUIRE(match_render().prepare(g->game, &view, &out));
   REQUIRE(active_effects(scene, FX_TRACER) == COUNT(s->fx));
   // A completely full journal must fit alongside the maximum pose count.
   fw_surface_history_t *tracks = &s->tracks.marks;
   fw_surface_mark_t mark = tracks->marks[0];
   for (unsigned i = 0; i < FW_SURFACE_MARKS; ++i)
   {
      mark.pressure = 1 + i % 255;
      tracks->marks[i] = mark;
   }
   tracks->serial = FW_SURFACE_MARKS + 1;
   sample = (fw_match_sample_t){0};
   gren_match_sample(&host, &sample);
   REQUIRE(!sample.failed && sample.count == FW_MATCH_POSES && sample.world_bytes == sizeof *tracks);
   f.world_bytes = sample.world_bytes;
   REQUIRE(match_render().prepare(g->game, &view, &out));
   REQUIRE(!memcmp(&scene->sim->tracks.marks, tracks, sizeof *tracks));

   // Simulate the first overwrite in a release 9 file. The old slot zero
   // belongs at the end. The same bytes are truncated for a new recording.
   fw_match_info_t legacy = *view.info;
   legacy.version.release = 9;
   uint32_t serial = 4097;
   memcpy(sample.world, &serial, 4);
   f.world_bytes = 4 + 4096 * sizeof mark;
   REQUIRE(!match_render().prepare(g->game, &view, &out));
   view.info = &legacy;
   REQUIRE(match_render().prepare(g->game, &view, &out));
   const fw_surface_history_t *old = &scene->sim->tracks.marks;
   REQUIRE(old->serial == 4096 && !memcmp(old->marks, tracks->marks + 1, 4095 * sizeof mark));
   REQUIRE(!memcmp(old->marks + 4095, tracks->marks, sizeof mark));
   view.info = original.info;
   f.world_bytes = sample.world_bytes;
   memcpy(sample.world, &tracks->serial, 4);
   sample.poses[sample.count-1].attributes[1] = FX_COUNT;
   REQUIRE(!match_render().prepare(g->game, &view, &out));
   REQUIRE(match_render().prepare(g->game, &original, &out));
   REQUIRE(fw_particles_count(g->game->level) == particles && fw_decals_count(g->game->level) == marks);
   fw_alloc_release(host.level);
   free(live);
}

// Count the muzzle sprites independently of the lodge, snow and impacts.
// Render the same sample a second time with just that cue removed.
static unsigned muzzle_particles(App *g, fw_match_view_t view)
{
   fw_match_pose_t poses[FW_MATCH_POSES];
   fw_match_frame_t f = *view.frame;
   const fw_match_frame_t *before = view.frame;
   f.poses = poses;
   f.pose_count = 0;
   for (unsigned i = 0; i < before->pose_count; ++i)
   {
      const fw_match_pose_t *p = before->poses + i;
      if (match_effect_pose(p, FX_MUZZLE))
         continue;
      poses[f.pose_count++] = *p;
   }
   fw_match_scene_t out = {0};
   unsigned all = fw_particles_count(g->matchScene->reviewLevel);
   view.frame = &f;
   REQUIRE(match_render().prepare(g->game, &view, &out));
   unsigned other = fw_particles_count(g->matchScene->reviewLevel);
   view.frame = before;
   REQUIRE(match_render().prepare(g->game, &view, &out));
   REQUIRE(fw_particles_count(g->matchScene->reviewLevel) == all && all >= other);
   return all - other;
}

// Inspect what the renderer actually receives for the single-shot match.
static void review_draw(const fw_scene_context_t *ctx, fw_scene_draw_t *out)
{
   const App *scene = ctx->state;
   match_render().draw(ctx, out);
   REQUIRE(out->level && out->level != scene->game->level);
   unsigned lights = 0;
   for (unsigned i = 0; i < out->light_count; ++i)
   {
      const fw_light_t *l = out->lights + i;
      if (l->type == FW_LIGHT_POINT && l->radius == 3 && l->intensity == 1.3f && l->color.y == .62f)
         ++lights;
   }
   REQUIRE(lights == active_effects(scene, FX_MUZZLE));
   REQUIRE(!fw_particles_count(scene->game->level));
}

static void network_frame(fw_game_t *game, fw_frame_info_t info)
{
   App *g = game->state;
   REQUIRE(++frame < 1800);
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
      fw_match_view_t vwr = fw_game_match_view(g->game);
      const fw_match_info_t *match = vwr.info;
      REQUIRE(!g->net && !g->sim->world && info.draws);
      App *scene = g->matchScene;
      REQUIRE(scene && scene != g);
      if (!strcmp(mode, "host-dedicated"))
      {
         REQUIRE(vwr.frame && vwr.frame->players && !fw_player_host(vwr.frame->players));
         REQUIRE(scene->sim->m.count == 1 && scene->sim->m.player[1].in);
         REQUIRE(vwr.mode == FW_MATCH_EYES && fw_match_player_slot(vwr.frame, vwr.target) == 1);
         puts("Dedicated replay follows the only participant");
         fw_game_exit(game, 0);
         return;
      }
      static uint64_t shot;
      static V muzzle;
      unsigned particles = vwr.paused ? muzzle_particles(g, vwr) : 0;
      unsigned flashes = active_effects(scene, FX_MUZZLE);
      static unsigned beforeShot;
      static fw_audio_playback_t air;
      REQUIRE(g->audio && g->reviewAudio.active);
      if (frame == 1)
      {
         REQUIRE(scene->sim->m.count == 2 && scene->sim->m.player[1].in);
         REQUIRE(vwr.paused && vwr.mode == FW_MATCH_EYES);
         REQUIRE(!g->reviewAudio.running && !g->wind && !g->bed);
         REQUIRE(!particles && !flashes);
         REQUIRE(fw_game_match_seek(g->game, match->last));
      }
      if (frame == 2)
      {
         REQUIRE(scene->sim->m.phase == WIN);
         REQUIRE(vwr.markers && vwr.marker_count >= 5);
         REQUIRE(fw_game_match_seek(g->game, match->first));
      }
      if (frame == 3)
      {
         REQUIRE(playing(scene) && vwr.frame->tick == match->first);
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
         REQUIRE(vwr.target == 2 && scene->sim->me == 1 && self(scene)->kick > .14f);
         REQUIRE(!g->reviewAudio.running && !g->wind);
         REQUIRE(particles == 9 && flashes == 1);
         muzzle = scene->sim->fx[0].a;
         REQUIRE(len(sub(muzzle, vwr.camera.eye)) < 1.5f);
         beforeShot = g->soundSequence;
         REQUIRE(fw_game_tap_key(game, FW_KEY_SPACE));
      }
      if (frame == 5)
      {
         REQUIRE(!vwr.paused && self(scene)->kick > 0 && self(scene)->kick < .14f);
         REQUIRE(g->reviewAudio.running && g->soundSequence > beforeShot);
         REQUIRE(fw_audio_playing(g->audio, g->wind) && fw_audio_playing(g->audio, g->bed));
         REQUIRE(len(sub(g->reviewAudio.listener, vwr.camera.eye)) < .001f);
         air = g->wind;
         unsigned played = g->soundSequence;
         review_audio(g, &vwr);
         REQUIRE(g->soundSequence == played);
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
         if (frame == 11)
            REQUIRE(fw_game_tap_key(game, FW_KEY_C));
      }
      if (frame == 12)
      {
         REQUIRE(vwr.mode == FW_MATCH_FREE && particles == 9 && flashes == 1);
         REQUIRE(len(sub(scene->sim->fx[0].a, scene->sim->fx[0].b)) < .001f);
         compare_effects(g, vwr);
         puts("Matched all live effect kinds, ambient particles, decals, robot attacks and camera feedback");
         puts("Match viewer verified seeks, muzzle flash, smoke, lighting, recoil, positional audio and pause");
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
      REQUIRE(g->sim->host.input[1] && st.manual && !st.exporting);
      REQUIRE(fw_game_replay_save(game, 1, NULL));
      REQUIRE(fw_game_external_event(game, 101, NULL, 0));
   }
   if (m->phase == WIN && !st.exporting && frame > 1)
   {
      REQUIRE(!st.export_failed && st.saved_ticks && !st.match_id);
      REQUIRE(fw_game_match_view(g->game).available && !fw_game_rewind_info(game).capacity);
      if (!g->checks)
      {
         REQUIRE(g->sim->menu == RESULTS && !fw_game_match_view(game).active);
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
            REQUIRE(guest && stars[1].author == guest->id && !strcmp(stars[1].name, guest->name));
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
      REQUIRE(!fw_net_replay_review_active(g->net) && g->sim->menu == RESULTS);
      REQUIRE(m->player[1].joined && m->player[1].shots == 1);
      if (frame - g->testStart > 45)
      {
         REQUIRE(fw_game_replay_stop(game));
         REQUIRE(fw_game_record_status(game).automatic);
         fw_game_exit(game, 0);
      }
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
   if (!strcmp(mode, "solo-verify"))
   {
      REQUIRE(!fw_game_match_view(g->game).active && !g->net);
      if (frame == 1)
         REQUIRE(fw_game_replay_play(game, NULL));
      else if (r.state == FW_REPLAY_FINISHED)
      {
         REQUIRE(s->m.run == 3 && s->m.phase == WIN && s->menu == RESULTS);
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
         case 2: REQUIRE(s->menu == OPTIONS); REQUIRE(fw_game_click(game, 610, 575)); break;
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
         case 3: REQUIRE(!s->buttons[MOVE_AHEAD]); key(game, FW_KEY_W, false); key(game, FW_KEY_Z, true); break;
         case 4: REQUIRE(s->buttons[MOVE_AHEAD]); key(game, FW_KEY_X, true); key(game, FW_KEY_Z, false); break;
         case 5: REQUIRE(s->buttons[MOVE_AHEAD]); key(game, FW_KEY_X, false); break;
         case 6:
            REQUIRE(!s->buttons[MOVE_AHEAD]);
            REQUIRE(fw_game_press(game, MOVE_AHEAD));
            break;
         case 7:
            REQUIRE(s->buttons[MOVE_AHEAD] && fw_game_action_down(game, MOVE_AHEAD));
            key(game, FW_KEY_X, true);
            REQUIRE(fw_game_release(game, MOVE_AHEAD));
            break;
         case 8:
            REQUIRE(s->buttons[MOVE_AHEAD] && fw_game_action_down(game, MOVE_AHEAD));
            key(game, FW_KEY_X, false);
            break;
         case 9: REQUIRE(!s->buttons[MOVE_AHEAD] && !fw_game_action_down(game, MOVE_AHEAD)); break;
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
         case 45: REQUIRE(s->buttons[MOVE_AHEAD]); tick = s->now; REQUIRE(fw_game_tap_key(game, FW_KEY_F12)); break;
         case 46: REQUIRE(!g->lighting.open && !s->buttons[MOVE_AHEAD] && s->now >= tick && s->now <= tick + 1); break;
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
         REQUIRE(s->menu == HOME && !memcmp(s->buttons, (bool[GAME_BUTTONS]){0}, GAME_BUTTONS));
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
            REQUIRE(g->opts.offline && s->menu == HOME);
            REQUIRE(fw_game_tap_key(game, FW_KEY_DOWN));
            REQUIRE(fw_game_tap_key(game, FW_KEY_DOWN));
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
         }
         else if (transitions == 2)
         {
            REQUIRE(!g->opts.offline && g->opts.joinMenu && s->menu == JOIN);
            REQUIRE(!fw_game_record_status(game).permitted && !fw_game_record_status(game).used);
            REQUIRE(fw_game_tap_key(game, FW_KEY_ESCAPE));
         }
         else
         {
            REQUIRE(transitions == 3 && g->opts.offline && s->menu == HOME);
            REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
         }
      }
      if (frame == 5)
      {
         REQUIRE(s->menu == ROOM);
         REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
      }
      if (frame == 6)
      {
         REQUIRE(g->startWhenReady && !playing(g));
         REQUIRE(fw_game_tap_key(game, FW_KEY_ESCAPE));
      }
      if (frame == 7)
      {
         REQUIRE(s->menu == HOME && !g->startWhenReady);
         REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
      }
      if (frame == 8)
         REQUIRE(fw_game_click(game, 900, 300));
      if (frame == 10)
      {
         REQUIRE(s->menu == WARDROBE && g->charactersReady < CHARACTER_COUNT);
         REQUIRE(fw_game_tap_key(game, FW_KEY_ESCAPE));
      }
      if (frame == 11)
      {
         REQUIRE(s->menu == ROOM);
         REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
      }
      if (playing(g))
      {
         REQUIRE(s->menu == GAME && g->charactersReady == CHARACTER_COUNT && !g->startWhenReady);
         fw_game_exit(game, 0);
      }
      return;
   }
   if (!strcmp(mode, "crash"))
   {
      REQUIRE(r.state == FW_REPLAY_RECORDING && r.memory_limit);
      if (frame == 2 || frame == 5)
         REQUIRE(fw_game_tap_key(game, FW_KEY_RETURN));
      if (playing(g) && s->m.ticks == 3)
      {
         REQUIRE(s->menu == GAME && g->charactersReady == CHARACTER_COUNT);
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
         grid_set_stage(g, POWER_BREAKER);
         verify_grid(g, false);
         lobby(g);
         verify_grid(g, true);
         REQUIRE(g->sim->grid.sky.value == sky.value);
         REQUIRE(!fw_entity_find_authored(g->reg, (fw_placement_id_t){1}, g->map->propIds[0]).value);
         start(g);
         verify_furniture(g);
         REQUIRE(playing(g) && fw_entity_registry_available(g->reg) ==
                 ENTITY_CAPACITY - s->lodge.fixedCount - CONTROL_COUNT - PROPS - ENEMIES - 2 - LIGHT_ENTITIES);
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
         REQUIRE(s->menu == PAUSE);
         REQUIRE(fw_game_click(game, 640, 345));
      }
      if (frame == 24)
      {
         REQUIRE(s->menu == GAME);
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
      REQUIRE(playing(g) && s->menu == GAME && self(g)->shots == 1);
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
      module->build_scene = timeline_scene;
      publish_game = module->physics_completed;
      module->physics_completed = capture_blast;
   }
   if (!strcmp(mode, "host-verify"))
      module->match_render.draw = review_draw;
   module->fixed_update = update;
   module->presented = presented;
}
