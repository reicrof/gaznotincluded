#include "grenville.h"
#undef add // fw_flow_action_t.add

// Only the authority creates these controls. Resolve the map slot from the
// live collider, never from a display name or an index supplied by a client.
static int control_slot(const App *g, Id target)
{
   fw_entity_ref_t ref = fw_entity_lookup(g->reg, target);
   return ref.kind == ENTITY_CONTROL ? (int)((const Wall *)ref.object)->control - 1 : -1;
}

// Global events share a match-lifetime entity, independent of which
// controls exist and of the order in which they are bound.
bool bind_control_graphs(App *g)
{
   Id match = fw_entity_register_in(g->reg, g->sim->group, &g->sim->m, ENTITY_MATCH);
   if (!match.value || !fw_entity_bind_placement(g->reg, match, (fw_placement_id_t){1}) ||
       !fw_entity_set_name(g->reg, match, "Match progress"))
      return false;
   g->level->match = match;
   for (int k = 0; k < CONTROL_EYE + g->map->eyeCount; ++k)
   {
      const fw_flow_graph_t *graph = g->map->graphs[k];
      if (!graph || !graph->channel)
         continue;
      Id owner = graph->scope == FW_FLOW_GLOBAL ? match : control_id(g, k);
      if (!fw_flow_prepare_channel(g->reg, owner, graph->channel))
         return false;
   }
   return true;
}

static Id shared_owner(const void *context, fw_flow_scope_t scope, Id actor)
{
   (void)actor;
   const App *g = ((const fw_game_t *)context)->state;
   return scope == FW_FLOW_GLOBAL ? g->level->match : (Id){0};
}

const fw_flow_graph_t *control_graph(const fw_game_t *game, fw_interaction_event_t event)
{
   const App *g = game->state;
   int k = control_slot(g, event.target);
   return !g->guest && (unsigned)k < CONTROL_CAPACITY ? g->map->graphs[k] : NULL;
}

bool can_collect(const fw_game_t *game, fw_interaction_event_t event)
{
   const App *g = game->state;
   fw_entity_ref_t actor = fw_entity_lookup(g->reg, event.actor);
   int k = control_slot(g, event.target);
   return k >= CONTROL_EYE && k < CONTROL_EYE + g->map->eyeCount &&
          actor.kind == ENTITY_PLAYER && ((const Player *)actor.object)->hp > 0 &&
          !(g->sim->m.upgrades & capture_bit(k));
}

// Prompts and activation evaluate the same authored conditions. The match
// already replicates the authoritative power stage and wave phase.
static bool power_failed(const void *context, const fw_flow_event_t *event)
{
   const App *g = ((const fw_game_t *)context)->state;
   return event->interaction && g->sim->m.power == POWER_BREAKER;
}

static bool generator_ready(const void *context, const fw_flow_event_t *event)
{
   const App *g = ((const fw_game_t *)context)->state;
   return event->interaction && g->sim->m.power == POWER_GENERATOR;
}

static bool wave_ready(const void *context, const fw_flow_event_t *event)
{
   const App *g = ((const fw_game_t *)context)->state;
   return event->interaction && can_start_wave(&g->sim->m);
}

static bool enable_generator(void *context, const fw_flow_event_t *event)
{
   if (!event->interaction)
      return false;
   grid_set_stage(((fw_game_t *)context)->state, POWER_GENERATOR);
   return true;
}

static bool restore_power(void *context, const fw_flow_event_t *event)
{
   if (!event->interaction)
      return false;
   grid_set_stage(((fw_game_t *)context)->state, POWER_RESTORED);
   return true;
}

static bool award(void *context, const fw_flow_event_t *event)
{
   if (!event->interaction)
      return false;
   App *g = ((fw_game_t *)context)->state;
   const Award *args = event->parameters;
   g->sim->m.balance += args->amount;
   return true;
}

static bool start_wave(void *context, const fw_flow_event_t *event)
{
   return event->interaction && begin_wave(((fw_game_t *)context)->state);
}

#define ID(name, id) id,
static const int rewards[] = {LODGE_REWARDS(ID)};
static const int sounds[] = {LODGE_CUES(ID)};
#undef ID

static bool spawn_item(void *context, const fw_flow_event_t *event)
{
   if (!event->interaction)
      return false;
   App *g = ((fw_game_t *)context)->state;
   const SpawnItem *args = event->parameters;
   return drop_item(g, equip(rewards[args->item]), g->map->controls[control_slot(g, event->target)], args->velocity, -1, false);
}

static bool capture(void *context, const fw_flow_event_t *event)
{
   if (!event->interaction)
      return false;
   App *g = ((fw_game_t *)context)->state;
   // The existing replicated match bit drives the model, lights and replay.
   int bit = capture_bit(control_slot(g, event->target));
   if (!bit)
      return false;
   g->sim->m.upgrades |= bit;
   return true;
}

