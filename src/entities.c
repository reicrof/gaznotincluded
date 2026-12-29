#include "grenville.h"

// These schemas describe running matches only. The lodge catalog stays
// restricted to components an author can put in the GLB.
#define LINK(T, name_, type_, low, high) \
   {.name = #name_, .kind = FW_FIELD_##type_, .offset = offsetof(T, name_), .min = low, .max = high}
static const fw_component_field_t players[] = {
    LINK(PlayerLinks, slot, UINT, 0, MAXP - 1), LINK(PlayerLinks, generation, UINT, 0, UINT16_MAX),
    LINK(PlayerLinks, grip, VEC3, -100, 100),
    LINK(PlayerLinks, previous, VEC3, -1024, 1024), LINK(PlayerLinks, positioned, BOOL, 0, 1),
    LINK(PlayerLinks, use.action, UINT, 0, ACTION_COUNT - 1), LINK(PlayerLinks, use.target, ENTITY, 0, 0),
    LINK(PlayerLinks, use.slot, UINT, 0, FW_INTERACTION_SLOTS - 1), LINK(PlayerLinks, use.elapsed, FLOAT, 0, 86400),
    LINK(PlayerLinks, carried, ENTITY, 0, 0), LINK(PlayerLinks, vehicle, ENTITY, 0, 0),
    LINK(PlayerLinks, active, BOOL, 0, 1)};
static const fw_component_field_t robots[] = {
    LINK(RobotLinks, slot, UINT, 0, ENEMIES - 1), LINK(RobotLinks, wave, UINT, 0, 20),
    LINK(RobotLinks, kind, UINT, 0, DRONE), LINK(RobotLinks, target, ENTITY, 0, 0),
    LINK(RobotLinks, active, BOOL, 0, 1)};
static const fw_component_field_t vehicles[] = {
    LINK(VehicleLinks, driver, ENTITY, 0, 0), LINK(VehicleLinks, passenger, ENTITY, 0, 0)};
static const fw_component_field_t spawns[] = {
    LINK(SpawnLinks, slot, UINT, 0, BULLETS - 1), LINK(SpawnLinks, serial, UINT, 0, UINT32_MAX),
    LINK(SpawnLinks, type, UINT, 0, ITEMS - 1), LINK(SpawnLinks, owner, ENTITY, 0, 0)};
#undef LINK

#define TYPE(name, T, fields) {"grenville." name, 1, sizeof(T), NULL, fields, COUNT(fields), NULL}
static const fw_component_schema_t types[SIM_KINDS] = {
    [ENTITY_PLAYER] = TYPE("player", PlayerLinks, players),
    [ENTITY_ROBOT] = TYPE("robot", RobotLinks, robots),
    [ENTITY_ATV] = TYPE("atv", VehicleLinks, vehicles),
    [ENTITY_LOOT] = TYPE("loot", SpawnLinks, spawns),
    [ENTITY_SHOT] = TYPE("projectile", SpawnLinks, spawns),
    [ENTITY_AREA] = TYPE("area", SpawnLinks, spawns)};
#undef TYPE

void drain_removals(App *g)
{
   if (!fw_entity_cleanup_pending(g->reg))
      return;
   if (g->game)
      fw_game_drain_entities(g->game);
   else
      fw_entity_dispatch(g->reg, NULL, NULL); // Standalone snapshot fixture.
}

// Bind spawned Use targets as part of the entity transaction. Guests only receive prompts.
static bool bind_interactions(App *g, Id id, int kind)
{
   if (g->guest || (kind != ENTITY_PLAYER && kind != ENTITY_LOOT && kind != ENTITY_ATV))
      return true;
   fw_interaction_t r = {.binding = INTERACT, .range = 2.01f};
   unsigned slots = 1;
   if (kind == ENTITY_ATV)
   {
      slots = COUNT(g->sim->m.bike.seats);
      r.action = ACT_RIDE;
      r.radius = .64f;
      r.clearance = .05f;
   }
   else
   {
      r.action = kind == ENTITY_PLAYER ? ACT_REVIVE : ACT_GET;
      r.radius = kind == ENTITY_PLAYER ? .53f : .33f;
   }
   for (unsigned slot = 0; slot < slots; ++slot)
      if (fw_component_attach(g->reg, id, fw_interaction_schema_at(slot), &r) != FW_COMPONENT_OK)
         return false;
   return true;
}

static bool attach(App *g, Id id, int kind, const void *initial)
{
   bool character = kind == ENTITY_PLAYER || kind == ENTITY_ROBOT;
   fw_animator_t animation = {.binding = AVATARS, .speed = 1, .loop = true};
   if (kind == ENTITY_PLAYER)
      animation.binding = g->sim->m.player[((const PlayerLinks *)initial)->slot].avatar;
   if (!id.value || !fw_entity_bind_placement(g->reg, id, (fw_placement_id_t){1}) ||
       fw_component_attach(g->reg, id, types + kind, initial) != FW_COMPONENT_OK ||
       (character && fw_component_attach(g->reg, id, fw_animator_schema(), &animation) != FW_COMPONENT_OK) ||
       !fw_entity_add_tag(g->reg, id, g->sim->tag[kind]) || !bind_interactions(g, id, kind))
   {
      fprintf(stderr, "Could not bind %s in match %u\n", types[kind].key, g->sim->m.run);
      if (id.value)
      {
         fw_entity_request_destroy(g->reg, id);
         drain_removals(g);
      }
      return false;
   }
   return true;
}

bool open_match(App *g)
{
   Simulation *s = g->sim;
   s->group = fw_entity_group_create(g->reg);
   if (!s->group.value)
      return false;
   for (int i = 0; i < SIM_KINDS; ++i)
      if (types[i].key && !s->type[i].value)
      {
         s->type[i] = fw_component_register(g->reg, types + i);
         s->tag[i] = fw_tag_intern(g->reg, types[i].key);
         if (!s->type[i].value || !s->tag[i].value)
            return false;
      }
   s->atv = fw_entity_register_in(g->reg, s->group, &s->m.bike, ENTITY_ATV);
   if (!attach(g, s->atv, ENTITY_ATV, NULL))
      return false;
   // The navigation agent belongs to the persistent robot slot, including
   // between waves. Guests receive movement without allocating agents.
   for (int i = 0; i < ENEMIES; i++)
   {
      s->botId[i] = fw_entity_register_in(g->reg, s->group, &s->m.enemy[i], ENTITY_ROBOT);
      if (!attach(g, s->botId[i], ENTITY_ROBOT, &(RobotLinks){.slot = i}) ||
          (!g->guest && !fw_entity_attach_navigation(g->reg, s->botId[i])))
         return false;
   }
   return true;
}

bool bind_player(App *g, int slot, Id id)
{
   PlayerLinks links = {.slot = slot, .generation = g->sim->m.player[slot].generation};
   if (!attach(g, id, ENTITY_PLAYER, &links))
      return false;
   g->sim->pawn[slot] = id;
   return true;
}

void retire_player(App *g, int slot)
{
   remove_survivor(g, slot);
   Id id = g->sim->pawn[slot];
   g->sim->pawn[slot] = (Id){0};
   if (id.value)
   {
      // The registry may already have queued or drained this generation.
      fw_entity_request_destroy(g->reg, id);
      drain_removals(g);
   }
}

// A guest binds records at their final addresses after accepting a snapshot.
// It never builds player bodies, navigation or furniture colliders.
bool guest_entities(App *g)
{
   Simulation *s = g->sim;
   if (!s->group.value)
   {
      if (!open_match(g) || !lodge_bind_static(g))
         return false;
      for (int i = 0; i < PROPS; ++i)
      {
         Furniture *f = g->level->furn + i;
         f->id = fw_entity_register_in(g->reg, s->group, f, ENTITY_FURNITURE);
         if (!f->id.value || !lodge_bind_prop(g, i, f->id))
            return false;
      }
   }
   for (int i = 0; i < MAXP; ++i)
      if (s->m.player[i].joined && !s->pawn[i].value)
      {
         Id id = fw_entity_register_in(g->reg, s->group, s->m.player + i, ENTITY_PLAYER);
         if (!bind_player(g, i, id))
            return false;
      }
   sync_actors(g);
   return true;
}

PlayerLinks *player_links(App *g, int slot)
{
   return fw_component_edit(g->reg, g->sim->pawn[slot], g->sim->type[ENTITY_PLAYER]);
}

static Id occupant(const Simulation *s, int seat)
{
   return seat > 0 && seat <= MAXP && s->m.player[seat - 1].in ? s->pawn[seat - 1] : (Id){0};
}

// Resolve compact game slots to full registry IDs after discrete state
// changes. Pose interpolation never changes these links.
void sync_actors(App *g)
{
   Simulation *s = g->sim;
   const Match *m = &s->m;
   fw_component_type_t animator = fw_component_find(g->reg, fw_animator_schema()->key);
   VehicleLinks *bike = fw_component_edit(g->reg, s->atv, s->type[ENTITY_ATV]);
   if (bike)
   {
      bike->driver = occupant(s, m->bike.seats[0]);
      bike->passenger = occupant(s, m->bike.seats[1]);
   }
   for (int i = 0; i < MAXP; ++i)
      if (s->pawn[i].value)
      {
         const Player *p = m->player + i;
         PlayerLinks *links = player_links(g, i);
         if (!links)
            continue;
         fw_animator_t *state = fw_component_edit(g->reg, s->pawn[i], animator);
         if (state)
            state->binding = p->avatar;
         links->active = p->in;
         links->vehicle = p->seat ? s->atv : (Id){0};
         links->carried = p->hold ? g->level->furn[p->hold - 1].id : (Id){0};
      }
   for (int i = 0; i < ENEMIES; ++i)
   {
      const Robot *r = m->enemy + i;
      RobotLinks *links = fw_component_edit(g->reg, s->botId[i], s->type[ENTITY_ROBOT]);
      if (!links)
         continue;
      links->active = r->hp > 0;
      links->wave = m->wave;
      links->kind = r->kind;
      links->target = links->active && (unsigned)r->target < MAXP && m->player[r->target].in
                            ? s->pawn[r->target] : (Id){0};
   }
}

uint32_t spawn_serial(App *g)
{
   // Zero denotes an empty slot. More than one spawn can reuse a slot in
   // a single simulation tick, so the publication clock is insufficient.
   if (!++g->sim->lastSpawn)
      ++g->sim->lastSpawn;
   return g->sim->lastSpawn;
}

// The record stays at a stable address. Retire its old generation before
// rebinding it, even on a same-tick pickup/drop or a missed network removal.
// Normal expirations share the host's end-of-update cleanup pass.
static bool replace(App *g, Id *id, void *record, int kind, int slot, unsigned serial, int type, int owner)
{
   Simulation *s = g->sim;
   Id player = (unsigned)owner < MAXP ? s->pawn[owner] : (Id){0};
   if (id->value)
   {
      SpawnLinks *old = fw_component_edit(g->reg, *id, s->type[kind]);
      if (serial && old && old->serial == serial && old->type == (unsigned)type)
      {
         old->owner = player;
         return true;
      }
      fw_entity_request_destroy(g->reg, *id);
      *id = (Id){0};
   }
   if (!serial)
      return true;
   drain_removals(g);
   Id next = fw_entity_register_in(g->reg, s->group, record, kind);
   if (!attach(g, next, kind, &(SpawnLinks){.slot = slot, .serial = serial, .type = type, .owner = player}))
      return false;
   *id = next;
   return true;
}

void set_drop(App *g, int slot, Drop value)
{
   Simulation *s = g->sim;
   if (!replace(g, &s->pool.drops[slot], s->m.loot + slot, ENTITY_LOOT, slot,
                value.serial, value.gear.type, value.owner))
      value = (Drop){0};
   s->m.loot[slot] = value;
}

void set_area(App *g, int slot, Field value)
{
   Simulation *s = g->sim;
   if (!replace(g, &s->pool.fields[slot], s->m.area + slot, ENTITY_AREA, slot, value.serial, value.type, value.owner))
      value = (Field){0};
   s->m.area[slot] = value;
}

void set_round(App *g, int slot, Round value)
{
   Simulation *s = g->sim;
   if (!replace(g, &s->pool.shots[slot], s->round + slot, ENTITY_SHOT, slot, value.serial, value.gun, value.owner))
      value = (Round){0};
   s->round[slot] = value;
   uint64_t bit = UINT64_C(1) << (slot % 64);
   if (value.serial)
      s->pool.live[slot / 64] |= bit;
   else
      s->pool.live[slot / 64] &= ~bit;
   if (!g->guest)
   {
      unsigned page = slot / SHOTS_PER_PAGE;
      if ((uint32_t)(s->pool.live[slot / 64] >> ((page % 2) * 32)))
         s->m.shotPages |= 1u << page;
      else
         s->m.shotPages &= ~(1u << page);
   }
}

// Preserve the original lowest-free-slot order without scanning 256
// projectiles for every pellet. Iteration uses the same occupancy mask.
bool fire_round(App *g, Round value)
{
   for (int i = 0; i < COUNT(g->sim->pool.live); ++i)
   {
      uint64_t freeBits = ~g->sim->pool.live[i];
      if (!freeBits)
         continue;
      value.serial = spawn_serial(g);
      int slot = i * 64 + __builtin_ctzll(freeBits);
      set_round(g, slot, value);
      return g->sim->round[slot].serial != 0;
   }
   return false;
}

int attack_owner(const App *g, Id id, int kind)
{
   const SpawnLinks *spawn = fw_component_read(g->reg, id, g->sim->type[kind]);
   if (!spawn || !spawn->owner.value)
      return -1;
   const PlayerLinks *player = fw_component_read(g->reg, spawn->owner, g->sim->type[ENTITY_PLAYER]);
   return player ? (int)player->slot : -1;
}

static const char *timeline_name(uint16_t kind)
{
   static const char *const names[ENTITY_KINDS] = {
       [ENTITY_PLAYER] = "Player", [ENTITY_ROBOT] = "Robot", [ENTITY_FURNITURE] = "Movable prop",
       [ENTITY_SURFACE] = "Surface", [ENTITY_COLLIDER] = "Collider", [ENTITY_SCENERY] = "Scenery", [ENTITY_MATCH] = "Match",
       [ENTITY_CONTROL] = "Control", [ENTITY_GRID] = "Lighting", [ENTITY_ATV] = "ATV", [ENTITY_SHOT] = "Projectile",
       [ENTITY_LOOT] = "Loot", [ENTITY_AREA] = "Area effect", [ENTITY_LIMB] = "Limb"};
   return kind < ENTITY_KINDS ? names[kind] : NULL;
}

static const char *hierarchy_tag(uint16_t kind)
{
   static const char *const tags[ENTITY_KINDS] = {
       [ENTITY_PLAYER] = "Character", [ENTITY_ROBOT] = "Character", [ENTITY_FURNITURE] = "Prop",
       [ENTITY_SURFACE] = "Geometry", [ENTITY_COLLIDER] = "Collider", [ENTITY_SCENERY] = "Prop", [ENTITY_MATCH] = "Progress",
       [ENTITY_CONTROL] = "Interaction", [ENTITY_GRID] = "Lighting", [ENTITY_ATV] = "Vehicle",
       [ENTITY_SHOT] = "Effect", [ENTITY_LOOT] = "Pickup", [ENTITY_AREA] = "Effect", [ENTITY_LIMB] = "Ragdoll"};
   return kind < ENTITY_KINDS ? tags[kind] : NULL;
}

static bool timeline_bounds(const fw_game_t *game, Id id, fw_box_geometry_t *out)
{
   fw_entity_ref_t ref = fw_entity_lookup(game->entities, id);
   if (!ref.object || ref.body)
      return false;
   V center, size = v(.3f, .3f, .3f);
   switch (ref.kind)
   {
      case ENTITY_ROBOT:
      {
         const Robot *robot = ref.object;
         if (robot->hp <= 0)
            return false;
         center = robot->pos;
         size = v(1, botHeight(robot->kind), 1);
         break;
      }
      case ENTITY_PLAYER:
         center = ((const Player *)ref.object)->pos;
         size = v(.7f, 1.8f, .7f);
         break;
      case ENTITY_ATV:
         center = ((const Quad *)ref.object)->pos;
         size = v(1.5f, 1.4f, 2.5f);
         break;
      case ENTITY_FURNITURE:
      {
         const App *g = game->state;
         const Furniture *prop = ref.object;
         center = display_prop(g, (int)(prop - g->level->furn), 1).pos;
         size = prop->size;
         break;
      }
      case ENTITY_LOOT: center = ((const Drop *)ref.object)->pos; break;
      case ENTITY_SHOT: center = ((const Round *)ref.object)->pos; break;
      case ENTITY_AREA: center = ((const Field *)ref.object)->pos; break;
      default: return false;
   }
   *out = (fw_box_geometry_t){.center = center, .size = size};
   return true;
}

const fw_game_timeline_ops_t lodge_timeline = {
    .name = timeline_name, .bounds = timeline_bounds, .tag = hierarchy_tag, .live_bounds = timeline_bounds};
