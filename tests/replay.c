// Exercise the actual console parser, worker physics, world restoration and
// fatal signal handler in a disposable offscreen process.
#include "grenville.h"
#include <SDL3/SDL.h>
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
static void (*update_game)(fw_game_t *, bool);
static void (*present_game)(fw_game_t *, fw_frame_info_t);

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

static void key(SDL_Scancode code, bool down)
{
   SDL_Event e = {.key = {.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP, .scancode = code, .down = down}};
   REQUIRE(SDL_PushEvent(&e));
}

static void tap(SDL_Scancode code)
{
   key(code, true);
   key(code, false);
}

static void command(const char *line)
{
   tap(SDL_SCANCODE_GRAVE);
   SDL_Event text = {.text = {.type = SDL_EVENT_TEXT_INPUT, .text = line}};
   REQUIRE(SDL_PushEvent(&text));
   tap(SDL_SCANCODE_RETURN);
}

static void click_at(float x, float y)
{
   SDL_Event e = {
       .button = {.type = SDL_EVENT_MOUSE_BUTTON_DOWN, .button = SDL_BUTTON_LEFT, .down = true, .x = x, .y = y}};
   REQUIRE(SDL_PushEvent(&e));
   e.type = SDL_EVENT_MOUSE_BUTTON_UP;
   e.button.down = false;
   REQUIRE(SDL_PushEvent(&e));
}

// F12 suspends the presented callback. Drive the real timeline from the
// offscreen render pass, including a step beyond the last captured tick.
static void timeline_scene(const fw_scene_context_t *ctx, fw_scene_draw_t *scene)
{
   draw(ctx, scene);
   const App *g = ctx->state;
   if (!g->lighting.open)
      return;
   static unsigned step, tick;
   unsigned now = g->sim->now;
   switch (++step)
   {
      case 1: tick = now; key(SDL_SCANCODE_Z, false); tap(SDL_SCANCODE_TAB); break;
      case 2: REQUIRE(now == tick); tap(SDL_SCANCODE_LEFT); break;
      case 3: REQUIRE(now == tick - 1); tap(SDL_SCANCODE_RIGHT); break;
      case 4: REQUIRE(now == tick); tap(SDL_SCANCODE_RIGHT); break;
      case 5: REQUIRE(now == tick + 1); tap(SDL_SCANCODE_LEFT); break;
      case 6:
      {
         REQUIRE(now == tick);
         SDL_Event down = {.button = {.type = SDL_EVENT_MOUSE_BUTTON_DOWN, .button = SDL_BUTTON_LEFT,
                                      .down = true, .x = 640, .y = 626}};
         REQUIRE(SDL_PushEvent(&down));
         break;
      }
      case 7:
      {
         REQUIRE(now < tick - 5 && now > 10);
         SDL_Event move = {.motion = {.type = SDL_EVENT_MOUSE_MOTION, .x = 1256, .y = 626}};
         REQUIRE(SDL_PushEvent(&move));
         break;
      }
      case 8:
      {
         REQUIRE(now == tick + 1);
         SDL_Event up = {.button = {.type = SDL_EVENT_MOUSE_BUTTON_UP, .button = SDL_BUTTON_LEFT,
                                    .x = 1256, .y = 626}};
         REQUIRE(SDL_PushEvent(&up));
         tap(SDL_SCANCODE_LEFT);
         break;
      }
      case 9: REQUIRE(now == tick); tap(SDL_SCANCODE_F12); break;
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
      REQUIRE(g->sim->host.peers[1] && g->sim->host.input[1]);
      puts("Restored pending purchase and guest input");
   }
}

static void fixture_event(fw_game_t *game, uint16_t type, const void *bytes, size_t size)
{
   App *g = game->state;
   Match *m = &g->sim->m;
   if (type == 100)
      m->clock = m->waves = 1;
   else if (type == 102)
   {
      Requests *q = &g->sim->host.requests[1];
      REQUIRE(!q->count);
      m->debug = true;  // Permit a remote order away from the counter.
      q->head = REQUESTS - 1;
      q->count = 2;
      q->items[q->head] = (Request){.run = m->run, .id = ++q->last};
      q->items[0] = (Request){.run = m->run, .id = ++q->last,
         .cmd = {.buy = GAS, .revision = m->player[1].revision, .wallet = m->balance}};
   }
   else if (type == 101)
      for (int i = 0; i < ENEMIES; ++i)
         m->enemy[i].hp = 0;
   else
      replay_menu_event(game, type, bytes, size);
}

