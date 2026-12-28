#include "poses.h"
#include "fieldwork_world.h"

_Static_assert(FW_SHARED_BYTES <= (int)FW_MATCH_WORLD_BYTES, "Increase the match world bound");

// Identifiers for the camera index and the legacy releases 1–8 pose reader.
enum {
   BIKE = ROBOTS + ENEMIES, PROPS_BASE = BIKE + 1,
   ITEMS_BASE = PROPS_BASE + PROPS, AREAS = ITEMS_BASE + DROPS, END_ID = AREAS + FIELDS,
   // Releases 3 and 4 each had two layouts in development. The effects
   // prototype used separate tail rows. Release 7 keeps tails with fields.
   HANDS = END_ID, BODY = HANDS + MAXP, TAILS = BODY + MAXP, OLD_CUES = TAILS + FIELDS,
   FALL_BASE = END_ID + 8 * 3, CUES = FALL_BASE + 2 * FALLS * ENEMIES * DRONE,
   IMPACTS = CUES + CUE_HISTORY,
   DROP_ROWS = (DROPS + 2) / 3,
   TAIL_TICKS = 3 * FW_TICK_RATE, OLD_SOUNDS = 96, BURST_TICKS = 2 * FW_TICK_RATE, AMBIENT_TICKS = 7 * FW_TICK_RATE
};
_Static_assert(TAILS <= FALL_BASE, "Camera and fall IDs must not overlap");
_Static_assert(END_ID - 1 - DROPS + DROP_ROWS + 2 * MAXP + 2 * FALLS + FALL_IMPACTS + 24 <= FW_MATCH_POSES,
               "Reserve room for every actor, fall, item, field, impact and at least 24 recent cues");
_Static_assert(ITEMS <= 256, "Each drop type fits in one byte");
_Static_assert(sizeof(V) == sizeof(((fw_match_pose_t *)0)->attributes), "One vector per attribute block");
enum { HEALTH, WEAPON, ACTION }; // Original three FWMATCH1 words, in file order.

