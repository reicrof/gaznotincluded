#include "review_internal.h"

// Only files predating full pool capture need procedural reconstruction.
enum { BURST_TICKS = 2 * FW_TICK_RATE, AMBIENT_TICKS = 7 * FW_TICK_RATE };

static unsigned review_cue_ticks(unsigned kind)
{
   if (kind >= FX_BULLET && kind <= FX_SMOKE)
      return (kind == FX_SMOKE ? SOOT_SECONDS : MARK_SECONDS) * FW_TICK_RATE;
   // This also covers interaction sparks triggered by a sound alone.
   return kind ? BURST_TICKS : FW_TICK_RATE / 2;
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

void legacy_world_effects(App *g, fw_match_scene_t *scene, bool advance, bool with_sounds)
{
   Simulation *s = g->sim;
   ReviewCues fx = {0};
   unsigned first = s->nextCue > CUE_HISTORY ? s->nextCue - CUE_HISTORY : 0;
   for (unsigned n = first; n < s->nextCue; n++)
   {
      RecordedCue cue = s->cues[n % CUE_HISTORY];
      if (s->m.ticks - cue.tick < review_cue_ticks(cue.effect.kind))
         fx.list[fx.count++] = cue;
   }
   if (with_sounds)
      legacy_sounds(g, &fx, scene);
   review_effects(g, &fx, advance);
}

// Releases 1–8 stored records in fixed ranges of pose IDs. These strides
// are on disk and must not move when the simulation grows.
enum {
   POSE_PLAYERS = 10, POSE_ENEMIES = 40, POSE_PROPS = 44, POSE_DROPS = 128, POSE_FIELDS = 24,
   POSE_FALLS = 128, POSE_KINDS = 4, POSE_CUES = 1024, POSE_IMPACTS = 48,
   ROBOTS_BASE = 1 + POSE_PLAYERS, BIKE = ROBOTS_BASE + POSE_ENEMIES, PROPS_BASE = BIKE + 1,
   ITEMS_BASE = PROPS_BASE + POSE_PROPS, AREAS = ITEMS_BASE + POSE_DROPS, END_ID = AREAS + POSE_FIELDS,
   // Releases 3 and 4 each had two layouts in development. The effects
   // prototype used separate tail rows. Release 7 keeps tails with fields.
   HANDS = END_ID, BODY = HANDS + POSE_PLAYERS, TAILS = BODY + POSE_PLAYERS, OLD_CUES = TAILS + POSE_FIELDS,
   FALL_BASE = END_ID + 8 * 3, CUES = FALL_BASE + 2 * POSE_FALLS * POSE_ENEMIES * POSE_KINDS,
   IMPACTS = CUES + POSE_CUES,
   TAIL_TICKS = 3 * FW_TICK_RATE, OLD_SOUNDS = 96
};
_Static_assert(TAILS <= FALL_BASE, "Camera and fall IDs must not overlap");
_Static_assert((int)MAXP >= POSE_PLAYERS && (int)ENEMIES >= POSE_ENEMIES && (int)PROPS >= POSE_PROPS &&
               (int)DROPS >= POSE_DROPS && (int)FIELDS >= POSE_FIELDS && (int)FALLS >= POSE_FALLS &&
               (int)FALL_IMPACTS >= POSE_IMPACTS, "Legacy recordings must fit in the review scene");
_Static_assert(ITEMS <= 256, "Each drop type fits in one byte");
_Static_assert(sizeof(V) == sizeof(((fw_match_pose_t *)0)->attributes), "One vector per attribute block");
enum { HEALTH, WEAPON, ACTION }; // Original three FWMATCH1 words, in file order.

static Gait decode_gait(unsigned bits)
{
   return (Gait){.stride = (bits & 255) * (2 * PI / 255), .weight = (bits >> 8 & 255) / 255.f,
       .speed = (bits >> 16 & 255) / 32.f, .travel = forward((bits >> 24) * (2 * PI / 255) - PI)};
}

static bool restore_drops(Match *m, const fw_match_pose_t *p)
{
   unsigned first = 3 * (p->id - ITEMS_BASE);
   if (first >= POSE_DROPS || p->score >> 24)
      return false;
   V pos[3] = {p->position, v(p->yaw, p->pitch, p->roll), ZERO};
   memcpy(&pos[2], p->attributes, sizeof(V));
   for (unsigned j = 0; j < 3; ++j)
   {
      unsigned type = p->score >> (8 * j) & 255;
      if (!type)
         continue;
      if (type >= ITEMS || first + j >= POSE_DROPS || !(len(pos[j]) < 1e6f))
         return false;
      m->loot[first+j] = (Drop){.pos = pos[j], .gear.type = type};
   }
   return true;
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
      return (ReviewLayout){.slots = POSE_FALLS, .audio = CUES, .effects = true};
   if (release == 6)
      return (ReviewLayout){.slots = POSE_FALLS, .audio = CUES};
   if (release == 5)
      return (ReviewLayout){.slots = POSE_FALLS};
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
   return layout.audio && id >= layout.audio && id - layout.audio < (layout.effects ? POSE_CUES : OLD_SOUNDS);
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

static bool decode_cue(const App *g, unsigned tick, const fw_match_pose_t *p, bool effects, ReviewCues *fx)
{
   unsigned age = tick - p->score, sound = p->attributes[HEALTH], kind = p->attributes[WEAPON];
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
      if (sound > SOUNDS || kind >= FX_COUNT || age >= review_cue_ticks(kind))
         return false;
      e = (Effect){p->position, v(p->yaw, p->pitch, p->roll), kind, (int)sound - 1, 0};
      if (kind >= FX_BULLET && kind <= FX_SMOKE && fabsf(dot(e.b, e.b) - 1) >= .01f)
         return false;
   }
   fx->list[fx->count++] = (RecordedCue){e, p->score};
   return true;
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

// Decode pre-catalog sounds into the same engine mixer as new files.
// Keep the newest group of one-shots, oldest first.
void legacy_sounds(App *g, const ReviewCues *fx, fw_match_scene_t *scene)
{
   fw_match_sound_t *end = fw_alloc_push_struct_array(g->game->frame, fw_match_sound_t, FW_ACTIVE_EFFECTS) + FW_ACTIVE_EFFECTS;
   fw_match_sound_t *first = end;
   for (unsigned i = fx->count; i && first != end - FW_ACTIVE_EFFECTS; --i)
   {
      const RecordedCue *c = fx->list + i - 1;
      uint32_t id = one_shot_id(c->effect.sound);
      if (id)
         *--first = (fw_match_sound_t){id, g->sim->m.ticks - c->tick, c->effect.a};
   }
   scene->sounds = first;
   scene->sound_count = (unsigned)(end - first);
}

// Releases 1 and 2 only have gameplay markers and (from release 2) hand
// animations. Use the visible weapon for reports and infer other contacts
// only between adjacent poses, never across a seek.
static void infer_sounds(App *g, const fw_match_frame_t *frame, Match *previous, bool power, bool continuous)
{
   Match *m = &g->sim->m;
   bool fired[MAXP] = {0};
   for (unsigned j = 0; j < frame->event_count; ++j)
   {
      const fw_match_event_t *e = frame->events + j;
      unsigned i = e->actor - CREW;
      if (e->kind == MARK_SHOT && i < MAXP)
         fired[i] = true;
      if (e->kind == MARK_KILL)
         record_sound(g, S_BREAK, e->origin);
      if (e->kind == MARK_IMPACT)
         record_sound(g, S_SPARKS, e->origin);
   }
   for (int i = 0; i < MAXP; i++)
   {
      Player *p = &m->player[i];
      Player *old = &previous->player[i];
      int gun = held(p)->type;
      if (p->in && (fired[i] || (continuous && p->kick > old->kick)))
         record_sound(g, shot_sound(gun, m->ticks / 3 + i), eye(p));
      if (continuous && old->in && p->in)
      {
         if (p->hp < old->hp)
            record_sound(g, p->hp ? S_HURT : S_DOWN, p->pos);
         if (p->swipe > old->swipe)
            record_sound(g, gun == AXE ? S_AXE : gun ? S_BASH : S_PUNCH, eye(p));
         if (p->load > 0 && p->load < old->load && gun == held(old)->type)
            for (float t = old->load; t > p->load + DT * .5f; t -= DT)
               record_sound(g, load_sound(held(p), t), eye(p));
      }
   }
   if (continuous)
   {
      if (m->phase != previous->phase && phase_sound(m->phase) >= 0)
         record_sound(g, phase_sound(m->phase), ZERO);
      if (power && !g->sim->grid.powered)
         record_sound(g, S_OUTAGE, ZERO);
      movement_sound(g, g);
   }
}

bool legacy_frame(App *g, const fw_match_view_t *viewer, fw_match_scene_t *scene)
{
   const fw_match_frame_t *frame = viewer->frame;
   if (frame->pose_count > FW_MATCH_POSES)
      return false;
   const fw_match_pose_t *q = vehicle(frame);
   if (!q)
      return false;
   // Decode against a disposable copy. Even the final row can invalidate
   // the whole frame. Keep the last scene, grid and particle clocks intact.
   Simulation *s = fw_alloc_push_struct(g->game->frame, Simulation);
   *s = *g->sim;
   bool props[PROPS] = {0};
   Match *m = &s->m;
   int count = q->attributes[ACTION] >> 16 & 15, phase = q->attributes[ACTION] & 15, debug = q->attributes[ACTION] >> 20 & 1;
   if (count < 1 || count > POSE_PLAYERS || phase < PREP || phase > ENDED)
      return false;
   bool rebuild = count != m->count || m->debug != debug;
   bool same = !rebuild && g->reviewId && g->reviewId == viewer->info->id;
   unsigned previous = m->ticks;
   bool advance = same && m->ticks + 1 == q->score;
   bool paused = same && m->ticks == q->score;
   *m = (Match){.count = count, .phase = phase, .debug = debug, .ticks = q->score,
                .power = q->attributes[ACTION] >> 4 & 3, .wave = q->attributes[ACTION] >> 8 & 255,
                .bike = {.pos = q->position, .yaw = q->yaw, .pitch = q->pitch, .roll = q->roll}};
   unsigned motor = q->attributes[HEALTH];
   m->bike.speed = (motor & 65535) * .01f;
   m->bike.slip = (motor >> 16 & 255) / 255.f;
   m->bike.powering = motor >> 24 & 1;
   ReviewLayout layout = review_layout(viewer);
   bool packed = viewer->info->version.release >= 7;
   const fw_match_pose_t *rows[POSE_FALLS][3] = {0};
   memset(s->impacts, 0, sizeof s->impacts);
   unsigned now = layout.effects ? q->attributes[WEAPON] : m->ticks;
   if (now < m->ticks)
      now = m->ticks;
   m->powerTick = layout.effects ? q->generation - 1 : 0;
   s->time = now * DT + (layout.effects ? q->eye_height : 0);
   s->effectTick = now;
   memset(s->tails, 0, sizeof s->tails);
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
      if (viewer->info->version.release >= 8 && id >= IMPACTS && id < IMPACTS + POSE_IMPACTS)
      {
         FallImpact e = {.serial = p->generation, .tick = p->score, .kind = p->attributes[0],
                         .origin = p->position, .delta = v(p->yaw, p->pitch, p->roll), .radius = p->eye_height};
         if (!valid_impact(&e) || m->ticks - e.tick >= IMPACT_TICKS)
            return false;
         s->impacts[id - IMPACTS] = e;
         continue;
      }
      if (layout.slots && id >= FALL_BASE && id < FALL_BASE + 2 * layout.slots * POSE_ENEMIES * POSE_KINDS)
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
            s->tails[id-TAILS] = (FieldTail){p->position, type, p->score};
         }
         else if (!is_cue(layout, id) || !decode_cue(g, m->ticks, p, layout.effects, &fx))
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
      if (id < ROBOTS_BASE)
      {
         unsigned action = p->attributes[ACTION];
         unsigned avatar = action & 15, role = action >> 4 & 3, seat = action >> 8 & 15;
         int slot = fw_match_player_slot(frame, id);
         if ((unsigned)slot >= POSE_PLAYERS || avatar >= AVATARS || role > ENGINEER || seat > 2)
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
         if (p->attributes[WEAPON] > DRONE || p->attributes[ACTION] >= POSE_PLAYERS)
            return false;
         if (layout.effects)
            s->gait[MAXP + id - ROBOTS_BASE] = decode_gait(p->score);
         m->enemy[id-ROBOTS_BASE] = (Robot){.pos = p->position, .yaw = p->yaw, .kind = p->attributes[WEAPON],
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
            s->tails[id-AREAS] = (FieldTail){v(p->yaw, p->pitch, p->roll), type, p->score};
         }
      }
      else if (id >= ITEMS_BASE)
         m->loot[id-ITEMS_BASE] = (Drop){.pos = p->position, .gear.type = p->attributes[WEAPON]};
      else if (id >= PROPS_BASE)
      {
         props[id-PROPS_BASE] = true;
         m->prop[id-PROPS_BASE] = (Pose){p->position, {p->yaw, p->pitch, p->roll, p->eye_height}};
      }
   }
   memset(s->bodies, 0, sizeof s->bodies);
   memset(s->recovery, 0, sizeof s->recovery);
   memset(s->falls, 0, sizeof s->falls);
   for (int i = 0; i < POSE_FALLS; i++)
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
         f.slot = robot % POSE_ENEMIES;
         f.kind = robot / POSE_ENEMIES;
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
   if (layout.effects)
      for (int i = 0; i < MAXP; ++i)
         if (m->player[i].in && (!hands[i] || !body[i]))
            return false;

   g->level->tracks.marks.serial = 0; // Pose-era files have no surface journal.
   // All rows are consistent. Preserve the original authored defaults for
   // furniture without a pose when a new layout is loaded.
   if (rebuild)
   {
      g->sim->m.debug = debug;
      build_lodge(g, count);
      for (int i = 0; i < PROPS; ++i)
         if (!props[i])
            m->prop[i] = g->sim->m.prop[i];
   }
   Match prior = g->sim->m;
   bool power = g->sim->grid.powered;
   *g->sim = *s;
   s = g->sim;
   m = &s->m;
   grid_sync(g);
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
            restore_camera(g, i, hands[i], body[i]);
   }
   else
      legacy_visuals(g, viewer, &fx, layout.audio != 0);
   scene->vertical_fov = g->thirdPerson ? 75 * PI / 180 : view_fov(g);
   // Keep older bursts on a paused frame even after the short sound
   // history no longer contains them. New recordings are self-contained.
   if (layout.effects || !paused || !sameCamera)
      review_effects(g, &fx, advance && sameCamera);
   if (!layout.audio)
   {
      if (!paused)
      {
         if (!advance || cut)
            s->nextCue = 0;
         infer_sounds(g, frame, &prior, power, advance && !cut);
      }
      fx.count = 0;
      unsigned start = s->nextCue > CUE_HISTORY ? s->nextCue - CUE_HISTORY : 0;
      for (unsigned n = start; n < s->nextCue; ++n)
         fx.list[fx.count++] = s->cues[n % CUE_HISTORY];
   }
   legacy_sounds(g, &fx, scene);
   g->reviewId = viewer->info->id;
   return true;
}