static void guest_review(fw_game_t *game, fw_frame_info_t info)
{
   App *g = game->state;
   present_game(game, info);
   REQUIRE(g->sharing && !fw_game_record_status(game).permitted && !fw_game_rewind_info(game).capacity);
   static int stage;
   if (stage == 0 && g->connected && g->sim->me && g->sim->menu == ROOM)
   {
      tap(SDL_SCANCODE_RETURN);
      stage++;
   }
   if (stage == 1 && g->sim->menu == GAME)
   {
      click_at(640, 345);
      stage++;
   }
   if (stage == 6 && !g->spectating)
   {
      REQUIRE(g->sim->menu == RESULTS && g->connected);
      puts("Guest returned to live results");
      fw_game_exit(game, 0);
      return;
   }
   const App *scene = review_scene(g);
   if (!scene)
      return;
   REQUIRE(stage >= 2 && g->sim->m.phase == WIN && g->sim->menu == RESULTS);
   REQUIRE(scene->reg != g->reg && scene->sim != g->sim && !scene->sim->world && info.draws);
   fw_match_viewer_t *viewer = review_viewer(g);
   const fw_match_info_t *match = fw_match_info(viewer->reader);
   fw_match_info_t offer;
   if (stage == 2 && fw_net_replay_list(g->net, &offer, 1))
   {
      REQUIRE(offer.id == match->id && scene->sim->m.phase == PREP);
      puts("Guest received eligible match and first exact frame");
      REQUIRE(fw_match_viewer_seek(viewer, match->last));
      stage++;
   }
   else if (stage == 3 && scene->sim->m.phase == WIN)
   {
      REQUIRE(viewer->frame->tick == match->last);
      tap(SDL_SCANCODE_F2);
      tap(SDL_SCANCODE_F2);
      stage++;
   }
   else if (stage == 4)
   {
      REQUIRE(!fw_net_replay_progress(g->net).active && strstr(download_status(g), "cancelled"));
      tap(SDL_SCANCODE_F2);
      stage++;
   }
   else if (stage == 5)
   {
      fw_net_replay_progress_t p = fw_net_replay_progress(g->net);
      REQUIRE(p.id == match->id);
      if (p.active)
         return;
      REQUIRE(p.result == FW_MATCH_OK && p.received == p.bytes && p.bytes);
      puts("Guest verified stream, seek, cancellation and complete download");
      FILE *done = fopen(getenv("GREN_DOWNLOAD_DONE"), "w");
      REQUIRE(done && !fclose(done));
      stage++;
   }
}

