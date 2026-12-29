#include "poses.h"
#include "fieldwork_world.h"

enum { WORLD_RELEASE = 15 };
_Static_assert(FW_SHARED_BYTES + sizeof(fw_surface_history_t) + FW_MATCH_EFFECT_HEADER +
               FW_MATCH_CUE_HEADER + FW_MATCH_AMBIENT_HEADER + FW_ACTIVE_EFFECTS * FW_MATCH_CUE_BYTES +
               GRENVILLE_BURSTS * FW_MATCH_BURST_BYTES + GRENVILLE_DECALS * FW_MATCH_STAMP_BYTES <= FW_MATCH_WORLD_BYTES,
               "Public world, full contact journal and catalog effects must fit together");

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

// Only the viewer index needs poses. The generated record is authoritative
// for gameplay values, inventory and view motion. Fieldwork appends FX.
void gren_match_sample(const fw_game_t *game, fw_match_sample_t *out)
{
   const App *g = game->state;
   const Simulation *s = g->sim;
   if (!fw_shared_sample(game->level, s, out))
      return;
   // Only the public mark ring is shared, never physics handles or the
   // interpolation state of each foot.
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

// Keep recorded positions within the scene's supported coordinate range.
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
      if (!review_position(m->area[i].pos) || (unsigned)m->area[i].type >= ITEMS)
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
   for (int i = 0; i < COUNT(s->fx); ++i)
   {
      const Effect *e = s->fx + i;
      if (!review_position(e->a) || !review_position(e->b) || (unsigned)e->kind >= FX_COUNT ||
          e->sound < -1 || e->sound >= SOUNDS || fabsf(e->time) > 10)
         return false;
   }
   return true;
}

static bool display_world(App *g, const fw_match_view_t *viewer, fw_match_scene_t *scene)
{
   const fw_match_frame_t *frame = viewer->frame;
   Simulation *next = fw_alloc_push_struct(g->game->frame, Simulation);
   if (!frame->world || frame->world_bytes <= FW_SHARED_BYTES ||
       !fw_shared_decode_scene(next, frame->world, FW_SHARED_BYTES) || !valid_scene(g, next) ||
       (frame->players && fw_roster_hash(frame->players, 0) != fw_roster_hash(&next->roster, 0)))
      return false;
   // The decoder validates the entire suffix before replacing any marks.
   // Reuse the viewer journal, even on a cold seek into another layout.
   fw_surface_history_t *marks = &g->level->tracks.marks;
   if (!fw_surface_read(marks, frame->world + FW_SHARED_BYTES,
                       frame->world_bytes - FW_SHARED_BYTES, PRINT_TYPES))
      return false;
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
   if (!advance && (rebuild || g->reviewId != viewer->info->id || s->m.ticks != next->m.ticks ||
                    memcmp(s->falls, next->falls, sizeof s->falls) ||
                    memcmp(s->impacts, next->impacts, sizeof s->impacts)))
      clear_falls(g);
   *s = *next;
   g->input.players.roster = next->roster;
   grid_sync(g);
   tick_falls(g);
   g->thirdPerson = outside;
   g->input.me = outside ? 0 : target;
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
   // The world already contains the transient lights, beams and pickups.
   // The recorded muzzle origin is independent of the selected camera.
   for (int i = 0; i < COUNT(s->fx); ++i)
   {
      Effect *e = s->fx + i;
      if (e->kind == FX_MUZZLE)
         e->a = outside ? e->b : display_muzzle(g, e->b);
   }
   g->reviewId = viewer->info->id;
   return true;
}

// Fieldwork owns recorded voices, seeks and the playback clock. Only the
// lodge's dynamic ambience and live-world occlusion depend on game state.
void review_audio(App *g, const fw_match_view_t *view)
{
   if (!g->audio)
      return;
   ReviewAudio *r = &g->reviewAudio;
   if (r->active != view->active)
   {
      stop_scene_sound(g);
      *r = (ReviewAudio){.active = view->active};
      fw_physics_t *live = g->acousticWorld ? g->acousticWorld : g->level->world;
      fw_audio_configure_occlusion(g->audio, r->active ? NULL : live, NULL);
   }
   if (!r->active)
      return;
   bool running = !view->paused && view->frame && view->quality == FW_MATCH_EXACT_FRAME;
   if (running)
      mix_scene(g, g->matchScene, view->camera);
   else
   {
      if (r->running)
         stop_scene_sound(g);
      sound_listener(g, view->camera);
   }
   r->running = running;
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
   return fw_game_match_review(g->game, request, match_version(g), NULL, 0);
}

static bool prepare_scene(const fw_game_t *game, const fw_match_view_t *viewer, fw_match_scene_t *out)
{
   App *g = game->state;
   if (!viewer->frame || !viewer->info)
      return false;
   fw_match_version_t expected = match_version(g), version = viewer->info->version;
   if (version.game != expected.game || version.release != expected.release ||
       version.map != expected.map || version.schema != expected.schema ||
       !viewer->frame->effects || viewer->frame->effect_bytes < FW_MATCH_EFFECT_HEADER + FW_MATCH_CUE_HEADER)
      return false;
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
   out->sounds = NULL;
   out->sound_count = 0;
   if (!out->entities || !display_world(g->matchScene, viewer, out))
      return false;
   review_audio(g, viewer);
   return true;
}

static void hands(void *state, const fw_view_t *view, fw_frame_overlay_t *out)
{
   App *scene = state;
   atmosphere_resolution(scene->game, view);
   viewmodel(scene, view, 1.f, out);
   combat_overlay(state, view, out);
}

fw_match_render_ops_t match_render(void)
{
   return (fw_match_render_ops_t){.prepare = prepare_scene, .draw = draw, .overlay = hands, .label = marker_label};
}
