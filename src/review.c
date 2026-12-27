#include "grenville.h"

// Match files carry poses and positional sound cues. No world images, peer IDs,
// command queues, wallets, private inventory or network traffic.
enum {
   BIKE = ROBOTS + ENEMIES, PROPS_BASE = BIKE + 1,
   ITEMS_BASE = PROPS_BASE + PROPS, AREAS = ITEMS_BASE + DROPS, END_ID = AREAS + FIELDS
};
_Static_assert(END_ID - 1 + AUDIO_HISTORY <= FW_MATCH_POSES, "Match samples must fit without dropping actors");
enum { HEALTH, WEAPON, ACTION }; // Original three FWMATCH1 words, in file order.

fw_match_version_t match_version(const App *g)
{
   return (fw_match_version_t){.game = 0x4752454e, .release = 3, .map = g->mapRevision, .schema = 1};
}

fw_match_version_t match_resume(const fw_game_t *game)
{
   App *g = game->state;
   return playing(g) ? match_version(g) : (fw_match_version_t){0};
}

void gren_mark(App *g, unsigned kind, unsigned actor, unsigned value, V pos)
{
   if (g->game)
      fw_game_match_mark(g->game, (fw_match_event_t){.kind = kind, .actor = actor, .value = value, .origin = pos});
}

void mark_objective(App *g)
{
   const Match *m = &g->sim->m;
   gren_mark(g, MARK_OBJECTIVE, 0, m->phase | m->power << 4 | m->wave << 8, ZERO);
}

// Keep a short history for skipped display frames and accelerated playback.
// Sound sources use exact poses so they never crowd the public marker list.
// The host records them even without a mixer or with the volume muted.
void record_sound(App *g, int id, V at)
{
   if (!g->guest && (unsigned)id < SOUNDS)
      g->audioHistory[g->nextSound++ % AUDIO_HISTORY] = (RecordedSound){at, g->sim->m.ticks, id};
}