static void network_frame(fw_game_t *game, fw_frame_info_t info)
{
   App *g = game->state;
   REQUIRE(++frame < 1800);
   fw_game_replay_info_t r = fw_game_replay_info(game);
   REQUIRE(r.state != FW_REPLAY_DESYNC && r.state != FW_REPLAY_ERROR);
   if (!strcmp(mode, "host-guest"))
   {
      guest_review(game, info);
      return;
   }
   if (g->opts.review)
   {
      fw_match_viewer_t *vwr = review_viewer(g);
      const fw_match_info_t *match = fw_match_info(vwr->reader);
      REQUIRE(!g->net && !g->sim->world && info.draws);
      if (frame == 1)
      {
         REQUIRE(g->sim->m.count == 2 && g->sim->m.player[1].in);
         REQUIRE(fw_match_viewer_seek(vwr, match->last));
      }
      if (frame == 2)
      {
         REQUIRE(g->sim->m.phase == WIN);
         unsigned markers;
         REQUIRE(fw_match_markers(vwr->reader, &markers) && markers >= 5);
         REQUIRE(fw_match_viewer_seek(vwr, match->first));
      }
      if (frame == 3)
      {
         REQUIRE(playing(g));
         puts("Match viewer verified first and final frames and backward seek");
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
   fw_record_status_t st = fw_game_record_status(game);
   REQUIRE(st.permitted && st.automatic && st.peak <= st.limit && st.limit == (128u << 20));
   Match *m = &g->sim->m;
   if (frame == 1 || m->ticks == 2 || frame % 60 == 0)
      printf("Host frame %d level=%zu used=%zu peak=%zu retained=%llu\n", frame, fw_alloc_pos(game->level),
             st.used, st.peak, (unsigned long long)(st.end-st.first));
   if (m->phase == LOBBY && m->player[1].ready)
      tap(SDL_SCANCODE_RETURN);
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
      if (g->opts.share)
      {
         REQUIRE(g->sharing && !fw_game_rewind_info(game).capacity);
         if (g->checks == 0 && review_available(g))
         {
            click_at(265, 32);
            g->checks++;
         }
         if (g->checks == 1 && review_scene(g))
         {
            REQUIRE(review_scene(g)->sim->m.phase == PREP && g->sim->m.phase == WIN);
            FILE *done = fopen(getenv("GREN_DOWNLOAD_DONE"), "r");
            if (done)
            {
               fclose(done);
               tap(SDL_SCANCODE_ESCAPE);
               g->checks++;
            }
         }
         if (g->checks < 2 || g->spectating)
            return;
         REQUIRE(!fw_net_replay_review_active(g->net) && g->sim->menu == RESULTS);
      }
      if (!g->testStart)
         g->testStart = frame;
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
   if (!strcmp(mode, "bindings"))
   {
      switch (frame)
      {
         case 1: click_at(170, 501); break;
         case 2: REQUIRE(s->menu == OPTIONS); click_at(610, 575); break;
         case 3: REQUIRE(g->editing); click_at(630, 151); break;
         case 4: REQUIRE(fw_bindings_listening(game->input)); tap(SDL_SCANCODE_D); break;
         case 5:
            REQUIRE(fw_bindings_listening(game->input) && *fw_bindings_message(game->input));
            tap(SDL_SCANCODE_Z);
            break;
         case 6: click_at(820, 151); break;
         case 7: tap(SDL_SCANCODE_X); break;
         case 8: click_at(815, 645); break;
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
            REQUIRE(self(g)->shots == 1);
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
      REQUIRE(h.capacity == 36u << 20 && st.limit == 92u << 20);
      REQUIRE(r.state != FW_REPLAY_ERROR && r.state != FW_REPLAY_DESYNC);
      static unsigned tick;
      switch (frame)
      {
         case 2:
            printf("Rewind level=%zu image=%zu worker=%zu record=%zu used=%zu\n",
                   fw_alloc_pos(game->level), h.image_bytes, h.worker_bytes, r.image_bytes, st.used);
            REQUIRE(st.automatic && fw_game_replay_record(game, NULL));
            REQUIRE(fw_bindings_get(game->input, MOVE_AHEAD, false)->alternate == FW_KEY_X);
            key(SDL_SCANCODE_W, true);
            break;
         case 3: REQUIRE(!s->buttons[MOVE_AHEAD]); key(SDL_SCANCODE_W, false); key(SDL_SCANCODE_Z, true); break;
         case 4: REQUIRE(s->buttons[MOVE_AHEAD]); key(SDL_SCANCODE_X, true); key(SDL_SCANCODE_Z, false); break;
         case 5: REQUIRE(s->buttons[MOVE_AHEAD]); key(SDL_SCANCODE_X, false); break;
         case 6: REQUIRE(!s->buttons[MOVE_AHEAD]); break;
         case 15: click_at(640, 345); break;
         case 18: tap(SDL_SCANCODE_R); break;
         case 20:
            printf("Rewind image=%zu worker=%zu ticks=%u history=%zu\n", h.image_bytes, h.worker_bytes, h.ticks, h.history_bytes);
            REQUIRE(self(g)->shots == 1 && self(g)->load > 0 && h.ticks >= 10);
            tick = s->now;
            key(SDL_SCANCODE_BACKSPACE, true);
            break;
         case 26:
            REQUIRE(h.active && s->now == tick - 6 && self(g)->shots == 0);
            verify_furniture(g);
            key(SDL_SCANCODE_TAB, true);
            break;
         case 29:
            REQUIRE(h.active && s->now == tick - 3 && self(g)->shots == 1 && !self(g)->load);
            key(SDL_SCANCODE_TAB, false);
            key(SDL_SCANCODE_BACKSPACE, false);
            break;
         case 30: REQUIRE(!h.active && s->now == tick - 2 && self(g)->shots == 1); break;
         case 41: REQUIRE(!st.manual && st.automatic && st.end > st.first); break;
         case 42: key(SDL_SCANCODE_Z, true); break;
         case 45: REQUIRE(s->buttons[MOVE_AHEAD]); tick = s->now; tap(SDL_SCANCODE_F12); break;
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
         key(SDL_SCANCODE_Z, true);  // Excluded key must not enter a checkpoint.
         click_at(110, 32);
      }
      if (frame == 2)
      {
         REQUIRE(g->replayMenu && !memcmp(s->buttons, (bool[GAME_BUTTONS]){0}, GAME_BUTTONS));
         key(SDL_SCANCODE_Z, false);
         click_at(480, 222); // Toggle automatic history.
      }
      if (frame == 3)
      {
         REQUIRE(status.automatic != enabled);
         click_at(782, 222); // Explicit manual recording works in either mode.
      }
      if (frame == 6)
      {
         REQUIRE(status.manual);
         click_at(480, 275); // Export with the manual sink attached.
      }
      if (frame > 6 && !status.exporting)
      {
         REQUIRE(status.saved_ticks && !status.export_failed);
         if (status.manual)
            click_at(782, 222);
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
            tap(SDL_SCANCODE_DOWN);
            tap(SDL_SCANCODE_DOWN);
            tap(SDL_SCANCODE_RETURN);
         }
         else if (transitions == 2)
         {
            REQUIRE(!g->opts.offline && g->opts.joinMenu && s->menu == JOIN);
            REQUIRE(!fw_game_record_status(game).permitted && !fw_game_record_status(game).used);
            tap(SDL_SCANCODE_ESCAPE);
         }
         else
         {
            REQUIRE(transitions == 3 && g->opts.offline && s->menu == HOME);
            tap(SDL_SCANCODE_RETURN);
         }
      }
      if (frame == 5)
      {
         REQUIRE(s->menu == ROOM);
         tap(SDL_SCANCODE_RETURN);
      }
      if (frame == 6)
      {
         REQUIRE(g->startWhenReady && !playing(g));
         tap(SDL_SCANCODE_ESCAPE);
      }
      if (frame == 7)
      {
         REQUIRE(s->menu == HOME && !g->startWhenReady);
         tap(SDL_SCANCODE_RETURN);
      }
      if (frame == 8)
         click_at(900, 300);
      if (frame == 10)
      {
         REQUIRE(s->menu == WARDROBE && g->charactersReady < CHARACTER_COUNT);
         tap(SDL_SCANCODE_ESCAPE);
      }
      if (frame == 11)
      {
         REQUIRE(s->menu == ROOM);
         tap(SDL_SCANCODE_RETURN);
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
         tap(SDL_SCANCODE_RETURN);
      if (playing(g) && s->m.ticks == 3)
      {
         REQUIRE(s->menu == GAME && g->charactersReady == CHARACTER_COUNT);
         click_at(640, 345);
      }
      return;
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
         REQUIRE(playing(g) && fw_entity_registry_available(g->reg) == ENTITY_CAPACITY - PROPS - ENEMIES - 2 - (LAMP_COUNT + 1));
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
         REQUIRE(fw_game_quickload(game));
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
         command("replay record");
      }
      else
         command(!strcmp(mode, "recover") ? "replay crash" : "replay play");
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
         key(SDL_SCANCODE_W, true);
      if (frame == 12)
         click_at(640, 345);
      if (frame == 16)
         key(SDL_SCANCODE_W, false);
      if (frame == 18)
         tap(SDL_SCANCODE_ESCAPE);
      if (frame == 21)
      {
         REQUIRE(s->menu == PAUSE);
         click_at(640, 345);
      }
      if (frame == 24)
      {
         REQUIRE(s->menu == GAME);
         tap(SDL_SCANCODE_R);
      }
      if (frame == 45)
         command("replay stop");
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
   if (!strncmp(mode, "host-", 5))
   {
      module->external_event = fixture_event;
      module->checkpoint_restored = fixture_restore;
   }
   if (!strcmp(mode, "rewind"))
      module->build_scene = timeline_scene;
   module->fixed_update = update;
   module->presented = presented;
}
