#include "grenville.h"
#include <inttypes.h>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

static bool option(const char *file, bool fallback)
{
   char path[1024], value[16];
   return fw_game_preferences_path("Grenville", "GazNotIncluded", file, path, sizeof path) &&
          fw_game_preferences_read(path, value, sizeof value) ? !strcmp(value, "on") : fallback;
}

static bool remember(App *g, const char *file, bool enabled)
{
   char path[1024];
   if (!fw_game_preferences_path("Grenville", "GazNotIncluded", file, path, sizeof path) ||
       !fw_game_preferences_write(path, enabled ? "on" : "off"))
   {
      message(g, "Could not save replay settings");
      return false;
   }
   return true;
}

// One exclusive prefix per host, including the match catalog. An abandoned
// lock file is harmless. The OS releases its lock even after a crash.
static bool host_lock(Launch *o)
{
   char file[1100];
   snprintf(file, sizeof file, "%s.history.lock", o->history);
   o->lock = open(file, O_CREAT | O_RDWR, 0600);
   if (o->lock < 0)
      return false;
   if (!flock(o->lock, LOCK_EX | LOCK_NB))
      return true;
   close(o->lock);
   o->lock = -1;
   return false;
}

bool recording_config(Launch *o, fw_game_config_t *c)
{
   bool joining = o->joinMenu || o->code || o->connect;
   // Scripted drivers modify the world directly, outside the input stream.
   bool tool = o->characters || o->style || o->test || o->playtest || o->autoPlay;
   bool local = !o->host && !joining && !o->hostViewer && !o->review && !tool;
   o->lock = -1;
   o->offline = local;
   o->managed = local || o->hostViewer || (o->host && !tool);
   bool rewind = local && (o->rewind || option("rewind.txt", false));
   // The solo lodge image and worker use about 31 MiB. Reserve enough
   // space for several seconds of deltas within the 128 MiB total.
   c->rewind_bytes = rewind ? 36u << 20 : 0;
   c->threaded_rewind = rewind;
   c->input = controls_config(local, rewind, !tool && !o->headless && !o->review && !o->hostViewer);
   c->live_session = o->host || joining || o->style;
   c->recording = (fw_game_recording_t){.source = FW_RECORD_DISABLED};
   c->checkpoint = (fw_game_checkpoint_t){0};
   if (!o->managed && (!o->review || strcmp(o->review, "latest")))
      return true;
   if (o->base)
   {
      if (!*o->base || strlen(o->base) > sizeof o->history - 90)
         return false;
      strcpy(o->history, o->base);
   }
   else if (!fw_game_preferences_path("Grenville", "GazNotIncluded", local ? "solo-v4" : "host-v1",
                                      o->history, sizeof o->history - 90))
      return false;
   if (o->host || o->review)
   {
      if (!host_lock(o))
      {
         if (o->base || !o->host)
         {
            fprintf(stderr, "Cannot reserve recording base %s\n", o->history);
            return false;
         }
         char suffix[32];
         snprintf(suffix, sizeof suffix, "-%ld", (long)getpid());
         strcat(o->history, suffix);
         if (!host_lock(o))
            return false;
      }
      if (o->review)
         return true;
   }
   if (local)
   {
      if (!fw_game_preferences_path("Grenville", "GazNotIncluded", "quicksave-v4.bin", o->slot, sizeof o->slot))
         return false;
      c->checkpoint = (fw_game_checkpoint_t){.tag = "grenville-solo-v4", .app = "GazNotIncluded", .path = o->slot};
   }
   bool automatic = !o->hostViewer && !o->noHistory && option("history.txt", true);
   if (o->host && !o->matches)
      o->share = option("share-matches.txt", false);
   if (o->host && (o->share || o->matches || option("match-review.txt", false)))
   {
      o->store = fw_match_store_open(o->history, UINT64_C(512) << 20);
      if (!o->store)
         fprintf(stderr, "Match storage unavailable. Private history remains independent.\n");
   }
   c->recording = (fw_game_recording_t){
       .source = local ? FW_RECORD_LOCAL : o->host ? FW_RECORD_AUTHORITY : FW_RECORD_VIEWER,
       .tag = local ? "grenville-solo-v4" : "grenville-host-v1", .path = o->history,
       .memory_limit = (128u << 20) - c->rewind_bytes, .history_seconds = 300, .checkpoint_seconds = 30, .reports = 5,
       .automatic = automatic, .allow_input = gameplay_input, .match_store = o->store};
   return true;
}

void gren_recording_close(Launch *o)
{
   if (o->store)
      fw_match_store_close(o->store);
   if (o->lock >= 0)
      close(o->lock);
   o->store = NULL;
   o->lock = -1;
}

static bool play_file(App *g, const char *name)
{
   char path[1100];
   if (!strcmp(name, "manual") || !strcmp(name, "clip"))
   {
      snprintf(path, sizeof path, "%s%s.replay", g->opts.history, !strcmp(name, "clip") ? ".clip" : "");
      name = path;
   }
   fw_replay_details_t details;
   if (!fw_game_replay_inspect(g->game, name, &details) ||
       details.source != (g->opts.hostViewer ? FW_RECORD_AUTHORITY : FW_RECORD_LOCAL))
      return false;
   return fw_game_replay_play(g->game, name);
}

