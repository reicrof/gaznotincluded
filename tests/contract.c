// No game callbacks, renderer, original process or network required.
#define FW_VERIFY_WORLD 1
#include "grenville.h"
#include "name_compat.h"
#include <fieldwork/replay_contract.h>
#include <fieldwork/game_time.h>
#include <fieldwork/random.h>
#include <time.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "Contract line %d, tick %u: %s\n", __LINE__, tick, #x); exit(1); } } while (0)
static unsigned tick;

static uint64_t now_ns(void)
{
   struct timespec now;
   clock_gettime(CLOCK_MONOTONIC, &now);
   return (uint64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}

static void ownership(void)
{
   fw_alloc_t *world = fw_world_create(4 << 20);
   CHECK(world);
   Level *root = fw_world_new(world, Level);
   CHECK(root);
   fw_world_set_root(world, root);
   root->routes = fw_world_new(world, Routes);
   CHECK(root->routes && !fw_world_link_registered(world, &root->routes));
   CHECK(fw_world_watch_pointer(world, root->routes));
   CHECK(fw_world_link_registered(world, &root->routes));
   CHECK(!fw_world_allocation_matches(world, root, "Level", sizeof *root, 2));
   CHECK(!fw_world_allocation_matches(world, root, "Host", sizeof *root, 1));
   root->sim.m.player[2].gear[3].ammo = 19;
   root->routes->cursor = 7;
   CHECK(fw_replay_guard_begin(world));
   CHECK(!fw_replay_guard_begin(world));
   CHECK(!fw_replay_guard_end());
   CHECK(fw_replay_guard_begin(world));
   (void)fw_monotonic_ns();
   CHECK(!strcmp(fw_replay_guard_end(), "fw_monotonic_ns"));
   fw_random_stream_t rng = fw_rng_stream(0, 1);
   CHECK(fw_replay_guard_begin(world));
   (void)fw_rng_u32(&rng);
   CHECK(!strcmp(fw_replay_guard_end(), "fw_rng_u32"));
   CHECK(fw_replay_guard_begin(world));
   root->sim.m.player[2].gear[3].ammo++;
   CHECK(!strcmp(fw_replay_guard_end(), "Presentation modified the world"));
   CHECK(fw_world_save(world, "slot", "contract"));
   fw_alloc_t *copies[] = {fw_world_clone(world), fw_world_load("slot", 4 << 20, "contract")};
   uint8_t live[FW_SHARED_BYTES], restored[FW_SHARED_BYTES];
   CHECK(fw_shared_encode(&root->sim, live, sizeof live));
   for (unsigned i = 0; i < 2; i++)
   {
      CHECK(copies[i]);
      Level *copy = fw_world_root(copies[i]);
      CHECK(copy && copy != root && copy->routes != root->routes && copy->routes->cursor == 7);
      CHECK(fw_world_link_registered(copies[i], &copy->routes));
      CHECK(fw_world_allocation_matches(copies[i], copy->routes, "Routes", sizeof(Routes), 1));
      CHECK(fw_shared_encode(&copy->sim, restored, sizeof restored));
      CHECK(!memcmp(live, restored, sizeof live));
      fw_alloc_release(copies[i]);
   }
   fw_alloc_release(world);
   Simulation decoded = {0};
   CHECK(fw_shared_decode(&decoded, live, sizeof live) && decoded.m.player[2].gear[3].ammo == 20);
   CHECK(!fw_shared_decode(&decoded, live, sizeof live - 1));
   live[0] ^= 1;
   CHECK(!fw_shared_decode(&decoded, live, sizeof live));
   fw_light_t light = {.type = FW_LIGHT_POINT, .intensity = 1.3f};
   fw_render_frame_t frame = {.scene = {.lights = &light, .light_count = 1}};
   fw_replay_observation_t a = fw_replay_observe(&frame);
   frame.scene.light_count = 0;
   fw_replay_observation_t b = fw_replay_observe(&frame);
   CHECK(!fw_replay_difference(&a, &a));
   CHECK(!strcmp(fw_replay_difference(&a, &b), "light_count"));
   puts("PASS ownership, bounds, relocation, checkpoint, clock, RNG, mutation, nested inventory, missing light");
}

static void wait_writer(void)
{
   nanosleep(&(struct timespec){.tv_nsec = 1000000}, NULL);
}

static void retained(unsigned players, unsigned ticks)
{
   fw_match_store_t *store = fw_match_store_open(players == 1 ? "solo" : "team", 512ull << 20);
   CHECK(store);
   fw_match_version_t version = {1, 14, 1, FW_SHARED_SCHEMA};
   uint64_t id = fw_match_begin(store, version, 1, 60);
   CHECK(id);
   uint8_t data[FW_SHARED_BYTES];
   fw_match_pose_t poses[MAXP] = {0};
   Simulation state = {0}, decoded;
   uint64_t capture = 0, start = now_ns();
   state.m.count = players;
   static const char *const labels[MAXP] = {
      "山田🔥", "André👩🏽‍🚀", "ليلى", "किरण", "Ольга", "A", "Zoë", "Café", "🎮", "Maximilian the Extraordinary"};
   fw_players_t registry;
   CHECK(fw_players_init(&registry, players, FW_PLAYERS_HOST));
   CHECK(fw_player_set_name(&registry, 0, labels[0]));
   for (unsigned i = 1; i < players; ++i)
      CHECK(fw_players_add_bot(&registry, labels[i]));
   fw_players_publish(&registry, &state.roster, &state.lastPlayer);
   for (tick = 1; tick <= ticks; tick++)
   {
      while (fw_match_metrics(store).queued > 48)
         wait_writer();
      state.now = state.m.ticks = tick;
      for (unsigned i = 0; i < players; i++)
      {
         Player *p = state.m.player + i;
         p->in = p->generation = 1;
         p->pos = v(sinf(tick * .01f + i), i, cosf(tick * .01f + i));
         p->yaw = tick * .005f;
         p->gear[3].ammo = 30 - tick % 30;
         p->shield = (tick % 60) / 60.f;
         poses[i] = (fw_match_pose_t){.flags = FW_MATCH_PLAYER, .id = i + 1, .generation = 1, .position = p->pos};
      }
      uint64_t begin = now_ns();
      CHECK(fw_shared_encode(&state, data, sizeof data));
      CHECK(fw_match_capture(store, (fw_match_frame_t){.tick = tick, .poses = poses, .pose_count = players,
                                                     .players = &state.roster, .world = data, .world_bytes = sizeof data}));
      capture += now_ns() - begin;
   }
   fw_match_finish(store);
   while (fw_match_status(store, id) == FW_MATCH_PENDING && now_ns() - start < 90000000000ull)
      wait_writer();
   CHECK(fw_match_status(store, id) == FW_MATCH_OK);
   fw_match_metrics_t metrics = fw_match_metrics(store);
   fw_match_info_t info;
   CHECK(fw_match_list(store, &info, 1) == 1 && info.first == 1 && info.last == ticks);
   fw_match_store_close(store);
   start = now_ns();
   fw_match_reader_t *reader = fw_match_open(info.path, version, NULL);
   CHECK(reader);
   uint64_t opened = now_ns() - start;
   start = now_ns();
   unsigned samples = 0;
   for (tick = 1; tick <= ticks; tick += ticks > 600 ? ticks / 300 : 1)
   {
      unsigned at = 1 + (tick * 317u) % ticks;
      const fw_match_frame_t *f = fw_match_seek(reader, at);
      CHECK(f && f->tick == at && fw_shared_validate(f->world, f->world_bytes, &decoded));
      CHECK(f->players && fw_roster_valid(f->players) && fw_roster_valid(&decoded.roster));
      for (unsigned i = 0; i < players; ++i)
      {
         const fw_player_t *public = fw_player_at(f->players, i);
         const fw_player_t *embedded = fw_player_at(&decoded.roster, i);
         CHECK(public && embedded && public->id == state.roster.slots[i].id && public->id == embedded->id);
         CHECK(!strcmp(fw_name_text(&public->name), labels[i]) &&
               !memcmp(&public->name, &embedded->name, sizeof public->name));
      }
      const Player *p = &decoded.m.player[players - 1];
      CHECK(decoded.now == at && p->gear[3].ammo == 30 - at % 30 && p->shield == (at % 60) / 60.f);
      samples++;
   }
   printf("OBSERVE synthetic players=%u ticks=%u bytes=%llu capture_us=%.2f worker_us=%.2f "
          "reserved=%llu high_water=%u open_ms=%.2f mean_seek_us=%.2f\n", players, ticks,
          (unsigned long long)info.bytes, capture / (1000. * ticks), metrics.writer_cpu_ns / (1000. * ticks),
          (unsigned long long)metrics.reserved_bytes, metrics.high_water, opened / 1.e6,
          (now_ns() - start) / (1000. * samples));
   fw_match_close(reader);
}

// The public roster and the roster embedded in the generated world travel
// separately. Both must retain the same name and ID across non-linear seeks.
static void legacy_names(void)
{
   const char *path = getenv("GRENVILLE_REPLAY_FIXTURE");
   CHECK(path && *path);
   const fw_match_version_t version = {0x4752454e, 10, UINT64_C(0x8f029b6c27de1914), UINT64_C(0x162b365052b801b5)};
   fw_match_reader_t *reader = fw_match_open(path, version, NULL);
   CHECK(reader && fw_match_info(reader)->first == 1 && fw_match_info(reader)->last == 55);
   const unsigned order[] = {1, 55, 17, 2, 55};
   Simulation decoded = {0};
   for (unsigned i = 0; i < COUNT(order); ++i)
   {
      tick = order[i];
      const fw_match_frame_t *frame = fw_match_seek(reader, tick);
      CHECK(frame && frame->tick == tick && frame->players && frame->world && frame->world_bytes >= OLD_WORLD_BYTES);
      uint8_t scratch[FW_SHARED_BYTES];
      CHECK(!decode_recorded_world(&decoded, frame->world, OLD_WORLD_BYTES - 1, version.schema, scratch));
      CHECK(!decode_recorded_world(&decoded, frame->world, OLD_WORLD_BYTES + 1, version.schema, scratch));
      uint8_t broken[OLD_WORLD_BYTES];
      memcpy(broken, frame->world, sizeof broken);
      memset(broken + 8 + 20, 'A', 40); // No terminator in the original field.
      CHECK(!decode_recorded_world(&decoded, broken, sizeof broken, version.schema, scratch));
      CHECK(decode_recorded_world(&decoded, frame->world, OLD_WORLD_BYTES, version.schema, scratch));
      const fw_player_t *host = fw_player_host(frame->players);
      const fw_player_t *recorded = fw_player_host(&decoded.roster);
      CHECK(host && host->id == 1 && !strcmp(host->name.utf8, "01 Scout"));
      CHECK(recorded && recorded->id == host->id && !strcmp(recorded->name.utf8, host->name.utf8));
   }
   fw_match_close(reader);
   puts("PASS release 10 solo replay and embedded player names across seeks");
}

int main(void)
{
   const char *value = getenv("FW_CONTRACT_TICKS");
   char *end;
   long ticks = strtol(value ? value : "321", &end, 10);
   CHECK(!*end && ticks >= 2 && ticks <= 36000);
   ownership();
   legacy_names();
   retained(1, ticks);
   retained(MAXP, ticks);
   return 0;
}
