#include "grenville.h"

// These are native game operations. The map owns their arguments and links.
// The interaction target is the control, whose physics body is its plinth.
static V anchor(const App *g, Id target)
{
   const Wall *wall = fw_entity_lookup(g->reg, target).object;
   return g->map->controls[wall->control - 1];
}

#define ID(name, id) id,
static const int rewards[] = {LODGE_REWARDS(ID)};
static const int sounds[] = {LODGE_CUES(ID)};
#undef ID

static bool spawn_item(void *context, const fw_flow_event_t *event)
{
   if (!event->interaction || event->interaction->action != ACT_CAPTURE)
      return false;
   App *g = ((fw_game_t *)context)->state;
   const SpawnItem *args = event->parameters;
   return drop_item(g, equip(rewards[args->item]), anchor(g, event->target), args->velocity, -1, false);
}

static bool capture(void *context, const fw_flow_event_t *event)
{
   if (!event->interaction || event->interaction->action != ACT_CAPTURE)
      return false;
   App *g = ((fw_game_t *)context)->state;
   // The existing replicated match bit drives the model, lights and replay.
   g->sim->m.upgrades |= EYE_CAPTURED;
   return true;
}

static bool play_cue(void *context, const fw_flow_event_t *event)
{
   if (!event->interaction || event->interaction->action != ACT_CAPTURE)
      return false;
   App *g = ((fw_game_t *)context)->state;
   const PlayCue *args = event->parameters;
   V at = anchor(g, event->target);
   cue(g, at, at, 0, sounds[args->sound]);
   return true;
}

enum { SPAWN_ITEM, CAPTURE, PLAY_CUE };
static const fw_flow_action_t operations[] = {
    [SPAWN_ITEM] = {.name = "Spawn Item", .parameters = "grenville.reward", .execute = spawn_item,
                    .visual = {FW_FLOW_ICON_PACKAGE, "Drop the item here. If the loot pool is full, keep the Eye available."}},
    [CAPTURE] = {.name = "Mark Captured", .execute = capture,
                 .visual = {FW_FLOW_ICON_CHECK, "Hide the Eye and its lights."}},
    [PLAY_CUE] = {.name = "Play Cue", .parameters = "grenville.cue", .execute = play_cue,
                  .visual = {FW_FLOW_ICON_SPEAKER, "Play the selected sound and emit a burst of particles."}}};

// A drop is irreversible. Never allow an edit that can consume the collectible
// on failure, grant two items, or reject a run after awarding its item.
static const char *validate_collectible(const fw_flow_graph_t *graph)
{
   bool spawned = false, captured = false;
   for (unsigned i = 1; i; i = graph->steps[i - 1].next)
   {
      const fw_flow_step_t *step = graph->steps + i - 1;
      if (step->otherwise)
         return "Leave failure unconnected so collection can be retried";
      switch (step->operation)
      {
         case FW_FLOW_GAME + SPAWN_ITEM:
            if (spawned)
               return "A collectible can only spawn one item";
            spawned = true;
            break;
         case FW_FLOW_GAME + CAPTURE:
            if (!spawned || captured)
               return "Mark Captured once after Spawn Item";
            captured = true;
            break;
         case FW_FLOW_GAME + PLAY_CUE:
            if (!captured)
               return "Play the reward cue after capture";
            break;
      }
   }
   return captured ? NULL : "A collectible needs Spawn Item and Mark Captured";
}

const fw_flow_catalog_t lodge_flow = {
    .actions = operations, .count = COUNT(operations), .validate_graph = validate_collectible};
