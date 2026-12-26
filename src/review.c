#include "grenville.h"
#include <inttypes.h>

// Match files carry only a visual projection. No world images, peer IDs,
// command queues, wallets, private inventory or network traffic.
enum {
   CREW = 1, ROBOTS = CREW + MAXP, BIKE = ROBOTS + ENEMIES, PROPS_BASE = BIKE + 1,
   ITEMS_BASE = PROPS_BASE + PROPS, AREAS = ITEMS_BASE + DROPS, END_ID = AREAS + FIELDS
};
_Static_assert(END_ID - 1 <= FW_MATCH_POSES, "Match samples must fit without dropping actors");
struct Review
{
   fw_match_viewer_t viewer;
   uint64_t recording, pending, available;
   unsigned run;
   App *scene;
   bool hidden, ready, downloading;
   char filename[96], status[128];
   int phase, power, wave;
   unsigned omitted;
   struct { unsigned generation, shots, hits; V pos; } actors[BIKE];
};

static fw_match_version_t version(const App *g)
{
   return (fw_match_version_t){.game = 0x4752454e, .release = 1, .map = g->mapRevision, .schema = 1};
}

void match_transition(App *g, int previous)
{
   if (!g->review)
      g->review = fw_alloc_push_struct(g->game->engine, struct Review);
   struct Review *r = g->review;
   if (r->pending)
   {
      fw_match_result_t status = fw_match_status(g->opts.store, r->pending);
      if (status != FW_MATCH_PENDING)
      {
         printf("Match %" PRIu64 " %s, %u omitted events\n", r->pending, fw_match_error(status), r->omitted);
         message(g, status == FW_MATCH_OK ? "Match saved for review" : fw_match_error(status));
         if (status == FW_MATCH_OK && g->sharing && r->run == g->sim->m.run && g->sim->m.phase >= WIN)
         {
            r->available = r->pending;
            if (g->opts.headless)
               review_start(g);
         }
         r->pending = 0;
      }
   }
   int phase = g->sim->m.phase;
   if (previous == phase)
      return;
   if (phase < WIN)
   {
      r->available = 0;
      if (g->sharing && fw_net_replay_review_active(g->net))
         fw_net_replay_review_end(g->net);
   }
   if (phase == PREP && fw_game_record_status(g->game).automatic)
   {
      memset(r->actors, 0, sizeof r->actors);
      r->phase = r->power = r->wave = -1;
      r->omitted = 0;
      r->run = g->sim->m.run;
      r->recording = fw_game_match_begin(g->game, version(g));
      if (!r->recording)
         message(g, "Could not start match recording");
   }
   if (r->recording && phase >= WIN)
   {
      if (fw_game_match_finish(g->game))
         r->pending = r->recording;
      else
         message(g, "Match recording interrupted");
      r->recording = 0;
   }
}

static void mark(struct Review *r, fw_match_sample_t *out, unsigned kind, unsigned id, unsigned value, V pos)
{
   if (out->event_count == FW_MATCH_EVENTS)
   {
      r->omitted++;
      return;
   }
   out->events[out->event_count++] = (fw_match_event_t){.kind = kind, .actor = id, .value = value, .origin = pos};
}