bool recording_begin(App *g)
{
   Launch *o = &g->opts;
   if (!o->managed)
      return true;
   if (o->hostViewer)
   {
      g->net = fw_net_replay_open(g->game, gameplay_message);
      if (g->net && !o->recover && !o->playback)
      {
         char path[1100];
         g->library = g->replayMenu = true;
         g->hasReport = fw_game_replay_report(g->game, 0, path, sizeof path);
         return true;
      }
      if (!g->net || !(o->recover ? fw_game_replay_crash(g->game, 0, false) : play_file(g, o->playback)))
      {
         fprintf(stderr, "Cannot open a compatible offline host recording\n");
         return false;
      }
      return true;
   }
   char path[1100];
   g->hasReport = fw_game_replay_report(g->game, 0, path, sizeof path);
   g->rewindEnabled = fw_game_rewind_info(g->game).capacity != 0;
   g->shareEnabled = o->host ? o->share : option("share-matches.txt", false);
   g->matchesEnabled = g->shareEnabled || o->matches || option("match-review.txt", false);
   if (o->record && !fw_game_replay_record(g->game, NULL))
   {
      fprintf(stderr, "Cannot start manual recording\n");
      return false;
   }
   return true;
}

void recording_tick(App *g)
{
   if (!g->opts.managed || g->opts.hostViewer || g->notified)
      return;
   g->notified = true;
   fw_record_status_t st = fw_game_record_status(g->game);
   if (g->opts.headless || g->opts.host)
      printf("History %s automatic=%d manual=%d limit=%zu matches=%d\n",
             g->opts.history, st.automatic, st.manual, st.limit, !!g->opts.store);
   if (g->opts.reviewFailed)
      message(g, "No complete compatible match available");
   else if (st.error && *st.error)
      message(g, st.error);
   else if (g->hasReport)
      message(g, "Crash report available in Replays");
   else if (g->opts.host && g->matchesEnabled && !g->opts.store)
      message(g, "Match recording unavailable");
}

// Run after presentation, at a world boundary. Never replace a world while
// the renderer is borrowing it or during a live network update.
void recording_controls(App *g)
{
   fw_game_t *game = g->game;
   if (g->opts.hostViewer && !g->library)
   {
      fw_game_replay_info_t r = fw_game_replay_info(game);
      if (r.state == FW_REPLAY_DESYNC || r.state == FW_REPLAY_ERROR)
      {
         fprintf(stderr, "Host replay failed at %" PRIu64 " expected=%" PRIx64 " actual=%" PRIx64 "\n",
                 r.divergent_tick, r.expected, r.actual);
         fw_game_exit(game, 1);
      }
      else if (r.state != FW_REPLAY_PLAYING)
         fw_game_exit(game, OPEN_HOME);
      return;
   }
   if (!g->opts.managed || g->watching)
      return;
   fw_record_status_t st = fw_game_record_status(game);
   if (g->savingClip && !st.exporting)
   {
      char text[96];
      snprintf(text, sizeof text, "Saved %.1f seconds", (double)st.saved_ticks / FW_TICK_RATE);
      message(g, st.export_failed || !st.saved_ticks ? "Could not save clip" : text);
      g->savingClip = false;
   }
   int action = g->replayAction;
   g->replayAction = 0;
   bool ok = false;
   switch (action)
   {
      case REC_AUTO:
         if (st.manual || st.match_id)
         {
            message(g, "Finish the recording or match before changing history");
            return;
         }
         ok = fw_game_record_automatic(game, !st.automatic);
         if (ok)
            remember(g, "history.txt", !st.automatic);
         break;
      case REC_MANUAL:
         ok = st.manual ? fw_game_replay_stop(game) : fw_game_replay_record(game, NULL);
         if (ok)
            message(g, st.manual ? "Recording saved" : "Recording started");
         break;
      case REC_CLIP:
      case REC_ALL:
         ok = g->savingClip = fw_game_replay_save(game, action == REC_CLIP ? 30 : 0, NULL);
         break;
      case REC_REWIND:
         if (st.manual || st.exporting)
            message(g, "Finish saving or recording before switching rewind");
         else if (remember(g, "rewind.txt", !g->rewindEnabled))
            fw_game_exit(game, OPEN_HOME);
         return;
      case REC_SHARE:
         if (remember(g, "share-matches.txt", !g->shareEnabled))
         {
            g->shareEnabled = !g->shareEnabled;
            g->matchesEnabled = g->shareEnabled || option("match-review.txt", false);
         }
         return;
      case REC_MATCHES:
         if (g->shareEnabled)
         {
            message(g, "Turn off sharing before disabling match recording");
            return;
         }
         if (remember(g, "match-review.txt", !g->matchesEnabled))
            g->matchesEnabled = !g->matchesEnabled;
         return;
      case REC_PLAY:
      case REC_PLAY_CLIP:
         ok = (g->opts.offline || g->library) && play_file(g, action == REC_PLAY ? "manual" : "clip");
         break;
      case REC_CRASH:
         ok = (g->opts.offline || g->library) && fw_game_replay_crash(game, g->reportIndex, false);
         break;
      case REC_DELETE:
      {
         ok = (g->opts.offline || g->library) && fw_game_replay_delete(game, g->reportIndex);
         char path[1100];
         g->reportIndex = 0;
         g->hasReport = fw_game_replay_report(game, 0, path, sizeof path);
         break;
      }
      default:
         return;
   }
   if (ok && g->watching)
      g->library = false;
   if (!ok)
      message(g, "Replay unavailable. Check the recording and its version.");
}
