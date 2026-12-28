// Link only. A stale installation can have newer headers than its libraries.
#include <fieldwork/editor_ragdoll.h>
#include <fieldwork/features.h>
#include <fieldwork/game.h>
#include <fieldwork/network.h>
#include <fieldwork/ragdoll.h>

#if !FW_GAME_INPUT_INJECTION || !FW_GAME_MANAGED_MATCHES || !FW_HAS_NETWORK || !FW_HAS_MATCHES || \
    !FW_HAS_IK || !FW_HAS_EDITOR || !FW_HAS_NAVIGATION
#error "Grenville requires Fieldwork with input injection, matches, networking, IK, editor and navigation"
#endif

int main(void)
{
   fw_game_t *volatile game = NULL;
   fw_match_version_t version = {1, 1, 1, 1};
   if (game)
      return fw_game_add_gameplay_revision(game, 1) && fw_ragdoll_activate(NULL, NULL, NULL, 0, 0, NULL) &&
             fw_entity_set_name(game->entities, (fw_entity_id_t){0}, "Chair") &&
             fw_entity_name(game->entities, (fw_entity_id_t){0}) &&
             fw_physics_radial_impulse(NULL, (fw_radial_impulse_t){0}) &&
             fw_ragdoll_radial_impulse(NULL, (fw_ragdoll_id_t){0}, (fw_radial_impulse_t){0}) &&
             fw_editor_ragdoll_dirty(NULL) && fw_game_press(game, 0) && fw_game_release(game, 0) &&
             fw_game_tap(game, 0) &&
             fw_game_inject_input(game, (fw_game_input_t){.kind = FW_INPUT_TAP, .key = FW_KEY_G}) &&
             fw_net_bind_game(game, NULL, version, NULL) && fw_game_match_begin(game, version) &&
             fw_game_match_mark(game, (fw_match_event_t){.kind = 1}) && fw_game_match_finish(game);
   return 0;
}