void gren_match_sample(const fw_game_t *game, fw_match_sample_t *out)
{
   const App *g = game->state;
   const Match *m = &g->sim->m;
   struct Review *r = g->review;
   if (r->phase != m->phase || r->power != m->power || r->wave != m->wave)
   {
      mark(r, out, FW_MATCH_OBJECTIVE, 0, m->phase | m->power << 4 | m->wave << 8, ZERO);
      r->phase = m->phase;
      r->power = m->power;
      r->wave = m->wave;
   }
   // Emit the lifecycle events first. Record only one shot/impact marker
   // per shooter and tick, even for multi-pellet weapons.
   for (int id = CREW; id < BIKE; id++)
   {
      const Player *p = id < ROBOTS ? &m->player[id - CREW] : NULL;
      const Robot *b = p ? NULL : &m->enemy[id - ROBOTS];
      bool present = p ? p->in : b->hp > 0;
      unsigned gen = present ? (p ? p->generation : (unsigned)m->wave + 1) : 0;
      if (r->actors[id].generation && !present && b)
         mark(r, out, FW_MATCH_KILL, id, 0, r->actors[id].pos);
      bool spawn = present && gen != r->actors[id].generation;
      r->actors[id].generation = gen;
      if (!present)
         continue;
      V pos = p ? p->pos : b->pos;
      if (spawn)
      {
         mark(r, out, FW_MATCH_SPAWN, id, gen, pos);
         r->actors[id].shots = r->actors[id].hits = 0;
      }
      bool cut = spawn || len(sub(pos, r->actors[id].pos)) > 2;
      r->actors[id].pos = pos;
      fw_match_pose_t *pose = &out->poses[out->count++];
      *pose = (fw_match_pose_t){.id = id, .generation = gen, .position = pos,
          .flags = (p ? FW_MATCH_PLAYER : 0) | (cut ? FW_MATCH_CUT : 0),
          .yaw = p ? p->yaw : b->yaw, .pitch = p ? p->pitch : 0,
          .health = p ? (unsigned)ceilf(fmaxf(p->hp, 0)) : (unsigned)b->hp,
          .eye_height = p && p->hp > 0 ? .62f : -.46f,
          .weapon = p ? p->gear[(unsigned)p->sel < 5 ? p->sel : 0].type : b->kind,
          .score = p ? p->kills : 0,
          .action = p ? p->avatar | p->role << 4 | p->seat << 8 | !!p->aim << 12 : 0};
   }
   for (int pass = 0; pass < 2; ++pass)
      for (int i = 0; i < MAXP; i++)
      {
         const Player *p = &m->player[i];
         if (!p->in)
            continue;
         unsigned *old = pass ? &r->actors[CREW+i].hits : &r->actors[CREW+i].shots;
         unsigned now = pass ? p->hits : p->shots;
         if (now > *old)
            mark(r, out, pass ? FW_MATCH_IMPACT : FW_MATCH_SHOT, CREW+i, now - *old, p->pos);
         *old = now;
      }
   const Quad *q = &m->bike;
   out->poses[out->count++] = (fw_match_pose_t){.id = BIKE, .generation = 1, .flags = FW_MATCH_EXACT,
       .position = q->pos, .yaw = q->yaw, .pitch = q->pitch, .roll = q->roll, .score = m->ticks,
       .action = m->phase | m->power << 4 | m->wave << 8 | m->count << 16 | !!m->debug << 20};
   for (int i = 0; i < PROPS; i++)
   {
      // Exact non-camera poses use the four orientation floats for the
      // published quaternion. This avoids Euler wrapping on a tumbling prop.
      const Pose *p = m->prop + i;
      out->poses[out->count++] = (fw_match_pose_t){.id = PROPS_BASE+i, .generation = 1,
          .flags = FW_MATCH_EXACT, .position = p->pos, .yaw = p->q[0], .pitch = p->q[1],
          .roll = p->q[2], .eye_height = p->q[3]};
   }
   for (int i = 0; i < DROPS; i++)
   {
      const Drop *d = m->loot + i;
      if (d->gear.type)
         out->poses[out->count++] = (fw_match_pose_t){.id = ITEMS_BASE+i, .generation = d->serial,
             .position = d->pos, .weapon = d->gear.type};
   }
   for (int i = 0; i < FIELDS; i++)
   {
      const Field *f = m->area + i;
      if (f->type)
         out->poses[out->count++] = (fw_match_pose_t){.id = AREAS+i, .generation = f->serial,
             .position = f->pos, .weapon = f->type, .eye_height = f->time};
   }
}

fw_match_viewer_t *review_viewer(const App *g)
{
   return &g->review->viewer;
}

static const fw_match_pose_t *vehicle(const fw_match_frame_t *frame)
{
   if (frame)
      for (unsigned i = 0; i < frame->pose_count; i++)
         if (frame->poses[i].id == BIKE)
            return frame->poses + i;
   return NULL;
}