void gren_match_sample(const fw_game_t *game, fw_match_sample_t *out)
{
   const App *g = game->state;
   const Match *m = &g->sim->m;
   out->players = g->sim->players.roster;
   for (int id = CREW; id < BIKE; id++)
   {
      const Player *p = id < ROBOTS ? &m->player[id - CREW] : NULL;
      const Robot *b = p ? NULL : &m->enemy[id - ROBOTS];
      if (p ? !p->in : b->hp <= 0)
         continue;
      const Gear *gear = p ? &p->gear[(unsigned)p->sel < 5 ? p->sel : 0] : NULL;
      const fw_player_t *owner = p ? fw_player_at(&out->players, id - CREW) : NULL;
      unsigned gen = p ? p->generation : (unsigned)m->wave + 1;
      V pos = p ? p->pos : b->pos;
      bool cut = p && (g->teleports & (1u << (id - CREW)));
      fw_match_pose_t *pose = &out->poses[out->count++];
      *pose = (fw_match_pose_t){.id = owner ? owner->pose : (unsigned)id, .generation = gen, .position = pos,
          .flags = (p ? FW_MATCH_PLAYER : 0) | (cut ? FW_MATCH_CUT : 0),
          .yaw = p ? p->yaw : b->yaw, .pitch = p ? p->pitch : 0,
          .attributes[HEALTH] = p ? (unsigned)ceilf(fmaxf(p->hp, 0)) : (unsigned)b->hp,
          .eye_height = p && p->hp > 0 ? .62f : -.46f,
          .attributes[WEAPON] = p ? gear->type : b->kind,
          .score = p ? p->kills : 0,
          // Keep weapon motion seekable without advancing the live hands.
          .attributes[ACTION] = p ? p->avatar | p->role << 4 | p->seat << 8 | !!p->aim << 12 | !!p->hold << 13 |
              (unsigned)roundf(p->kick * 60) << 14 | (unsigned)roundf(p->swipe * 60) << 18 |
              (unsigned)roundf(clamp(p->load * 60, 0, 511)) << 23 : 0};
      // Encode only the visible reload decisions, without magazine counts.
      if (p && p->load > 0 && gear->type >= PISTOL && gear->type <= FIELD)
      {
         bool more = gear->type >= BENELLI && gear->ammo + 1 < item[gear->type].cap && gear->shells > 1;
         pose->attributes[ACTION] |= !!gear->ammo << 6 | more << 7;
      }
   }
   const Quad *q = &m->bike;
   out->poses[out->count++] = (fw_match_pose_t){.id = BIKE, .generation = 1, .flags = FW_MATCH_EXACT,
       .position = q->pos, .yaw = q->yaw, .pitch = q->pitch, .roll = q->roll, .score = m->ticks,
       .attributes[HEALTH] = (unsigned)roundf(clamp(fabsf(q->speed), 0, 32) * 100) |
           (unsigned)roundf(clamp(q->slip, 0, 1) * 255) << 16 | (unsigned)!!q->powering << 24,
       .attributes[ACTION] = m->phase | m->power << 4 | m->wave << 8 | m->count << 16 | !!m->debug << 20};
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
             .position = d->pos, .attributes[WEAPON] = d->gear.type};
   }
   for (int i = 0; i < FIELDS; i++)
   {
      const Field *f = m->area + i;
      if (f->type)
         out->poses[out->count++] = (fw_match_pose_t){.id = AREAS+i, .generation = f->serial,
             .position = f->pos, .attributes[WEAPON] = f->type, .eye_height = f->time};
   }
   unsigned first = g->nextSound > AUDIO_HISTORY ? g->nextSound - AUDIO_HISTORY : 0;
   for (unsigned n = first; n < g->nextSound; n++)
   {
      unsigned slot = n % AUDIO_HISTORY;
      const RecordedSound *cue = &g->audioHistory[slot];
      if (m->ticks - cue->tick < AUDIO_TICKS)
         out->poses[out->count++] = (fw_match_pose_t){.id = END_ID + slot, .generation = 1,
             .flags = FW_MATCH_EXACT, .position = cue->pos, .score = cue->tick, .attributes[HEALTH] = cue->id};
   }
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
static bool display_frame(App *g, const fw_match_view_t *viewer, fw_match_scene_t *scene)
{
   const fw_match_frame_t *frame = viewer->frame;
   const fw_match_pose_t *q = vehicle(frame);
   if (!q)
      return false;
   Simulation *s = g->sim;
   Match *m = &s->m;
   int count = q->attributes[ACTION] >> 16 & 15, phase = q->attributes[ACTION] & 15, debug = q->attributes[ACTION] >> 20 & 1;
   if (count < 1 || count > MAXP || phase < PREP || phase > ENDED)
      return false;
   bool rebuild = count != m->count || m->debug != debug;
   *m = (Match){.count = count, .phase = phase, .debug = debug, .ticks = q->score,
                .power = q->attributes[ACTION] >> 4 & 3, .wave = q->attributes[ACTION] >> 8 & 255,
                .bike = {.pos = q->position, .yaw = q->yaw, .pitch = q->pitch, .roll = q->roll}};
   unsigned motor = q->attributes[HEALTH];
   m->bike.speed = (motor & 65535) * .01f;
   m->bike.slip = (motor >> 16 & 255) / 255.f;
   m->bike.powering = motor >> 24 & 1;
   if (rebuild)
      build_lodge(g, count);
   grid_sync(g);
   s->time = m->ticks * DT;
   bool cut = false;
   for (unsigned j = 0; j < frame->pose_count; j++)
   {
      const fw_match_pose_t *p = frame->poses + j;
      unsigned id = p->id;
      cut |= (p->flags & FW_MATCH_CUT) != 0;
      if (id >= END_ID)
      {
         if (id >= END_ID + AUDIO_HISTORY || p->attributes[HEALTH] >= SOUNDS ||
             viewer->info->version.release < 3 || m->ticks - p->score >= AUDIO_TICKS)
            return false;
         continue;
      }
      if (!id || p->attributes[WEAPON] >= ITEMS)
         return false;
      if (id < ROBOTS)
      {
         unsigned action = p->attributes[ACTION];
         unsigned avatar = action & 15, role = action >> 4 & 3, seat = action >> 8 & 15;
         int slot = fw_match_player_slot(frame, id);
         if ((unsigned)slot >= MAXP || avatar >= AVATARS || role > ENGINEER || seat > 2)
            return false;
         m->player[slot] = (Player){.in = 1, .pos = p->position, .yaw = p->yaw, .pitch = p->pitch,
             .hp = p->attributes[HEALTH], .avatar = avatar, .role = role, .seat = seat, .aim = p->attributes[ACTION] >> 12 & 1,
             .hold = p->attributes[ACTION] >> 13 & 1, .kick = (p->attributes[ACTION] >> 14 & 15) / 60.f,
             .swipe = (p->attributes[ACTION] >> 18 & 31) / 60.f, .load = (p->attributes[ACTION] >> 23) / 60.f,
             .gear = {{.type = p->attributes[WEAPON], .ammo = action >> 6 & 1, .shells = (action >> 7 & 1) * 2}}};
         if (seat)
            m->bike.seats[seat-1] = slot + 1;
      }
      else if (id < BIKE)
      {
         if (p->attributes[WEAPON] > DRONE)
            return false;
         m->enemy[id-ROBOTS] = (Robot){.pos = p->position, .yaw = p->yaw, .kind = p->attributes[WEAPON], .hp = p->attributes[HEALTH]};
      }
      else if (id >= AREAS)
         m->area[id-AREAS] = (Field){.pos = p->position, .type = p->attributes[WEAPON], .time = p->eye_height};
      else if (id >= ITEMS_BASE)
         m->loot[id-ITEMS_BASE] = (Drop){.pos = p->position, .gear.type = p->attributes[WEAPON]};
      else if (id >= PROPS_BASE)
         m->prop[id-PROPS_BASE] = (Pose){p->position, {p->yaw, p->pitch, p->roll, p->eye_height}};
   }
   // Reset movement across seeks beyond the maximum playback speed (4x).
   if (cut || s->now != m->ticks || rebuild)
   {
      if (cut || rebuild || m->ticks < s->now || m->ticks - s->now > 4)
         memset(s->gait, 0, sizeof s->gait);
      gaits_tick(g);
      s->now = m->ticks;
   }
   g->thirdPerson = viewer->mode != FW_MATCH_EYES;
   int target = fw_match_player_slot(frame, viewer->target);
   if (viewer->mode == FW_MATCH_EYES && (unsigned)target < MAXP)
   {
      s->me = target;
      s->ads = self(g)->aim;
      scene->vertical_fov = view_fov(g);
   }
   else
      scene->vertical_fov = 75 * PI / 180;
   return true;
}