static bool play_cue(void *context, const fw_flow_event_t *event)
{
   if (!event->interaction)
      return false;
   App *g = ((fw_game_t *)context)->state;
   const PlayCue *args = event->parameters;
   V at = g->map->controls[control_slot(g, event->target)];
   cue(g, at, at, 0, sounds[args->sound]);
   return true;
}

enum { SPAWN_ITEM, CAPTURE, PLAY_CUE, FAILED, ENABLE_GEN, GEN_READY, RESTORE, PAY, CAN_START, START };
static const fw_flow_action_t operations[] = {
    [SPAWN_ITEM] = {.name = "Spawn Item", .parameters = "grenville.reward", .execute = spawn_item,
                    .visual = {FW_FLOW_ICON_PACKAGE, "Drop the item here. If the loot pool is full, keep the Eye available."}},
    [CAPTURE] = {.name = "Mark Captured", .execute = capture,
                 .visual = {FW_FLOW_ICON_CHECK, "Hide the Eye and its lights."}},
    [PLAY_CUE] = {.name = "Play Cue", .parameters = "grenville.cue", .execute = play_cue,
                  .visual = {FW_FLOW_ICON_SPEAKER, "Play the selected sound and emit a burst of particles."}},
    [FAILED] = {.name = "Power failed?", .test = power_failed,
                .visual = {FW_FLOW_ICON_INSPECT, "Wait for a power outage."}},
    [ENABLE_GEN] = {.name = "Enable Generator", .execute = enable_generator,
                    .visual = {FW_FLOW_ICON_TOOL, "Unlock for the whole team."}},
    [GEN_READY] = {.name = "Generator ready?", .test = generator_ready,
                   .visual = {FW_FLOW_ICON_INSPECT, "Breaker must be reset."}},
    [RESTORE] = {.name = "Restore Power", .execute = restore_power,
                 .visual = {FW_FLOW_ICON_ON, "Turn on the lodge lights."}},
    [PAY] = {.name = "Add Cores", .execute = award, .parameters = "grenville.award",
             .visual = {FW_FLOW_ICON_GIFT, "Add the selected amount to the shared balance."}},
    [CAN_START] = {.name = "Can start wave?", .test = wave_ready,
                   .visual = {FW_FLOW_ICON_INSPECT, "Only in prep or a break."}},
    [START] = {.name = "Start Wave", .execute = start_wave, .add = 1,
               .visual = {FW_FLOW_ICON_ON, "Spawn the next robots."}}};

// Enforce the safety boundary around each irreversible operation. The map
// chooses links, optional rewards and cues. No native fallback runs on error.
typedef struct
{
   unsigned prerequisite, effect, channel;
} Contract;

static const Contract contracts[ACTION_COUNT] = {
    [ACT_CAPTURE] = {SPAWN_ITEM, CAPTURE, 0},
    [ACT_POWER] = {FAILED, ENABLE_GEN, POWER_CHANNEL},
    [ACT_GEN] = {GEN_READY, RESTORE, POWER_CHANNEL},
    [ACT_START] = {CAN_START, START, WAVE_CHANNEL}};

static const char *validate_graph(const fw_flow_graph_t *graph)
{
   if (graph->action >= ACTION_COUNT || !contracts[graph->action].effect)
      return "Choose a supported lodge interaction";
   Contract rule = contracts[graph->action];
   if (rule.channel ? graph->scope != FW_FLOW_GLOBAL || graph->channel != rule.channel :
                      graph->scope != FW_FLOW_ENTITY)
      return "Use Entity for prizes, Global channel 1 for power or Global channel 2 for waves";

   bool prepared = false, applied = false, paid = false;
   for (unsigned i = 1; i; i = graph->steps[i - 1].next)
   {
      const fw_flow_step_t *step = graph->steps + i - 1;
      if (step->otherwise)
         return "Leave failure unconnected so the interaction can be retried";
      if (step->operation == FW_FLOW_SEQUENCE || step->operation == FW_FLOW_END)
         continue;
      unsigned op = step->operation - FW_FLOW_GAME;
      if (op == rule.prerequisite && !prepared)
         prepared = true;
      else if (op == rule.effect && prepared && !applied)
         applied = true;
      else if (op == PAY && rule.effect == RESTORE && applied && !paid)
         paid = true;
      else if (op != PLAY_CUE || !applied)
         return "Check the control action and put rewards and cues after its effect";
   }
   return applied ? NULL : "Missing the required control action or prerequisite";
}

const fw_flow_catalog_t lodge_flow = {
    .actions = operations, .count = COUNT(operations), .validate_graph = validate_graph, .shared_owner = shared_owner};