// Reconstruct only render inputs, from scratch on every seek. No host
// update, speculative guest movement or physics step runs in this session.
static bool display_frame(App *g)
{
   const fw_match_frame_t *frame = review_viewer(g)->frame;
   const fw_match_pose_t *q = vehicle(frame);
   if (!q)
      return false;
   Simulation *s = g->sim;
   Match *m = &s->m;
   int count = q->action >> 16 & 15, phase = q->action & 15, debug = q->action >> 20 & 1;
   if (count < 1 || count > MAXP || phase < PREP || phase > LOSS)
      return false;
   bool rebuild = count != m->count || m->debug != debug;
   *m = (Match){.count = count, .phase = phase, .debug = debug, .ticks = q->score,
                .power = q->action >> 4 & 3, .wave = q->action >> 8 & 255,
                .bike = {.pos = q->position, .yaw = q->yaw, .pitch = q->pitch, .roll = q->roll}};
   if (rebuild)
      build_lodge(g, count);
   grid_sync(g);
   s->now = m->ticks;
   s->time = s->drawTime = m->ticks * DT;
   for (unsigned j = 0; j < frame->pose_count; j++)
   {
      const fw_match_pose_t *p = frame->poses + j;
      unsigned id = p->id;
      if (!id || id >= END_ID || p->weapon >= ITEMS)
         return false;
      if (id < ROBOTS)
      {
         unsigned avatar = p->action & 15, role = p->action >> 4 & 15, seat = p->action >> 8 & 15;
         if (avatar >= AVATARS || role > ENGINEER || seat > 2)
            return false;
         m->player[id-CREW] = (Player){.in = 1, .pos = p->position, .yaw = p->yaw, .pitch = p->pitch,
             .hp = p->health, .avatar = avatar, .role = role, .seat = seat, .aim = p->action >> 12 & 1,
             .gear = {{.type = p->weapon}}};
         if (seat)
            m->bike.seats[seat-1] = id;
      }
      else if (id < BIKE)
      {
         if (p->weapon > DRONE)
            return false;
         m->enemy[id-ROBOTS] = (Robot){.pos = p->position, .yaw = p->yaw, .kind = p->weapon, .hp = p->health};
      }
      else if (id >= AREAS)
         m->area[id-AREAS] = (Field){.pos = p->position, .type = p->weapon, .time = p->eye_height};
      else if (id >= ITEMS_BASE)
         m->loot[id-ITEMS_BASE] = (Drop){.pos = p->position, .gear.type = p->weapon};
      else if (id >= PROPS_BASE)
         m->prop[id-PROPS_BASE] = (Pose){p->position, {p->yaw, p->pitch, p->roll, p->eye_height}};
   }
   return true;
}

static fw_match_reader_t *open_complete(App *g, const char *path)
{
   fw_match_result_t error;
   fw_match_reader_t *reader = fw_match_open(path, version(g), &error);
   if (!reader)
   {
      fprintf(stderr, "Cannot review match %s (%s)\n", path, fw_match_error(error));
      return NULL;
   }
   const fw_match_pose_t *q = vehicle(fw_match_seek(reader, fw_match_info(reader)->last));
   if (!q || ((q->action & 15) != WIN && (q->action & 15) != LOSS))
   {
      fw_match_close(reader);
      return NULL;
   }
   return reader;
}

bool review_init(App *g)
{
   g->review = fw_alloc_push_struct(g->game->engine, struct Review);
   fw_match_reader_t *reader = NULL;
   if (!strcmp(g->opts.review, "downloaded"))
   {
      char path[FW_MATCH_PATH], file[96];
      if (fw_game_preferences_path("Grenville", "GazNotIncluded", "latest-download.txt", path, sizeof path) &&
          fw_game_preferences_read(path, file, sizeof file) && !strncmp(file, "download-", 9) &&
          !strpbrk(file, "/\\") && fw_game_preferences_path("Grenville", "GazNotIncluded", file, path, sizeof path))
         reader = open_complete(g, path);
   }
   else if (strcmp(g->opts.review, "latest"))
      reader = open_complete(g, g->opts.review);
   else
   {
      // Exclusive offline prefix, no active writer or transfers.
      fw_match_store_t *store = fw_match_store_open(g->opts.history, UINT64_C(512) << 20);
      if (!store)
         return false;
      fw_match_info_t *files = fw_alloc_push_struct_array(g->game->frame, fw_match_info_t, FW_MATCH_FILES);
      unsigned n = fw_match_list(store, files, FW_MATCH_FILES);
      for (unsigned i = 0; i < n && !reader; ++i)
         reader = open_complete(g, files[i].path);
      fw_match_store_close(store);
   }
   if (!reader)
   {
      fprintf(stderr, "No complete compatible match for review\n");
      return false;
   }
   fw_camera_t camera = {.eye = {0, 5, 10}, .pitch = -.4f, .vertical_fov = 1.1f};
   if (!fw_match_viewer_init(review_viewer(g), reader, camera))
   {
      fw_match_close(reader);
      review_viewer(g)->reader = NULL;
      return false;
   }
   const fw_match_info_t *info = fw_match_info(reader);
   printf("Review %" PRIu64 " ticks %" PRIu64 "..%" PRIu64 "\n", info->id, info->first, info->last);
   return display_frame(g);
}