// Releases 1 and 2 only have gameplay markers and (from release 2) hand
// animations. Use the visible weapon for reports and infer other contacts
// only between adjacent poses, never across a seek.
static void legacy_audio(App *g, const fw_match_frame_t *frame, unsigned span, bool continuous)
{
   ReviewAudio *r = &g->reviewAudio;
   App *scene = g->matchScene;
   Match *m = &scene->sim->m;
   bool fired[MAXP] = {0};
   if (span)
      for (unsigned j = 0; j < frame->event_count; ++j)
      {
         const fw_match_event_t *e = frame->events + j;
         unsigned i = e->actor - CREW;
         if (e->kind == MARK_SHOT && i < MAXP)
            fired[i] = true;
         if (e->kind == MARK_KILL)
            world_sound(g, S_BREAK, e->origin);
         if (e->kind == MARK_IMPACT)
            world_sound(g, S_SPARKS, e->origin);
      }
   for (int i = 0; i < MAXP; i++)
   {
      Player *p = &m->player[i], *old = &r->players[i];
      int gun = held(p)->type;
      if (p->in && span && (fired[i] || (continuous && p->kick > old->kick) ||
                             (r->includeStart && old->kick > .14f)))
         world_sound(g, shot_sound(gun, m->ticks / 3 + i), eye(p));
      if (continuous && old->in && p->in)
      {
         if (p->hp < old->hp)
            world_sound(g, p->hp ? S_HURT : S_DOWN, p->pos);
         if (p->swipe > old->swipe)
            world_sound(g, gun == AXE ? S_AXE : gun ? S_BASH : S_PUNCH, eye(p));
         if (p->load > 0 && p->load < old->load && gun == held(old)->type)
            for (float t = old->load; t > p->load + DT * .5f; t -= DT)
               world_sound(g, load_sound(held(p), t), eye(p));
      }
      *old = *p;
   }
   if (continuous)
   {
      if (m->phase != r->phase)
         local_sound(g, phase_sound(m->phase));
      if (r->power && !scene->sim->grid.powered)
         local_sound(g, S_OUTAGE);
      movement_sound(g, scene);
   }
   r->phase = m->phase;
   r->power = scene->sim->grid.powered;
}

static void recorded_audio(App *g, const fw_match_frame_t *frame, unsigned now, unsigned span)
{
   for (unsigned j = 0; j < frame->pose_count; j++)
   {
      const fw_match_pose_t *p = frame->poses + j;
      if (p->id < END_ID || now - p->score >= span)
         continue;
      int id = p->attributes[HEALTH];
      if (id == S_OUTAGE || id == S_WAVE || id == S_CLEAR || id == S_WIN || id == S_LOSS)
         local_sound(g, id);
      else
         world_sound(g, id, p->position);
   }
}

