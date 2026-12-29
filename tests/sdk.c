// Link only. A stale installation can have newer headers than its libraries.
#include <fieldwork/editor_ragdoll.h>
#include <fieldwork/features.h>
#include <fieldwork/game.h>
#include <fieldwork/network.h>
#include <fieldwork/match_flow.h>
#include <fieldwork/map_file.h>
#if FW_HAS_COLLABORATION
#include <fieldwork/collaboration.h>
#endif
#include <fieldwork/animator.h>

#if !FW_GAME_INPUT_INJECTION || !FW_GAME_MANAGED_MATCHES || !FW_HAS_NETWORK || !FW_HAS_MATCHES || \
    !FW_HAS_IK || !FW_HAS_EDITOR || !FW_HAS_NAVIGATION
#error "Grenville requires Fieldwork with input injection, matches, networking, IK, editor and navigation"
#endif

int main(void)
{
   fw_game_t *volatile game = NULL;
   if (fw_map_source_hash(NULL))
      return 1;
   fw_instance_t wall = {0};
   fw_rigid_batch_t boxes = fw_rigid_boxes(&wall, 1);
   boxes.geometry = fw_geometry_static();
   fw_scene_draw_t room = {.rigid = &boxes, .rigid_count = 1};
   if (!(fw_scene_geometry(&room, FW_GEOMETRY_RIGID, 0).enabled & FW_GEOMETRY_CAPTURE))
      return 1;
   fw_match_version_t version = {1, 1, 1, 1};
   fw_net_animation_t clock = {0};
   fw_net_animation_tick(&clock, .5f, 1, false);
   if (fw_net_animation_sample(&clock, .5f) != .5f)
      return 1;
   fw_net_animation_timer(&clock, .5f, 1, FW_NET_TIMER_REMAINING);
   float orientation[4] = {0, 0, 0, 1};
   fw_net_lerp_rotation(orientation, orientation, orientation, .5f);
   if (fw_net_animation_seconds(&clock, 1) != .5f || !fw_net_prediction_window(0, 1, 2, 2).valid)
      return 1;
   fw_name_t name;
   if (!fw_name_set(&name, "山田🔥", sizeof("山田🔥") - 1) || !fw_name_valid(&name))
      return 1;
   fw_players_t players;
   fw_match_flow_t flow = {0};
   if (!fw_players_init(&players, 1, FW_PLAYERS_HOST) ||
       !fw_lobby_evaluate(&(fw_lobby_t){0}, &players, true).start ||
       !fw_match_flow_begin(&flow, &players, &(fw_lobby_t){0}, 1, version.map, 60) ||
       !fw_match_flow_reply(&flow, players.local, (fw_match_reply_t){.run = 1, .map = version.map, .success = true}) ||
       !fw_match_flow_tick(&flow, &players) || !fw_match_flow_finish(&flow))
      return 1;
#if FW_HAS_COLLABORATION
   if (game)
   {
      size_t n = 0;
      const void *bytes = fw_editor_map_data(game, &n);
      fw_game_host_editor(game, "map.glb");
      fw_game_editor_message(game, NULL, NULL);
      fw_game_editor_status(game);
      fw_map_file_close(fw_map_file_decode(bytes, n, (fw_component_catalog_t){0}));
   }
#endif
   if (game)
      return fw_game_add_gameplay_revision(game, 1) && fw_renderer_set_gtao(game->renderer, .6f, .85f) &&
             fw_renderer_probe_info(game->renderer, 0, &(fw_probe_info_t){0}) &&
             fw_animator_sample(fw_animators(game->entities, NULL, 0), (fw_entity_id_t){0}, (fw_animator_t){0}, NULL).binding &&
             fw_animator_pose(NULL, 1, NULL, NULL) && fw_ragdoll_activate(NULL, NULL, NULL, 0, 0, NULL) &&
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
