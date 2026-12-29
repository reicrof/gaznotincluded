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
   bool tool = o->promptName || o->characters || o->style || o->test || o->playtest || o->autoPlay;
   bool local = !o->host && !joining && !o->hostViewer && !o->review && !tool;
   o->lock = -1;
   o->offline = local;
   o->managed = local || o->hostViewer || (o->host && !tool && (!o->noHistory || o->record));
   bool rewind = local && !o->shared && (o->rewind || option("rewind.txt", false));
   // Rewind needs its own storage alongside the recorder's recovery checkpoints.
   c->rewind_bytes = rewind ? 40u << 20 : 0;
   c->threaded_rewind = rewind;
   c->input = controls_config(local, rewind, !tool && !o->headless && !o->review && !o->hostViewer);
   c->live_session = o->host || joining || o->style;
   c->recording = (fw_game_recording_t){.source = FW_RECORD_DISABLED};
   c->checkpoint = (fw_game_checkpoint_t){0};
   // A shared draft may change content identity every round. Keep these
   // playtests out of the normal match catalog and private timeline.
   if (o->shared)
   {
      o->managed = false;
      c->matches = (fw_game_matches_t){.mode = FW_MATCH_UNMANAGED};
      return true;
   }
   c->matches = (fw_game_matches_t){
       .mode = o->review ? FW_MATCH_READ_ONLY : local || o->host || joining ? FW_MATCH_AUTO_REVIEW : FW_MATCH_UNMANAGED,
       .prefix = o->history, .disk_bytes = UINT64_C(512) << 20,
       .record_effects = true,
       .start_camera = FW_MATCH_EYES, .start_paused = true, .results_first = true,
       .exit_after_ticks = o->review && o->frames > 0 ? (unsigned)o->frames : 0, .return_code = OPEN_HOME};
   if (o->promptName)
      return true;
   if (!o->managed && !o->host && (!o->review || strcmp(o->review, "latest")))
      return true;
   if (o->base)
   {
      if (!*o->base || strlen(o->base) > sizeof o->history - 90)
         return false;
      strcpy(o->history, o->base);
   }
   else if (!fw_game_preferences_path("Grenville", "GazNotIncluded", local ? "solo-v17" : "host-v14",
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
      if (!fw_game_preferences_path("Grenville", "GazNotIncluded", "quicksave-v17.bin", o->slot, sizeof o->slot))
         return false;
      c->checkpoint = (fw_game_checkpoint_t){.tag = "grenville-solo-v17", .app = "GazNotIncluded", .path = o->slot};
   }
   c->recording = (fw_game_recording_t){
       .source = local ? FW_RECORD_LOCAL : o->host ? FW_RECORD_AUTHORITY : FW_RECORD_VIEWER,
       .tag = !o->managed ? NULL : local ? "grenville-solo-v17" : "grenville-host-v14", .path = o->history,
       .memory_limit = 128u << 20, .history_seconds = 300, .checkpoint_seconds = 30, .reports = 5,
       .automatic = !o->noHistory && (o->host || (local && option("history.txt", true))),
       .allow_input = gameplay_input};
   return true;
}

void gren_recording_close(Launch *o)
{
   if (o->lock >= 0)
      close(o->lock);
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
   if (!fw_game_replay_inspect(g->game, name, &details) || details.source != FW_RECORD_AUTHORITY)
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
      if (!g->net || !(o->recover ? fw_game_replay_crash(g->game, 0, false) : play_file(g, o->playback)))
      {
         fprintf(stderr, "Cannot open a compatible offline host recording\n");
         return false;
      }
      return true;
   }
   g->rewindEnabled = fw_game_rewind_info(g->game).capacity != 0;
   if (o->record && !fw_game_replay_record(g->game, NULL))
   {
      fprintf(stderr, "Cannot start manual recording\n");
      return false;
   }
   return true;
}

void recording_tick(App *g)
{
   if (g->sim->now || !g->opts.managed || g->opts.hostViewer)
      return;
   fw_record_status_t st = fw_game_record_status(g->game);
   if (g->opts.headless || g->opts.host)
      printf("History %s automatic=%d manual=%d limit=%zu matches=%d\n",
             g->opts.history, st.automatic, st.manual, st.limit, fw_game_match_view(g->game).available);
   if (st.error && *st.error)
      fprintf(stderr, "%s\n", st.error);
}

void host_playback_status(App *g)
{
   fw_game_t *game = g->game;
   fw_game_replay_info_t r = fw_game_replay_info(game);
   if (r.state == FW_REPLAY_DESYNC || r.state == FW_REPLAY_ERROR)
   {
      fprintf(stderr, "Host replay failed at %" PRIu64 " expected=%" PRIx64 " actual=%" PRIx64 "\n",
              r.divergent_tick, r.expected, r.actual);
      fw_game_exit(game, 1);
   }
   else if (r.state != FW_REPLAY_PLAYING)
      fw_game_exit(game, OPEN_HOME);
}