void review_audio(App *g, const fw_match_view_t *view)
{
   if (!g->audio)
      return;
   ReviewAudio *r = &g->reviewAudio;
   if (r->active != view->active)
   {
      stop_scene_sound(g);
      *r = (ReviewAudio){.active = view->active};
      // Live doors and props don't describe the recorded scene.
      fw_physics_t *live = g->acousticWorld ? g->acousticWorld : g->sim->world;
      fw_audio_configure_occlusion(g->audio, r->active ? NULL : live, NULL);
   }
   if (!r->active)
      return;
   bool exact = view->frame && view->quality == FW_MATCH_EXACT_FRAME && g->matchScene;
   if (!exact)
   {
      if (r->running || r->ending)
         stop_scene_sound(g);
      r->running = r->ending = r->anchored = false;
      return;
   }
   App *scene = g->matchScene;
   unsigned now = scene->sim->m.ticks;
   bool legacy = view->info->version.release < 3;
   bool jump = !r->anchored || now < r->tick || now - r->tick > AUDIO_TICKS;
   // Fieldwork automatically pauses as it advances onto the final frame.
   // Let the last shot or victory cue ring out, then silence it on any seek.
   bool finish = view->paused && r->running && !jump && now > r->tick && view->frame->tick == view->info->last;
   if (r->ending && (!view->paused || now != r->tick))
   {
      stop_scene_sound(g);
      r->ending = false;
   }
   if (view->paused && !finish)
   {
      if (r->running)
         stop_scene_sound(g);
      r->running = false;
      // Starting on a shot marker includes the shot. A simple pause and
      // resume on the same tick must not play it twice.
      if (jump || now != r->tick)
         r->includeStart = true;
      if (legacy)
         legacy_audio(g, view->frame, 0, false);
   }
   else
   {
      if (jump && r->running)
         stop_scene_sound(g);
      r->listener = view->camera.eye;
      mix_scene(g, scene, view->camera);
      unsigned span = jump ? 1 : now - r->tick + r->includeStart;
      if (span)
      {
         if (legacy)
            legacy_audio(g, view->frame, span, !jump && now != r->tick);
         else
            recorded_audio(g, view->frame, now, span);
      }
      if (finish)
         stop_scene_loops(g);
      r->ending = finish;
      r->running = !finish;
      r->includeStart = false;
   }
   r->anchored = true;
   r->tick = now;
}

static const char *marker_label(uint32_t kind)
{
   static const char *const names[] = {
       [MARK_SHOT] = "Shot", [MARK_KILL] = "Robot destroyed", [MARK_SPAWN] = "Spawn",
       [MARK_IMPACT] = "Hit", [MARK_OBJECTIVE] = "Wave or power change"};
   return kind < COUNT(names) ? names[kind] : NULL;
}

bool review_file(App *g)
{
   const char *request = g->opts.review;
   char path[FW_MATCH_PATH], file[96];
   if (!strcmp(request, "downloaded"))
   {
      if (!fw_game_preferences_path("Grenville", "GazNotIncluded", "latest-download.txt", path, sizeof path) ||
          !fw_game_preferences_read(path, file, sizeof file) || strncmp(file, "download-", 9) || strpbrk(file, "/\\") ||
          !fw_game_preferences_path("Grenville", "GazNotIncluded", file, path, sizeof path))
         return false;
      request = path;
   }
   else if (!strcmp(request, "latest"))
      request = NULL;
   // Release 1 leaves the weapon animation bits at zero. Release 2 added
   // hand animations. Neither version carries individual sound sources.
   return fw_game_match_review(g->game, request, match_version(g), (uint64_t[]){2, 1}, 2);
}

static bool prepare_scene(const fw_game_t *game, const fw_match_view_t *viewer, fw_match_scene_t *out)
{
   App *g = game->state;
   if (!g->matchScene)
   {
      // Share immutable art. The viewer owns a separate pose buffer and
      // lighting registry. Neither is reachable from the checkpoint root.
      fw_alloc_t *host = g->game->engine;
      App *scene = g->matchScene = fw_alloc_push_struct(host, App);
      scene->game = g->game;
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
   g->matchScene->actors = g->actors;
   g->matchScene->charactersReady = g->charactersReady;
   out->state = g->matchScene;
   out->entities = g->matchScene->reg;
   if (!out->entities || !display_frame(g->matchScene, viewer, out))
      return false;
   review_audio(g, viewer);
   return true;
}

static void hands(void *state, const fw_view_t *view, fw_frame_overlay_t *out)
{
   viewmodel(state, view, out);
}

fw_match_render_ops_t match_render(void)
{
   return (fw_match_render_ops_t){.prepare = prepare_scene, .draw = draw, .overlay = hands, .label = marker_label};
}
