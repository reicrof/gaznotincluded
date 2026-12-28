#include "grenville.h"
#include <fieldwork/features.h>
#if FW_HAS_COLLABORATION
#include <fieldwork/collaboration.h>
#include <inttypes.h>

// The temporary App has no display, audio device or network connection.
// Its level, registry and match scope belong exclusively to the candidate.
typedef struct
{
   App staged;
   App *active;
   bool restart;
   LodgeMap lodge;
} LodgeCandidate;

static bool prepare(const fw_game_t *game, fw_game_map_t *map)
{
   const App *live = game->state;
   size_t size;
   const void *bytes = fw_editor_map_data(game, &size);
   LodgeCandidate *candidate = map->host = fw_alloc_push_struct(map->storage, LodgeCandidate);
   App *next = &candidate->staged;
   if (!bytes || !lodge_decode(next, &candidate->lodge, bytes, size))
   {
      fprintf(stderr, "Shared map rejected: invalid Grenville layout or lighting\n");
      return false;
   }
   next->mapRevision = fw_replay_hash_bytes(UINT64_C(14695981039346656037), bytes, size);
   next->guest = live->guest;
   if (!replay_init(next, map->level, map->entities) || !grid_bind(next) || !create_effects(map->level, next->sim))
      return false;
   Simulation *s = map->data = next->sim;
   const Simulation *old = live->sim;
   if (!old)
      return true; // Initial load. The normal startup path opens the room.
   candidate->restart = true;
   next->input.players = live->input.players;
   next->input.me = live->input.me;
   s->now = old->now;
   next->input.toggle = live->liveToggle;
   next->input.sens = live->liveSens;
   next->input.local = (Cmd){.waves = live->input.local.waves, .role = live->input.local.role, .avatar = live->input.local.avatar};
   s->m.run = old->m.run;
   s->m.debug = old->m.debug;
   s->m.waves = old->m.waves ? old->m.waves : live->input.local.waves;
   if (next->guest)
   {
      // The first authoritative snapshot builds the guest scene.
      ++s->m.run;
      build_lodge(next, 1);
      return true;
   }
   memcpy(next->input.host.input, live->input.host.input, sizeof next->input.host.input);
   fw_players_clear_bots(&next->input.players);
   s->m.bots = old->m.bots;
   for (int i = 0; i < MAXP; ++i)
   {
      const fw_player_t *player = fw_player_at(&next->input.players.roster, i);
      // Slot zero is the control seat on a dedicated server, with no local pawn.
      if ((!i && dedicated(live)) || !player || (player->flags & FW_PLAYER_RESERVED))
         continue;
      const Player *p = &old->m.player[i];
      s->m.player[i] = (Player){.in = 1, .joined = 1, .avatar = p->avatar, .role = p->role};
   }
   return build_round(next, map->level);
}

static void activate(fw_game_t *game, const fw_game_map_t *map)
{
   App *g = game->state;
   LodgeCandidate *candidate = map->host;
   App *next = &candidate->staged;
   bool restarted = candidate->restart;
   candidate->active = g;
   g->reg = map->entities;
   g->sim = map->data;
   g->level = next->level;
   g->input = next->input;
   g->map = next->map;
   g->mapRevision = next->mapRevision;
   g->lighting = next->lighting;
   g->matchScope = next->matchScope;
   fprintf(stderr, "Grenville %s map %016" PRIx64 " run %u tick %u\n",
           restarted ? "activated" : "loaded", g->mapRevision, g->sim->m.run, g->sim->now);
   if (!restarted)
      return;
   lighting_init(&g->lighting, NULL);
   g->mp = (Multiplayer){.seq = g->mp.seq, .requestId = g->mp.requestId, .lastFrame = g->mp.lastFrame,
                          .lastRole = -1, .lastAvatar = -1};
   g->connected = false;
   g->menuInput = g->startWhenReady = false;
   g->ttl = g->sim->teleports = 0;
   reset_cues(g);
   if (g->guest)
      go(g, ROOM);
   else
   {
      if (g->audio)
         fw_audio_configure_occlusion(g->audio, g->level->world, NULL);
      load_round(g);
      go(g, playing(g) ? GAME : ROOM);
   }
}

static void release(fw_game_map_t *map)
{
   LodgeCandidate *candidate = map->host;
   if (!candidate)
      return;
   App *g = candidate->active ? candidate->active : &candidate->staged;
   if (!g->sim)
      return;
   if (g->audio)
   {
      stop_scene_sound(g);
      guest_acoustics(g, false);
   }
   release_world(g);
   g->map = NULL;
   g->sim = NULL;
   g->level = NULL;
}

const fw_game_map_ops_t lodge_maps = {.prepare = prepare, .activate = activate, .release = release};
#endif
