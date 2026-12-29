#include "review_internal.h"
#include "fieldwork_world.h"

enum { LAST_POSE_RELEASE = 8, FIRST_WORLD_RELEASE = 9, TRACK_RELEASE = 10, WORLD_RELEASE = TRACK_RELEASE,
       BURST_TICKS = 2 * FW_TICK_RATE, AMBIENT_TICKS = 7 * FW_TICK_RATE };
_Static_assert(FW_SHARED_BYTES + sizeof(fw_surface_history_t) <= FW_MATCH_WORLD_BYTES,
               "Public world and full contact journal must fit together");

fw_match_version_t match_version(const App *g)
{
   return (fw_match_version_t){.game = 0x4752454e, .release = WORLD_RELEASE, .map = g->mapRevision, .schema = FW_SHARED_SCHEMA};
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

void reset_cues(App *g)
{
   g->sim->nextCue = 0;
   memset(g->sim->cues, 0, sizeof g->sim->cues);
   memset(g->sim->tails, 0, sizeof g->sim->tails);
   memset(g->sim->cameras, 0, sizeof g->sim->cameras);
}

// Record before any headless, sound or camera decisions. Keep complete
// contacts including silent pellets, beam endpoints and surface normals.
void record_effect(App *g, Effect e)
{
   if (!g->guest && (e.kind || (unsigned)e.sound < SOUNDS))
      g->sim->cues[g->sim->nextCue++ % CUE_HISTORY] = (RecordedCue){e, g->sim->m.ticks};
}

void record_sound(App *g, int id, V at)
{
   record_effect(g, (Effect){at, at, FX_NONE, id, 0});
}

unsigned review_cue_ticks(unsigned kind)
{
   if (kind >= FX_BULLET && kind <= FX_SMOKE)
      return (kind == FX_SMOKE ? SOOT_SECONDS : MARK_SECONDS) * FW_TICK_RATE;
   // This also covers interaction sparks triggered by a sound alone.
   return kind ? BURST_TICKS : FW_TICK_RATE / 2;
}

// Only the viewer index needs poses. The generated record is authoritative
// for every gameplay value, including cues, inventory and view motion.
void gren_match_sample(const fw_game_t *game, fw_match_sample_t *out)
{
   const App *g = game->state;
   const Simulation *s = g->sim;
   if (!fw_shared_sample(game->level, s, out))
      return;
   // Keep the generated world prefix stable. Only the public mark ring is
   // shared, never physics handles or the interpolation state of each foot.
   size_t size = fw_surface_write(&g->level->tracks.marks, out->world + FW_SHARED_BYTES,
                                  sizeof out->world - FW_SHARED_BYTES);
   if (!size)
   {
      out->failed = true;
      return;
   }
   out->world_bytes += size;
   out->players = s->roster;
   for (unsigned i = 0; i < MAXP; i++)
   {
      const Player *p = s->m.player + i;
      if (!p->in)
         continue;
      const fw_player_t *owner = fw_player_at(&out->players, i);
      out->poses[out->count++] = (fw_match_pose_t){
          .id = owner ? owner->pose : CREW + i, .generation = p->generation, .position = p->pos,
          .flags = FW_MATCH_PLAYER | ((g->sim->teleports & (1u << i)) ? FW_MATCH_CUT : 0),
          .yaw = p->yaw, .pitch = p->pitch, .eye_height = p->hp > 0 ? .62f : -.46f,
          .score = (unsigned)p->kills, .attributes = {p->hp > 0}};
   }
}

// Rebuild from a bounded window on a private clock. Emit old decals first,
// then interleave bursts and ambient emitters exactly as in a live tick.
void review_effects(App *g, const ReviewCues *fx, bool advance)
{
   Simulation *s = g->sim;
   unsigned now = s->now, tick = s->m.ticks;
   float time = s->time;
   // Normal playback keeps the existing particle and decal history.
   // A seek, camera change, skipped tick or rematch rebuilds it below.
   if (advance && !g->opts.headless)
   {
      for (unsigned i = 0; i < fx->count; ++i)
         if (fx->list[i].tick == tick)
            present_effect(g, fx->list[i].effect, 0);
      age_effects(s);
      ambient_tick(g, 0);
      return;
   }
   fw_particles_clear(g->reviewLevel);
   fw_decals_clear(g->reviewLevel);
   memset(s->fx, 0, sizeof s->fx);
   s->nextFx = 0;
   if (g->opts.headless)
      return;
   unsigned i = 0;
   while (i < fx->count && tick - fx->list[i].tick >= BURST_TICKS)
   {
      const RecordedCue *c = fx->list + i++;
      s->effectTick = now - (tick - c->tick);
      surface_mark(g, c->effect);
   }
   unsigned span = now < AMBIENT_TICKS ? now + 1u : AMBIENT_TICKS;
   for (int age = (int)span - 1; age >= 0; --age)
   {
      s->effectTick = s->now = now - age;
      s->time = time - age * DT;
      while (i < fx->count && tick - fx->list[i].tick == (unsigned)age)
      {
         // Live effects age once on the firing tick.
         present_effect(g, fx->list[i++].effect, age + 1);
      }
      if (s->now)
         ambient_tick(g, age);
   }
}

// Match the bounds used by the pose reader. Positions also seed particle
// and decal generators, which convert scaled coordinates to signed integers.
static bool review_position(V p)
{
   return fabsf(p.x) <= 1.e6f && fabsf(p.y) <= 1.e6f && fabsf(p.z) <= 1.e6f;
}

// Reconstruct only render inputs, from scratch on every seek. No host
// update, speculative guest movement or physics step runs in this session.
// Validate indices used by draw, viewmodel, sound and the effect builder
// before touching the last displayed level. The generated reader has
// already checked layout, exact length, booleans and finite numbers.
static bool valid_scene(const App *g, const Simulation *s)
{
   const Match *m = &s->m;
   if (!fw_roster_valid(&s->roster) || m->count < 1 || m->count > MAXP || m->phase < PREP || m->phase > ENDED ||
       (unsigned)m->power > POWER_RESTORED || (unsigned)m->debug > 1 ||
       m->lastBuyer >= MAXP || m->lastItem >= ITEMS || !review_position(m->bike.pos) ||
       m->ticks > s->now || s->nextFx < 0 || !memchr(s->receipt, 0, sizeof s->receipt))
      return false;
   for (unsigned i = 0; i < MAXP; i++)
   {
      const Player *p = m->player + i;
      if (!review_position(p->pos) || (unsigned)p->avatar >= AVATARS || (unsigned)p->role > ENGINEER ||
          (unsigned)p->sel >= COUNT(p->gear) || (unsigned)p->seat > 2 ||
          (unsigned)p->hold > PROPS || (unsigned)p->aim > 1)
         return false;
      for (int j = 0; j < COUNT(p->gear); j++)
         if (p->gear[j].type >= ITEMS || p->gear[j].n > COUNT(p->gear[j].mag))
            return false;
   }
   for (unsigned i = 0; i < 2; i++)
      if ((unsigned)m->bike.seats[i] > MAXP)
         return false;
   for (unsigned i = 0; i < ENEMIES; i++)
      if (!review_position(m->enemy[i].pos) || (unsigned)m->enemy[i].kind > DRONE || (unsigned)m->enemy[i].target >= MAXP)
         return false;
   for (unsigned i = 0; i < DROPS; i++)
      if (!review_position(m->loot[i].pos) || m->loot[i].gear.type >= ITEMS || m->loot[i].gear.n > COUNT(m->loot[i].gear.mag))
         return false;
   for (unsigned i = 0; i < FIELDS; i++)
      if (!review_position(m->area[i].pos) || !review_position(s->tails[i].pos) ||
          (unsigned)m->area[i].type >= ITEMS || (unsigned)s->tails[i].type >= ITEMS)
         return false;
   for (unsigned i = 0; i < PROPS; i++)
      if (!review_position(m->prop[i].pos))
         return false;
   for (unsigned i = 0; i < FALL_IMPACTS; i++)
      if (s->impacts[i].serial && !valid_impact(s->impacts + i))
         return false;
   for (unsigned i = 0; i < FALLS; i++)
      if (s->falls[i].serial && !valid_fall(s->falls + i))
         return false;
   for (unsigned i = 0; i < MAXP; i++)
      if (s->recovery[i] > RECOVERY_TICKS || (s->bodies[i].count &&
          (s->bodies[i].count != LIMBS || !fw_ragdoll_snapshot_valid(&s->bodies[i]) ||
           (character_rig(g, m->player[i].avatar) && s->bodies[i].bones != character_joints(g, m->player[i].avatar)))))
         return false;
   for (unsigned i = 0; i < CUE_HISTORY; i++)
   {
      const Effect *e = &s->cues[i].effect;
      if (!review_position(e->a) || !review_position(e->b) || (unsigned)e->kind >= FX_COUNT || e->sound < -1 || e->sound >= SOUNDS)
         return false;
   }
   return true;
}

static bool display_world(App *g, const fw_match_view_t *viewer, fw_match_scene_t *scene)
{
   const fw_match_frame_t *frame = viewer->frame;
   Simulation *next = fw_alloc_push_struct(g->game->frame, Simulation);
   bool tracks = viewer->info->version.release >= TRACK_RELEASE;
   if (!frame->world || frame->world_bytes < FW_SHARED_BYTES || (!tracks && frame->world_bytes != FW_SHARED_BYTES) ||
       !fw_shared_decode(next, frame->world, FW_SHARED_BYTES) || !valid_scene(g, next) ||
       (frame->players && fw_roster_hash(frame->players, 0) != fw_roster_hash(&next->roster, 0)))
      return false;
   // The decoder validates the entire suffix before replacing any marks.
   // Reuse the viewer journal, even on a cold seek into another layout.
   fw_surface_history_t *marks = &g->level->tracks.marks;
   if (tracks && !fw_surface_read(marks, frame->world + FW_SHARED_BYTES,
                                  frame->world_bytes - FW_SHARED_BYTES, PRINT_TYPES))
      return false;
   if (!tracks)
      marks->serial = 0;
   Simulation *s = g->sim;
   int target = fw_match_player_slot(frame, viewer->target);
   bool outside = viewer->mode != FW_MATCH_EYES || (unsigned)target >= MAXP;
   bool rebuild = s->m.count != next->m.count || s->m.debug != next->m.debug;
   bool advance = !rebuild && g->reviewId == viewer->info->id && g->thirdPerson == outside &&
                  (outside || target == g->input.me) && s->m.ticks + 1 == next->m.ticks &&
                  s->now + 1 == next->now && s->m.run == next->m.run;
   for (unsigned i = 0; i < frame->pose_count; i++)
      if (frame->poses[i].flags & FW_MATCH_CUT)
         advance = false;
   if (rebuild)
   {
      s->m.debug = next->m.debug;
      build_lodge(g, next->m.count);
   }
   // The isolated registry owns its own handles and monotonic switch clock.
   next->grid = s->grid;
   if (advance)
   {
      memcpy(next->fx, s->fx, sizeof s->fx);
      next->nextFx = s->nextFx;
   }
   if (!advance && (rebuild || g->reviewId != viewer->info->id || s->m.ticks != next->m.ticks ||
                    memcmp(s->falls, next->falls, sizeof s->falls) ||
                    memcmp(s->impacts, next->impacts, sizeof s->impacts)))
      clear_falls(g);
   *s = *next;
   grid_sync(g);
   tick_falls(g);
   g->thirdPerson = outside;
   g->input.me = outside ? 0 : target;
   g->recordedMotion = true;
   if (g->input.me)
   {
      const CameraMotion *camera = s->cameras + g->input.me;
      s->view = camera->view;
      s->ads = camera->ads;
      s->hitTime = camera->hitTime;
      s->killTime = camera->killTime;
   }
   s->yaw = self(g)->yaw;
   s->pitch = self(g)->pitch;
   scene->vertical_fov = outside ? 75 * PI / 180 : view_fov(g);
   ReviewCues fx = {0};
   unsigned first = s->nextCue > CUE_HISTORY ? s->nextCue - CUE_HISTORY : 0;
   for (unsigned n = first; n < s->nextCue; n++)
   {
      RecordedCue cue = s->cues[n % CUE_HISTORY];
      if (s->m.ticks - cue.tick < review_cue_ticks(cue.effect.kind))
         fx.list[fx.count++] = cue;
   }
   review_effects(g, &fx, advance);
   g->reviewId = viewer->info->id;
   return true;
}

void review_sound(App *g, int id, V position)
{
   if (id < 0)
      return;
   if (id == S_OUTAGE || id == S_WAVE || id == S_CLEAR || id == S_WIN || id == S_LOSS)
      local_sound(g, id);
   else
      world_sound(g, id, position);
}

static void recorded_audio(App *g, unsigned span)
{
   const Simulation *s = g->matchScene->sim;
   unsigned first = s->nextCue > CUE_HISTORY ? s->nextCue - CUE_HISTORY : 0;
   for (unsigned i = first; i < s->nextCue; ++i)
   {
      const RecordedCue *cue = s->cues + i % CUE_HISTORY;
      if (s->m.ticks - cue->tick < span)
         review_sound(g, cue->effect.sound, cue->effect.a);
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
      fw_physics_t *live = g->acousticWorld ? g->acousticWorld : g->level->world;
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
   bool legacy = view->info->version.release <= LAST_POSE_RELEASE;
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
         legacy_review_audio(g, view, 0, false);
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
            legacy_review_audio(g, view, span, !jump && now != r->tick);
         else
            recorded_audio(g, span);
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
   // Releases 1 through 8 used the original pose schema.
   fw_match_version_t version = match_version(g);
   if (fw_game_match_review(g->game, request, version, (uint64_t[]){FIRST_WORLD_RELEASE}, 1))
      return true;
   version.release = LAST_POSE_RELEASE;
   version.schema = 1;
   return fw_game_match_review(g->game, request, version, (uint64_t[]){7, 6, 5, 4, 3, 2, 1}, 7);
}

static bool prepare_scene(const fw_game_t *game, const fw_match_view_t *viewer, fw_match_scene_t *out)
{
   App *g = game->state;
   if (!g->matchScene)
   {
      // Share immutable art. Keep the viewer's poses, lights and particle
      // clock outside the live world and its checkpoints.
      fw_alloc_t *host = g->game->engine;
      App *scene = g->matchScene = fw_alloc_push_struct(host, App);
      scene->game = g->game;
      scene->map = g->map;
      scene->mist = g->mist;
      scene->lighting = g->lighting;
      scene->lighting.open = false;
      memcpy(scene->model, g->model, sizeof scene->model);
      scene->reviewLevel = fw_world_create(4u << 20);
      if (!scene->reviewLevel)
         return false;
      scene->level = fw_world_new(scene->reviewLevel, Level);
      if (!scene->level)
         return false;
      scene->sim = &scene->level->sim;
      scene->opts.headless = g->opts.headless;
      if (!create_effects(scene->reviewLevel, scene->sim))
         return false;
      scene->reg = fw_entity_registry_create_with_groups(host, LIGHT_ENTITIES, 1);
      if (!scene->reg || !grid_bind(scene))
      {
         if (scene->reg)
            fw_entity_registry_close(scene->reg);
         scene->reg = NULL;
         return false;
      }
   }
   g->matchScene->actors = g->actors;
   g->matchScene->animations = g->animations;
   g->matchScene->charactersReady = g->charactersReady;
   out->state = g->matchScene;
   out->entities = g->matchScene->reg;
   if (!out->entities || !viewer->frame || !viewer->info)
      return false;
   uint64_t release = viewer->info->version.release;
   if (!release || release > WORLD_RELEASE)
      return false;
   bool ready = release >= FIRST_WORLD_RELEASE ? display_world(g->matchScene, viewer, out)
                                                : legacy_frame(g->matchScene, viewer, out);
   if (!ready)
      return false;
   review_audio(g, viewer);
   return true;
}

static void review_draw(const fw_scene_context_t *ctx, fw_scene_draw_t *out)
{
   const App *scene = ctx->state;
   draw(ctx, out);
   out->level = scene->reviewLevel;
}

static void hands(void *state, const fw_view_t *view, fw_frame_overlay_t *out)
{
   App *scene = state;
   atmosphere_resolution(scene->game, view);
   viewmodel(scene, view, 1.f, out);
   combat_overlay(state, out);
}

fw_match_render_ops_t match_render(void)
{
   return (fw_match_render_ops_t){.prepare = prepare_scene, .draw = review_draw, .overlay = hands, .label = marker_label};
}