void review_close(App *g)
{
   if (g->review && g->review->scene && g->review->scene->reg)
      fw_entity_registry_close(g->review->scene->reg);
   if (g->opts.review && g->review && review_viewer(g)->reader)
      fw_match_close(review_viewer(g)->reader);
}

void review_update(App *g)
{
   fw_match_viewer_t *vwr = review_viewer(g);
   const fw_match_info_t *info = fw_match_info(vwr->reader);
   fw_match_viewer_update(vwr, DT);
   if (!display_frame(g))
      fw_game_exit(g->game, 1);
   else if ((g->opts.headless && vwr->frame->tick == info->last) ||
            (g->opts.frames && vwr->frame->tick - info->first >= (unsigned)g->opts.frames))
      fw_game_exit(g->game, 0);
}

// Enable the public match service before the listener binds its private
// recorder. The SDK freezes the eligible participants when a match ends.
void review_connect(App *g)
{
   if (!g->guest && !(g->opts.share && g->opts.store))
      return;
   g->sharing = fw_net_replay_enable(g->net, g->opts.store, version(g));
   if (!g->sharing)
   {
      message(g, "Shared match review unavailable");
      return;
   }
   if (!g->review)
      g->review = fw_alloc_push_struct(g->game->engine, struct Review);
}

static void clear_stream(App *g)
{
   struct Review *r = g->review;
   g->spectating = false;
   r->viewer = (fw_match_viewer_t){0};
   r->ready = r->hidden = false;
}

void review_disconnect(App *g)
{
   if (!g->sharing)
      return;
   clear_stream(g);
   g->sharing = false;
   g->review->available = 0;
   g->review->downloading = false;
   g->review->status[0] = 0;
   g->offerIndex = 0;
}

bool review_available(const App *g)
{
   return g->sharing && g->sim->m.phase >= WIN &&
          (g->guest ? fw_net_replay_review_active(g->net) : g->review->available != 0);
}

void review_start(App *g)
{
   if (!review_available(g))
      return;
   if (!g->guest && !fw_net_replay_review_begin(g->net, g->review->available))
   {
      message(g, "Match no longer available");
      return;
   }
   g->review->hidden = false;
   g->replayMenu = false;
   g->spectating = !g->opts.headless;
}

static void finish_download(App *g)
{
   struct Review *r = g->review;
   fw_net_replay_progress_t p = fw_net_replay_progress(g->net);
   if (p.active)
   {
      snprintf(r->status, sizeof r->status, "Saving match   %.1f / %.1f MiB", p.received / 1048576., p.bytes / 1048576.);
      return;
   }
   r->downloading = false;
   if (p.result == FW_MATCH_OK)
   {
      char path[FW_MATCH_PATH];
      bool saved = fw_game_preferences_path("Grenville", "GazNotIncluded", "latest-download.txt", path, sizeof path) &&
                   fw_game_preferences_write(path, r->filename);
      snprintf(r->status, sizeof r->status, "Saved   %s", saved ? "Replays / Latest download" : r->filename);
      printf("Saved match %s\n", r->filename);
   }
   else
      snprintf(r->status, sizeof r->status, "Download failed   %s", fw_match_error(p.result));
   message(g, r->status);
}

void review_download(App *g, uint64_t id)
{
   if (!g->sharing || !g->guest)
      return;
   struct Review *r = g->review;
   if (r->downloading)
   {
      fw_net_replay_cancel(g->net);
      r->downloading = false;
      strcpy(r->status, "Download cancelled");
      return;
   }
   char path[FW_MATCH_PATH];
   snprintf(r->filename, sizeof r->filename, "download-%016" PRIx64 "-%016" PRIx64 ".fwm", id, fw_monotonic_ns());
   if (!id || !fw_game_preferences_path("Grenville", "GazNotIncluded", r->filename, path, sizeof path) ||
       !fw_net_replay_request(g->net, id, path))
   {
      strcpy(r->status, "Could not start download. Check the host connection.");
      return;
   }
   r->downloading = true;
   finish_download(g);
}