fw_match_version_t match_version(const App *g)
{
   return (fw_match_version_t){.game = 0x4752454e, .release = 9, .map = g->mapRevision, .schema = FW_SHARED_SCHEMA};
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

static unsigned cue_ticks(unsigned kind)
{
   if (kind >= FX_BULLET && kind <= FX_SMOKE)
      return (kind == FX_SMOKE ? SOOT_SECONDS : MARK_SECONDS) * FW_TICK_RATE;
   // This also covers interaction sparks triggered by a sound alone.
   return kind ? BURST_TICKS : FW_TICK_RATE / 2;
}

static Gait decode_gait(unsigned bits)
{
   return (Gait){.stride = (bits & 255) * (2 * PI / 255), .weight = (bits >> 8 & 255) / 255.f,
       .speed = (bits >> 16 & 255) / 32.f, .travel = forward((bits >> 24) * (2 * PI / 255) - PI)};
}

static bool restore_drops(Match *m, const fw_match_pose_t *p)
{
   unsigned first = 3 * (p->id - ITEMS_BASE);
   if (first >= DROPS || p->score >> 24)
      return false;
   V pos[3] = {p->position, v(p->yaw, p->pitch, p->roll), ZERO};
   memcpy(&pos[2], p->attributes, sizeof(V));
   for (unsigned j = 0; j < 3; ++j)
   {
      unsigned type = p->score >> (8 * j) & 255;
      if (!type)
         continue;
      if (type >= ITEMS || first + j >= DROPS || !(len(pos[j]) < 1e6f))
         return false;
      m->loot[first+j] = (Drop){.pos = pos[j], .gear.type = type};
   }
   return true;
}

// Only the viewer index needs poses. The generated record is authoritative
// for every gameplay value, including cues, inventory and view motion.
void gren_match_sample(const fw_game_t *game, fw_match_sample_t *out)
{
   const App *g = game->state;
   const Simulation *s = g->sim;
   if (!fw_shared_sample(game->level, s, out))
      return;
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

static const fw_match_pose_t *vehicle(const fw_match_frame_t *frame)
{
   if (frame)
      for (unsigned i = 0; i < frame->pose_count; i++)
         if (frame->poses[i].id == BIKE)
            return frame->poses + i;
   return NULL;
}

typedef struct
{
   unsigned slots, audio; // Slot stride for paired falls and first sound/cue ID, zero if absent.
   bool effects, triples;
} ReviewLayout;

static ReviewLayout review_layout(const fw_match_view_t *view)
{
   uint64_t release = view->info->version.release;
   if (release >= 7)
      return (ReviewLayout){.slots = FALLS, .audio = CUES, .effects = true};
   if (release == 6)
      return (ReviewLayout){.slots = FALLS, .audio = CUES};
   if (release == 5)
      return (ReviewLayout){.slots = FALLS};
   if (release == 4)
   {
      // Only the effects prototype recorded per-player camera rows or
      // a scene clock in the ATV. The other layout used 64 fall pairs.
      for (unsigned i = 0; i < view->frame->pose_count; ++i)
      {
         const fw_match_pose_t *p = view->frame->poses + i;
         if ((p->id >= HANDS && p->id < TAILS) ||
             (p->id == BIKE && (p->attributes[WEAPON] || p->generation != 1 || p->eye_height)))
            return (ReviewLayout){.audio = OLD_CUES, .effects = true};
      }
      return (ReviewLayout){.slots = 64};
   }
   if (release == 3)
   {
      // Positional sounds have a fixed generation and no motion data.
      for (unsigned i = 0; i < view->frame->pose_count; ++i)
      {
         const fw_match_pose_t *p = view->frame->poses + i;
         if (p->id >= END_ID && (p->generation != 1 || p->yaw || p->pitch || p->roll || p->eye_height ||
                                p->attributes[WEAPON] || p->attributes[ACTION]))
            return (ReviewLayout){.triples = true};
      }
      return (ReviewLayout){.audio = END_ID};
   }
   return (ReviewLayout){0};
}

static bool is_cue(ReviewLayout layout, unsigned id)
{
   return layout.audio && id >= layout.audio && id - layout.audio < (layout.effects ? CUE_HISTORY : OLD_SOUNDS);
}

static bool gun_report(int sound)
{
   for (int gun = PISTOL; gun <= FIELD; gun++)
      if (sound == shot_sound(gun, 1) || sound == shot_sound(gun, 2))
         return true;
   return false;
}

// Older releases did not preserve contacts. Use only known positions.
// In particular, a shot marker cannot tell us where a pellet landed.
static Effect legacy_effect(const App *g, const fw_match_pose_t *p)
{
   int id = p->attributes[HEALTH];
   Effect e = {p->position, p->position, FX_NONE, id, 0};
   if (gun_report(id))
      e.kind = FX_MUZZLE;
   else if (id == S_BREAK || id == S_FRAG || id == S_SMOKE || id == S_MOLOTOV)
      e.kind = FX_BLAST;
   else if (id == S_SPARKS || id == S_CRITICAL || id == S_CLASH || id == S_SMASH || id == S_SLAM ||
            id == S_METAL_HIT || id == S_WOOD_HIT || id == S_SOFT_HIT)
      e.kind = FX_SPARK;
   else if (id == S_DEPOSIT)
   {
      e.kind = FX_DEPOSIT;
      e.b = sub(g->map->controls[CONTROL_STORE], v(.465f, 0, 0));
   }
   return e;
}

typedef struct
{
   // A generated frame carries the entire cue ring. Legacy frames can
   // also synthesize a muzzle cue for each player and each recent tick.
   RecordedCue list[CUE_HISTORY + MAXP * MUZZLE_TICKS];
   unsigned count;
} ReviewCues;
_Static_assert((int)CUE_HISTORY >= FW_MATCH_POSES, "Allow every legacy pose to be a cue");

static void legacy_visuals(App *g, const fw_match_view_t *view, ReviewCues *fx, bool audio)
{
   unsigned reports[MUZZLE_TICKS] = {0};
   Match *m = &g->sim->m;
   for (unsigned i = 0; i < fx->count; ++i)
      if (fx->list[i].effect.kind == FX_MUZZLE && m->ticks - fx->list[i].tick < MUZZLE_TICKS)
         ++reports[m->ticks - fx->list[i].tick];

   if (!audio)
      for (unsigned i = 0; i < view->frame->event_count && fx->count < COUNT(fx->list); ++i)
      {
         const fw_match_event_t *e = view->frame->events + i;
         if (e->kind == MARK_KILL)
            fx->list[fx->count++] = (RecordedCue){{e->origin, e->origin, FX_BLAST, -1, 0}, m->ticks};
      }

   // The marker timeline extends beyond the release 3 audio history.
   uint64_t tick = view->frame->tick;
   uint64_t now = tick - (m->phase == ENDED && tick > 0);
   uint64_t first = now >= MUZZLE_TICKS ? now - MUZZLE_TICKS + 1 : 0;
   unsigned lo = 0, hi = view->marker_count;
   while (lo < hi)
   {
      unsigned mid = lo + (hi - lo) / 2;
      if (view->markers[mid].tick < first)
         lo = mid + 1;
      else
         hi = mid;
   }
   for (unsigned i = lo; i < view->marker_count && view->markers[i].tick <= now; ++i)
   {
      const fw_match_marker_t *mark = view->markers + i;
      unsigned slot = mark->actor - CREW, age = now - mark->tick;
      if (slot >= MAXP || age > m->ticks || !m->player[slot].in)
         continue;
      if (mark->kind == MARK_IMPACT && !g->thirdPerson && slot == (unsigned)g->input.me)
         g->sim->hitTime = fmaxf(0, .14f - age * DT);
      if (mark->kind != MARK_SHOT)
         continue;
      if (reports[age])
      {
         --reports[age];
         continue;
      }
      V at = shot_origin(&m->player[slot]);
      if (fx->count == COUNT(fx->list))
         break;
      // Merge into the existing chronological sound list.
      unsigned n = fx->count++;
      while (n && fx->list[n-1].tick > m->ticks - age)
      {
         fx->list[n] = fx->list[n-1];
         --n;
      }
      fx->list[n] = (RecordedCue){{at, at, FX_MUZZLE, -1, 0}, m->ticks - age};
   }
}

static bool decode_cue(App *g, const fw_match_pose_t *p, bool effects, ReviewCues *fx)
{
   const Match *m = &g->sim->m;
   unsigned age = m->ticks - p->score, sound = p->attributes[HEALTH], kind = p->attributes[WEAPON];
   if (fx->count >= COUNT(fx->list) || (fx->count && p->score < fx->list[fx->count-1].tick))
      return false;
   Effect e;
   if (!effects)
   {
      if (sound >= SOUNDS || age >= AUDIO_TICKS)
         return false;
      e = legacy_effect(g, p);
   }
   else
   {
      if (sound > SOUNDS || kind >= FX_COUNT || age >= cue_ticks(kind))
         return false;
      e = (Effect){p->position, v(p->yaw, p->pitch, p->roll), kind, (int)sound - 1, 0};
      if (kind >= FX_BULLET && kind <= FX_SMOKE && fabsf(dot(e.b, e.b) - 1) >= .01f)
         return false;
   }
   fx->list[fx->count++] = (RecordedCue){e, p->score};
   return true;
}

// Rebuild from a bounded window on a private clock. Emit old decals first,
// then interleave bursts and ambient emitters exactly as in a live tick.
static void review_effects(App *g, const ReviewCues *fx, bool advance)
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

static void restore_camera(App *g, unsigned i, const fw_match_pose_t *hand, const fw_match_pose_t *body)
{
   Simulation *s = g->sim;
   Player *p = s->m.player + i;
   p->charge = (hand->attributes[ACTION] & 65535) * .001f;
   p->cool = (hand->attributes[ACTION] >> 16) * .001f;
   p->throwTime = hand->eye_height;
   p->hitDir = body->roll;
   p->flash = clamp(body->score * .001f, 0, .65f);
   p->hp = clamp(body->eye_height, 0, maxhp(p));
   s->gait[i] = (Gait){.travel = {body->position.x, 0, body->position.z}, .speed = body->position.y,
       .stride = body->yaw, .weight = body->pitch, .air = (body->attributes[0] & 65535) * .001f,
       .airborne = (body->attributes[0] >> 16) * .001f, .landing = body->attributes[1] * .001f,
       .hurt = (body->attributes[2] & 65535) * .001f, .down = (body->attributes[2] >> 16) * .001f};
   if (g->thirdPerson || i != (unsigned)g->input.me)
      return;
   g->recordedMotion = true;
   s->ads = hand->yaw;
   s->hitTime = hand->attributes[0] * .001f;
   s->killTime = hand->attributes[1] * .001f;
   s->view = (ViewMotion){.drawTime = hand->pitch, .shown = held(p)->type,
       .weaponMotion = {.previous = hand->position, .offset = hand->position, .feeding = hand->score & 2},
       .hands = {.leftPunch = hand->score & 1, .release = hand->roll, .toss = p->throwTime}};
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
   if (!fw_shared_decode(next, frame->world, frame->world_bytes) || !valid_scene(g, next) ||
       (frame->players && fw_roster_hash(frame->players, 0) != fw_roster_hash(&next->roster, 0)))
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
      if (s->m.ticks - cue.tick < cue_ticks(cue.effect.kind))
         fx.list[fx.count++] = cue;
   }
   review_effects(g, &fx, advance);
   g->reviewId = viewer->info->id;
   return true;
}

static bool display_frame(App *g, const fw_match_view_t *viewer, fw_match_scene_t *scene)
{
   const fw_match_frame_t *frame = viewer->frame;
   if (viewer->info && viewer->info->version.release == 9)
      return frame && display_world(g, viewer, scene);
   const fw_match_pose_t *q = vehicle(frame);
   if (!q || !viewer->info || frame->pose_count > FW_MATCH_POSES)
      return false;
   Simulation *s = g->sim;
   Match *m = &s->m;
   int count = q->attributes[ACTION] >> 16 & 15, phase = q->attributes[ACTION] & 15, debug = q->attributes[ACTION] >> 20 & 1;
   if (count < 1 || count > MAXP || phase < PREP || phase > ENDED)
      return false;
   bool rebuild = count != m->count || m->debug != debug;
   bool same = !rebuild && g->reviewId && g->reviewId == viewer->info->id;
   unsigned previous = m->ticks;
   bool advance = same && m->ticks + 1 == q->score;
   bool paused = same && m->ticks == q->score;
   g->reviewId = 0;
   *m = (Match){.count = count, .phase = phase, .debug = debug, .ticks = q->score,
                .power = q->attributes[ACTION] >> 4 & 3, .wave = q->attributes[ACTION] >> 8 & 255,
                .bike = {.pos = q->position, .yaw = q->yaw, .pitch = q->pitch, .roll = q->roll}};
   unsigned motor = q->attributes[HEALTH];
   m->bike.speed = (motor & 65535) * .01f;
   m->bike.slip = (motor >> 16 & 255) / 255.f;
   m->bike.powering = motor >> 24 & 1;
   if (rebuild)
      build_lodge(g, count);
   ReviewLayout layout = review_layout(viewer);
   bool packed = viewer->info->version.release >= 7;
   const fw_match_pose_t *rows[FALLS][3] = {0};
   memset(s->impacts, 0, sizeof s->impacts);
   unsigned now = layout.effects ? q->attributes[WEAPON] : m->ticks;
   if (now < m->ticks)
      now = m->ticks;
   m->powerTick = layout.effects ? q->generation - 1 : 0;
   s->time = now * DT + (layout.effects ? q->eye_height : 0);
   s->effectTick = now;
   grid_sync(g);
   memset(g->sim->tails, 0, sizeof g->sim->tails);
   ReviewCues fx;
   fx.count = 0;
   const fw_match_pose_t *hands[MAXP] = {0}, *body[MAXP] = {0};
   bool cut = false;
   for (unsigned j = 0; j < frame->pose_count; j++)
   {
      const fw_match_pose_t *p = frame->poses + j;
      unsigned id = p->id;
      cut |= (p->flags & FW_MATCH_CUT) != 0;
      if (id == BIKE)
         continue;
      if (viewer->info->version.release >= 8 && id >= IMPACTS && id < IMPACTS + FALL_IMPACTS)
      {
         FallImpact e = {.serial = p->generation, .tick = p->score, .kind = p->attributes[0],
                         .origin = p->position, .delta = v(p->yaw, p->pitch, p->roll), .radius = p->eye_height};
         if (!valid_impact(&e) || m->ticks - e.tick >= IMPACT_TICKS)
            return false;
         s->impacts[id - IMPACTS] = e;
         continue;
      }
      if (layout.slots && id >= FALL_BASE && id < FALL_BASE + 2 * layout.slots * ENEMIES * DRONE)
      {
         rows[(id - FALL_BASE) / 2 % layout.slots][(id - FALL_BASE) % 2] = p;
         continue;
      }
      if (layout.triples && id >= END_ID && id < FALL_BASE)
      {
         rows[(id - END_ID) / 3][(id - END_ID) % 3] = p;
         continue;
      }
      if (id >= END_ID)
      {
         if (layout.effects && id < BODY)
            hands[id-HANDS] = p;
         else if (layout.effects && id < TAILS)
            body[id-BODY] = p;
         else if (layout.effects && !packed && id < OLD_CUES)
         {
            unsigned type = p->attributes[WEAPON];
            if ((type != FIRE && type != SMOKE) || m->ticks - p->score >= TAIL_TICKS)
               return false;
            g->sim->tails[id-TAILS] = (FieldTail){p->position, type, p->score};
         }
         else if (!is_cue(layout, id) || !decode_cue(g, p, layout.effects, &fx))
            return false;
         continue;
      }
      if (packed && id >= ITEMS_BASE && id < AREAS)
      {
         if (!restore_drops(m, p))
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
         if (p->attributes[WEAPON] > DRONE || p->attributes[ACTION] >= MAXP)
            return false;
         if (layout.effects)
            s->gait[MAXP + id - ROBOTS] = decode_gait(p->score);
         m->enemy[id-ROBOTS] = (Robot){.pos = p->position, .yaw = p->yaw, .kind = p->attributes[WEAPON],
             .hp = p->attributes[HEALTH], .timer = p->pitch, .rest = p->roll, .target = p->attributes[ACTION],
             .flash = layout.effects ? p->eye_height : 0};
      }
      else if (id >= AREAS)
      {
         m->area[id-AREAS] = (Field){.pos = p->position, .type = p->attributes[WEAPON], .time = p->eye_height};
         unsigned type = p->attributes[ACTION];
         if (packed && type)
         {
            if ((type != FIRE && type != SMOKE) || m->ticks - p->score >= TAIL_TICKS)
               return false;
            g->sim->tails[id-AREAS] = (FieldTail){v(p->yaw, p->pitch, p->roll), type, p->score};
         }
      }
      else if (id >= ITEMS_BASE)
         m->loot[id-ITEMS_BASE] = (Drop){.pos = p->position, .gear.type = p->attributes[WEAPON]};
      else if (id >= PROPS_BASE)
         m->prop[id-PROPS_BASE] = (Pose){p->position, {p->yaw, p->pitch, p->roll, p->eye_height}};
   }
   memset(s->bodies, 0, sizeof s->bodies);
   memset(s->recovery, 0, sizeof s->recovery);
   memset(s->falls, 0, sizeof s->falls);
   for (int i = 0; i < FALLS; i++)
   {
      const fw_match_pose_t *a = rows[i][0], *b = rows[i][1], *c = rows[i][2];
      if (!a || !b || a->generation != b->generation || b->id != a->id + 1)
         continue;
      RobotFall f = {.serial = a->generation, .tick = a->score,
          .pos = a->position, .yaw = a->yaw, .timer = a->pitch, .rest = a->roll, .flash = a->eye_height,
          .hit = b->position, .stride = b->pitch, .weight = b->roll, .air = b->eye_height};
      if (layout.slots)
      {
         unsigned robot = (a->id - FALL_BASE) / (2 * layout.slots);
         f.slot = robot % ENEMIES;
         f.kind = robot / ENEMIES;
         f.speed = b->yaw;
         memcpy(&f.impulse, a->attributes, sizeof(V));
         memcpy(&f.travel, b->attributes, sizeof(V));
         memcpy(&f.time, &b->score, sizeof(float));
      }
      else
      {
         if (!c || c->generation != a->generation)
            continue;
         f.slot = a->attributes[0];
         f.kind = a->attributes[1];
         f.time = b->yaw;
         f.impulse = c->position;
         f.travel = v(c->yaw, c->pitch, c->roll);
         f.speed = c->eye_height;
      }
      if (valid_fall(&f))
         s->falls[i] = f;
   }
   if (!same || cut || m->ticks < previous || m->ticks - previous > 4)
      clear_falls(g);
   tick_falls(g);
   // Legacy locomotion is inferred from adjacent positions only.
   if (!layout.effects && (cut || s->now != now || !same))
   {
      if (cut || !same || now - s->now > 4)
         memset(s->gait, 0, sizeof s->gait);
      gaits_tick(g);
   }
   advance &= !cut && s->now + 1 == now;
   s->now = now;
   int target = fw_match_player_slot(frame, viewer->target);
   bool outside = viewer->mode != FW_MATCH_EYES || (unsigned)target >= MAXP;
   bool sameCamera = g->thirdPerson == outside && (outside || target == g->input.me);
   g->thirdPerson = outside;
   g->input.me = g->thirdPerson ? 0 : target;
   s->view = (ViewMotion){0};
   s->hitTime = s->killTime = 0;
   s->ads = self(g)->aim;
   s->yaw = self(g)->yaw;
   s->pitch = self(g)->pitch;
   g->recordedMotion = false;
   if (layout.effects)
   {
      for (int i = 0; i < MAXP; ++i)
         if (m->player[i].in)
         {
            if (!hands[i] || !body[i])
               return false;
            restore_camera(g, i, hands[i], body[i]);
         }
   }
   else
      legacy_visuals(g, viewer, &fx, layout.audio != 0);
   scene->vertical_fov = g->thirdPerson ? 75 * PI / 180 : view_fov(g);
   // Keep older bursts on a paused frame even after the short sound
   // history no longer contains them. New recordings are self-contained.
   if (layout.effects || !paused || !sameCamera)
      review_effects(g, &fx, advance && sameCamera);
   g->reviewId = viewer->info->id;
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

static void recorded_audio(App *g, const fw_match_view_t *view, unsigned now, unsigned span)
{
   const fw_match_frame_t *frame = view->frame;
   if (view->info->version.release == 9)
   {
      const Simulation *s = g->matchScene->sim;
      unsigned first = s->nextCue > CUE_HISTORY ? s->nextCue - CUE_HISTORY : 0;
      for (unsigned i = first; i < s->nextCue; ++i)
      {
         const RecordedCue *cue = s->cues + i % CUE_HISTORY;
         int id = cue->effect.sound;
         if (now - cue->tick >= span || id < 0)
            continue;
         if (id == S_OUTAGE || id == S_WAVE || id == S_CLEAR || id == S_WIN || id == S_LOSS)
            local_sound(g, id);
         else
            world_sound(g, id, cue->effect.a);
      }
      return;
   }
   ReviewLayout layout = review_layout(view);
   for (unsigned j = 0; j < frame->pose_count; j++)
   {
      const fw_match_pose_t *p = frame->poses + j;
      if (!is_cue(layout, p->id) || now - p->score >= span)
         continue;
      int id = (int)p->attributes[HEALTH] - layout.effects;
      if (id < 0)
         continue;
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
   ReviewLayout layout = review_layout(view);
   bool legacy = !layout.audio;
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
            recorded_audio(g, view, now, span);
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
   if (fw_game_match_review(g->game, request, version, NULL, 0))
      return true;
   version.release = 8;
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
   g->matchScene->charactersReady = g->charactersReady;
   out->state = g->matchScene;
   out->entities = g->matchScene->reg;
   if (!out->entities || !display_frame(g->matchScene, viewer, out))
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
   viewmodel(state, view, 1.f, out);
   combat_overlay(state, out);
}

fw_match_render_ops_t match_render(void)
{
   return (fw_match_render_ops_t){.prepare = prepare_scene, .draw = review_draw, .overlay = hands, .label = marker_label};
}