const char *download_status(const App *g)
{
   return g->sharing ? g->review->status : "";
}

void review_input(App *g, const fw_game_event_t *e)
{
   struct Review *r = g->review;
   fw_match_viewer_t *viewer = &r->viewer;
   if (fw_game_event_pressed(e) && e->key == FW_KEY_F2 && g->guest && viewer->reader)
   {
      review_download(g, fw_match_info(viewer->reader)->id);
      return;
   }
   if (viewer->reader)
      fw_match_viewer_event(viewer, e, &g->ui);
   if (viewer->exit_requested || (fw_game_event_pressed(e) && e->key == FW_KEY_ESCAPE))
   {
      if (!g->guest)
         fw_net_replay_review_end(g->net);
      clear_stream(g);
      r->hidden = g->guest;
   }
}

const App *review_scene(const App *g)
{
   return g->spectating && g->review->ready ? g->review->scene : NULL;
}

static bool prepare_scene(App *g)
{
   struct Review *r = g->review;
   if (!r->scene)
   {
      // Share immutable art. The viewer owns a separate pose buffer and
      // lighting registry. Neither is reachable from the checkpoint root.
      fw_alloc_t *host = g->game->engine;
      App *scene = r->scene = fw_alloc_push_struct(host, App);
      scene->game = g->game;
      scene->review = r;
      scene->opts.review = "stream";
      scene->map = g->map;
      scene->mist = g->mist;
      scene->lighting = g->lighting;
      scene->lighting.open = false;
      memcpy(scene->model, g->model, sizeof scene->model);
      scene->sim = fw_alloc_push_struct(host, Simulation);
      scene->reg = fw_entity_registry_create_with_groups(host, LAMP_COUNT + 1, 1);
      if (!scene->reg || !grid_bind(scene))
      {
         if (scene->reg)
            fw_entity_registry_close(scene->reg);
         scene->reg = NULL;
         return false;
      }
   }
   r->scene->actors = g->actors;
   r->scene->charactersReady = g->charactersReady;
   return r->scene->reg != NULL;
}

void gren_review_pump(App *g)
{
   struct Review *r = g->review;
   if (r->downloading)
      finish_download(g);
   if (g->opts.headless)
      return;
   // Results still service snapshots, reconnections and the private host
   // recorder. Spectator controls affect only the local presentation.
   if (!fw_net_replay_review_active(g->net) || g->sim->m.phase < WIN)
   {
      if (g->spectating || r->hidden)
         clear_stream(g);
      return;
   }
   if (r->hidden)
      return;
   g->spectating = true;
   g->replayMenu = false;
   // A borrowed reader can disappear on any network pump, even at pause.
   fw_match_reader_t *reader = fw_net_replay_review(g->net);
   fw_match_viewer_t *viewer = &r->viewer;
   if (!reader || reader != viewer->reader)
   {
      r->ready = false;
      *viewer = (fw_match_viewer_t){0};
      fw_camera_t start = {.eye = {0, 5, 10}, .pitch = -.4f, .vertical_fov = 1.1f};
      if (!reader || !fw_match_viewer_init(viewer, reader, start))
      {
         viewer->reader = NULL;
         return;
      }
      viewer->paused = true;
      viewer->back_label = g->guest ? "Results" : "End review";
      viewer->back_hint = g->guest ? "Return to the scoreboard" : "End review for the room";
   }
   fw_match_viewer_update(viewer, DT);
   // A coarse preview has no lodge layout, power or prop rotations. Keep
   // the last complete scene until the requested exact frame arrives.
   if (fw_match_quality(reader) != FW_MATCH_EXACT_FRAME)
      return;
   if (!prepare_scene(g) || !display_frame(r->scene))
   {
      if (!g->guest)
         fw_net_replay_review_end(g->net);
      clear_stream(g);
      r->hidden = g->guest;
      message(g, "Cannot display this match");
   }
   else
      r->ready = true;
}
