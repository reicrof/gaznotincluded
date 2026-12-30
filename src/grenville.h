#pragma once
#include <fieldwork/game.h>
#include "simulation.h"
#include "visuals.h"
#include <fieldwork/animator.h>
#include <fieldwork/particles.h>
#include <fieldwork/decals.h>
#include <fieldwork/surface_layer.h>
#include <fieldwork/network.h>
#include <fieldwork/match_flow.h>
#if !FW_GAME_MANAGED_MATCHES
#error "Rebuild the Fieldwork SDK with managed match support"
#endif
#include <fieldwork/picking.h>
#include <fieldwork/audio.h>
#include <fieldwork/collider.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#define v fw_vec3
#define add fw_add
#define sub fw_sub
#define mul fw_scale
#define dot fw_dot
#define ZERO ((V){0})
#define PI 3.14159265f
#define DT FW_TICK_DT
#define FRAG_RADIUS 4.f
#define ADS_ALIGNED .84f
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
static inline float len(V a)
{
   return sqrtf(dot(a, a));
}
static inline V unit(V a)
{
   return mul(a, 1 / fmaxf(len(a), .00001f));
}
static inline float clamp(float a, float l, float h)
{
   return fminf(h, fmaxf(a, l));
}
static inline V up(float y)
{
   return v(0, y, 0);
}
static inline V forward(float a)
{
   return v(sinf(a), 0, -cosf(a));
}
static inline V right(float a)
{
   return v(cosf(a), 0, sinf(a));
}
static inline V flat(V a)
{
   return v(a.x, 0, a.z);
}
static inline V cross(V a, V b)
{
   return v(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static inline V rotate(V a, float yaw)
{
   return add(add(mul(right(yaw), a.x), up(a.y)), mul(forward(yaw), -a.z));
}
static inline float noise(unsigned n)
{
   n ^= n >> 16;
   n *= 0x7feb352du;
   n ^= n >> 15;
   n *= 0x846ca68bu;
   n ^= n >> 16;
   return (n & 0xffff) / 65535.f;
}
enum
{
   AVATARS = 10,
   ACTORS = AVATARS + 1,
   CHARACTER_COUNT = ACTORS + 1,  // The first-person arms have their own rig.
   SHAPES = 16,
   LOCAL_BUS = 3,
   VEHICLE_BUS = 4,
   DIRECT_BUS = 5,
   AUDIO_TICKS = 16,
   MOTOR_LAYERS = 5,
   AMBIENCE_BUS = 2,
   GRID = 144
};
// Effect packets carry a signed byte, with -1 for a silent visual.
// Events are consumed once; only custom rendering inputs enter Simulation.fx.
typedef struct
{
   V a, b;
   int kind, sound;
} Effect;

enum
{
#define SOUND(id, file, gain, reach, ms) S_##id,
#include "sound_bank.def"
#undef SOUND
   SOUNDS
};
_Static_assert(SOUNDS <= 128, "Effect sound exceeds its wire field");
enum
{
   EMPTY,
   PISTOL,
   NINE,
   SNUB,
   UZI,
   AK,
   M4,
   SAW,
   SNIPER,
   HUNT,
   BENELLI,
   DOUBLE,
   FIELD,
   AXE,
   FRAG,
   SMOKE,
   FIRE,
   APPLE,
   CORE,
   AMMO,
   GAS,
   REFILL,
   HEAL,
   EAGLE, // Keep existing item numbers stable in snapshots and recordings.
   ITEMS
};

static inline bool is_gun(int id) { return (id >= PISTOL && id <= FIELD) || id == EAGLE; }
static inline bool is_weapon(int id) { return is_gun(id) || id == AXE; }
static inline bool is_pistol(int id) { return (id >= PISTOL && id <= SNUB) || id == EAGLE; }
static inline bool is_shotgun(int id) { return id >= BENELLI && id <= FIELD; }

// The first three team upgrade bits are the shop unlocks (GAS through HEAL).
// Three event routes belong to the power controls and wave button.
// The existing match word carries one bit per collectible in route order.
enum { EYE_CAPTURED = 1 << (HEAL - GAS + 1), EYE_CAPACITY = FW_FLOW_ROUTES - 3,
       CONTROL_CAPACITY = CONTROL_EYE + EYE_CAPACITY, POWER_CHANNEL = 1, WAVE_CHANNEL = 2 };
static inline int capture_bit(int control)
{
   _Static_assert((EYE_CAPTURED << (EYE_CAPACITY - 1)) <= UINT8_MAX, "Capture bits must fit the match snapshot");
   return control >= CONTROL_EYE && control < CONTROL_CAPACITY ? EYE_CAPTURED << (control - CONTROL_EYE) : 0;
}
enum { MODEL_SLOTS = 240 };
enum
{
   ASSAULT,
   SUPPORT,
   ENGINEER
};
enum
{
   LOBBY,
   PREP,
   WAVE,
   BREAK,
   WIN,
   LOSS,
   ENDED
};
enum
{
   HOME,
   ROOM,
   GAME,
   PAUSE,
   SHOP,
   WARDROBE,
   OPTIONS,
   JOIN,
   RESULTS,
   ROLES
};
enum
{
   WALK,
   LASER,
   BOMB,
   HEAVY,
   DRONE
};
enum
{
   USE = 1,
   BASH = 2,
   JUMP = 4,
   RELOAD = 8,
   DOWN = 16,
   UP = 32,
   DROP = 64,
   GO = 128,
   READY = 256,
   FREE = 512,
   STOP = 1024,
   TOOL = 2048,
   CANCEL = 4096,
   THROW = 8192,
   DROP_WEAPON = 16384,
   SHOVE = 32768
};
enum
{
   ACT_NONE,
   ACT_START,
   ACT_POWER,
   ACT_GEN,
   ACT_SHOP,
   ACT_GET,
   ACT_PROP,
   ACT_REVIVE,
   ACT_RIDE,
   ACT_EXIT,
   ACT_CAPTURE,
   ACTION_COUNT
};
static inline bool is_control_action(int action)
{
   return (action >= ACT_START && action <= ACT_SHOP) || action == ACT_CAPTURE;
}

enum
{
   CHAIR,
   TABLE,
   BARREL,
   CRATE,
   SHELF,
   COUCH,
   CANOE,
   WOODPILE,
   LOG
};
typedef struct
{
   const char *name;
   int price, cap, mags, body, head, pellets;
   float delay, reload, range, speed, spread, aim, length;
   bool automatic;
} Spec;
extern const Spec item[ITEMS];
extern const char *const classes[3], *const faces[10];
typedef struct
{
   float reach, stop, speed, charge, recovery;
} Attack;
extern const Attack attacks[];
enum { OUTAGE_TICK = 300 };
#define MUZZLE_LIGHT_TIME .085f
enum { MUZZLE_TICKS = (MUZZLE_SMOKE_MS * FW_TICK_RATE + 999) / 1000 };
typedef struct
{
   V pos, size;
   int kind;
   float yaw;
   Id id;
   fw_shape_t shape[SHAPES];
   unsigned count;
} Furniture;
typedef struct
{
   V p, sz;
   float tilt;
   unsigned control; // One-based control role for confirmed hits and solid contacts.
   bool authored; // The map entity creates its collider. Test racks have no source.
} Wall;
// Stable mark IDs in public matches and the host contact stream.
enum { SOLE, METAL_FOOT, HEAVY_FOOT, TREAD, BODY_DRAG, SCUFF, PUNCTURE, CRATER, PRINT_TYPES };
enum { LODGE_NODES = 4096 }; // Fieldwork's source document limit.
typedef struct
{
   fw_instance_t art[4300];
   uint16_t artNode[4300], meshNode[620]; // One-based indices, zero for debug racks.
   int n, ns, doors, windows;
   unsigned fixedCount;
   unsigned coverNode;
   fw_surface_patch_t cover;
   fw_surface_brush_t brushes[PRINT_TYPES];
   struct
   {
      int box, source;
   } lights[48];
   int nl;
   Wall solid[680];
   int mesh[620];
   V xyz[620];
   V scale[620];
   float angle[620];
   int nm;
} Lodge;

typedef struct { uint32_t slot, kind; } LodgeProp;
enum { NORTH_SEARCH, SOUTH_SEARCH, HEARTH_GLOW, CAMP_GLOW, BREAKER_BEACON, GENERATOR_BEACON, FIXTURES };
typedef struct
{
   Lodge layouts[3]; // Two, three or four entrances, selected by the starting roster.
   struct LodgeNode *nodes;
   unsigned count;
   unsigned fixtureNodes[FIXTURES];
   fw_light_settings_t fixtures[FIXTURES];
   Furniture props[PROPS];
   char propNames[PROPS][128], controlNames[CONTROL_CAPACITY][128], skyName[128];
   V spawn[MAXP];
   fw_authored_id_t propIds[PROPS];
   int eyeCount;
   fw_part_pose_t eyePose[EYE_CAPACITY];
   int eyeModel[EYE_CAPACITY];
   const fw_flow_graph_t *graphs[CONTROL_CAPACITY];
   fw_reflection_probe_t probes[FW_MAX_REFLECTION_PROBES];
   unsigned probeCount;
   V controls[CONTROL_CAPACITY];
   fw_authored_id_t controlIds[CONTROL_CAPACITY];
   fw_interaction_t actions[CONTROL_CAPACITY][FW_INTERACTION_SLOTS];
   bool proximity, timers, contacts[CONTROL_CAPACITY];
} LodgeMap;
typedef struct
{
   int what, index, part;
   float dist;
   V point, normal;
} Hit;
enum
{
   MISS,
   MAP,
   PROP,
   BOT,
   HUMAN
};
enum {
   MOVE_AHEAD, MOVE_BACK, MOVE_LEFT, MOVE_RIGHT, SPRINT, LEAP, INTERACT, TOSS, DISCARD, RELOAD_GUN,
   FIRE_GUN, AIM_GUN, STRIKE, SUPPLIES, SLOT_ONE, SLOT_TWO, SLOT_THREE, SLOT_FOUR, SLOT_FIVE,
   GAME_BUTTONS
};
typedef struct
{
   int clients;
   bool characters, playtest, defense, test, headless, autoPlay, threaded, solo, host, relay, netStats, coopTest,
       continuity, interactions;
   int frames, style;
   bool offline, joinMenu, managed, loopback, shared, editor;
   bool noHistory, rewind, record, hostViewer, recover;
   const char *playback, *review, *base;
   const char *rawName;
   fw_name_t selected, *pendingName;
   bool promptName;
   int lock;
   char history[1024], slot[1024];
   const char *connect, *code, *cert, *key, *roots;
   int port, directoryPort;
} Launch;

Launch launch_defaults(void);
void launch_help(void);
bool parse_launch(Launch *out, int argc, char **argv);

// The gameplay ragdoll API creates limbs in FW_PHYSICS_CATEGORY_DEFAULT.
enum { CONTACT_UPRIGHT = 1u << 1, CONTACT_FURNITURE = 1u << 2 };
typedef struct
{
   fw_ragdoll_scene_t *scene;
   fw_ragdoll_id_t id[FALLS];
   unsigned serial[FALLS], tick;
   unsigned ended_at;
   bool ending;
   unsigned applied[FALL_IMPACTS];
} FallenRobots;

enum
{
   INPUT_HISTORY = 64,
   REQUESTS = 32,
   LOOT_PAGES = 4,
   SHOT_PAGE = 2 + LOOT_PAGES,
   SHOTS_PER_PAGE = 32,
   SHOT_PAGES = BULLETS / SHOTS_PER_PAGE,
   SCENE_PAGES = SHOT_PAGE + SHOT_PAGES,
   LOOT_PER_PAGE = DROPS / LOOT_PAGES
};
enum { REQUEST_PLAY, REQUEST_LOBBY, REQUEST_RESULTS };
typedef struct
{
   unsigned run, id;
   uint8_t context;
   Cmd cmd;
} Request;
typedef struct
{
   Request items[REQUESTS];
   unsigned head, count, last;
} Requests;
typedef struct
{
   unsigned tick;
   size_t size;
   uint8_t data[FW_NET_PAYLOAD];
} ScenePage;
typedef struct
{
   uint64_t sequence;
   unsigned sent;
   Cmd cmd;
} Sample;
typedef struct
{
   Sample history[INPUT_HISTORY];
   uint64_t ack;
   V error;
   float vertical, kick, cooldown;
   bool grounded;
   int shownShots;
   unsigned predictedAt, feedbackCount;
} Prediction;

// Transient guest poses. Discrete ownership, inventory and confirmed
// timers remain in the snapshots and never depend on the display rate.
typedef struct
{
   fw_net_animation_t reload, charge, toss, swipe, recoil, flash;
   int slot, item;
   unsigned generation;
   bool feeding;
} GuestActions;
typedef struct
{
   fw_net_animation_t attack, recovery, flash;
   int wave, kind;
} GuestRobotActions;
typedef struct
{
   V pos;
   float yaw, pitch;
} GuestPose;
typedef struct
{
   GuestPose player[MAXP], enemy[ENEMIES];
   Quad bike;
   Pose prop[PROPS];
   V loot[DROPS];
   bool valid;
} GuestFrame;
typedef struct
{
   Match target;  // Latest authoritative state. Only the guest's display is smoothed.
   Prediction prediction;
   GuestFrame previous;
   GuestActions actions[MAXP];
   GuestRobotActions robots[ENEMIES];
   uint64_t seq, lastFrame, sceneSince;
   unsigned spraySerial;
   unsigned arrived, requestId, loadReplyTick;
   Requests outgoing;
   ScenePage pages[SCENE_PAGES];
   int blend, propBlend, lootBlend[LOOT_PAGES], lastRole, lastAvatar;
   fw_net_path_t path[MAXP];
   unsigned maxQueue, maxGap, rejected, ackSamples, snaps;
   double ackMs;
   float maxCorrection;
} Multiplayer;

// Restorable inputs and unapplied requests. Transport, presentation
// and the guest prediction buffer stay with the session.
typedef struct
{
   uint64_t input[MAXP];
   Cmd continuous[MAXP];
   unsigned heard[MAXP], lastRun;
   Requests requests[MAXP];
} Authority;

// Local rendering preferences. Never part of the replicated Match.
enum
{
   GRID_AUTO,
   GRID_ON,
   GRID_OFF
};
enum
{
   LIGHT_ROOM,
   LIGHT_LAMPS,
   LIGHT_POWER
};
typedef struct
{
   V position, color;
   float intensity, radius;
   float pulse, frequency, phase, sway, swayFrequency;
   bool grid, flicker, shadows;
} Lamp;
typedef struct
{
   float ambient[2], moon, density;
   V fog[2];  // Blackout, powered.
   Lamp lamps[LAMP_COUNT];
} LightSettings;
typedef struct
{
   V right, direction;
} LampAxes;
typedef struct
{
   fw_authored_id_t lampIds[LAMP_COUNT], skyId;
   LampAxes lamps[LAMP_COUNT];
   V moonColor, moonDirection;
} LightRig;
typedef struct
{
   LightSettings map, local, saved, draft;
   LightRig rig;
   char path[1024], source[4096];
   uint64_t mapHash;
   bool open, inspector, hasLocal, releaseInput, overrideActive;
   int page, preview, selected, drag;
   float previewTime;
   uint64_t previewStart;
   const char *status;
} Lighting;

// Bind directly to the existing simulation records. Components hold local
// links and gameplay state that cannot be sent as slot numbers.
enum { LIMBS = 13, LIMB_CAPACITY = MAXP * LIMBS };
enum { LIGHT_ENTITIES = LAMP_COUNT + 1 + FIXTURES };
enum { ENTITY_CAPACITY = LODGE_NODES + CONTROL_COUNT + LIGHT_ENTITIES + MAXP + ENEMIES + PROPS + 1 + DROPS + BULLETS + FIELDS + LIMB_CAPACITY };
typedef struct
{
   uint32_t slot, generation;
   V grip, previous;
   fw_interaction_button_t use;
   bool positioned;
   Id carried, vehicle;
   bool active;
} PlayerLinks;
typedef struct
{
   uint32_t slot, wave, kind;
   Id target;
   bool active;
} RobotLinks;
typedef struct
{
   Id driver, passenger;
} VehicleLinks;

typedef struct
{
   uint32_t slot, serial, type;
   Id owner;
} SpawnLinks;

typedef struct
{
   fw_surface_history_t marks;
   fw_surface_trail_t wheels[4], bodies[MAXP + FALLS], boots[MAXP];
} GroundTracks;

// Only the admission and input adapter needs this state. Restart it with
// private recordings. Keep physical controls and routing out of gameplay.
typedef struct
{
   fw_players_t players;
   fw_name_t chosen;
   fw_match_flow_t flow;
   Authority host;
   Cmd local;
   int menu, back, me, tab, focus, hover, style, debugCmd;
   bool buttons[GAME_BUTTONS], click, enter;
   float x, y, sens;
   bool toggle, aiming, leave;
   int lastSeat;
} InputAdapter;


// A route suggests a direction. Movement is always clipped against the current
// geometry, including furniture still in motion while the navmesh settles.
typedef struct
{
   V c, half;
   int prop;
} Obstacle;
enum
{
   SIDE = 177,
   DECK = SIDE * SIDE,
   LAYERS = 4,
   AIR = LAYERS * DECK
};
typedef struct Routes
{
   Obstacle box[680 + PROPS * SHAPES];
   int fixed, count;
   uint8_t baked[AIR];
   int searches, cursor;
   bool waiting[ENEMIES], granted[ENEMIES];
} Routes;

typedef struct
{
   Simulation sim;  // World root at offset zero.
   fw_ragdoll_actor_t downed[MAXP];
   fw_physics_t *world;
   Routes *routes;
   fw_nav_mesh_t *nav[2];
   Furniture furn[PROPS];
   Lodge lodge;
   GroundTracks tracks;  // Public marks, private interpolation and contact state.
   // Map instance IDs belong to the local registry, outside the shared replay.
   Id fixed[LODGE_NODES + 1], fixtures[FIXTURES];
   Id match; // Authority only. Owns global graph progress for this round.
   Id copies[EYE_CAPACITY - 1]; // Level handles only. Match review uses the capture bits.
} Level;
_Static_assert(offsetof(Level, sim) == 0, "World root");

typedef struct
{
   Cmd local;
   int menu, back, tab, debugCmd;
   float sens;
   bool toggle, leave;
   fw_name_t chosen;
} MenuInput;

MenuInput menu_state(const InputAdapter *s);

typedef struct
{
   bool active, running;
   V listener;
} ReviewAudio;

typedef struct App
{
   fw_game_t *game;
   Simulation *sim;
   Level *level;
   InputAdapter input;
   bool watching, menuInput, liveToggle;
   float liveSens;
   fw_entity_registry_t *reg;
   const LodgeMap *map;
   Launch opts;
   Lighting lighting;
   fw_volume_shader_t mist;
   bool exteriorVolumes;
   char code[26], notice[128];
   fw_text_edit_t nameDraft;
   bool codeFocus, nameSaved, nameRefused;
   fw_name_t rejectedName;
   fw_player_roster_t testedRoster;
   unsigned testedRun;
   int ttl, palette;
   float vol;
   fw_ui_canvas_t ui;
   const fw_part_t *model[MODEL_SLOTS];
   struct CharacterRig *actors, *authorityRig;
   fw_animator_binding_t *animations, *authorityAnimations;
   FallenRobots fallen;
   struct fw_editor_ragdoll_state_t *studio;
   int charactersReady, charactersQueued;
   bool startWhenReady;
   fw_editor_animation_t preview;
   int inspected;
   float previewAngle;
   bool characterSource;
   fw_audio_t *audio;
   const fw_audio_clip_t *sounds[SOUNDS];
   unsigned soundSequence, steps[MAXP], landings[MAXP];
   // Presentation only. Hovering must not modify the simulation or replay.
   unsigned uiItem, hotItem;
   bool pointerMoved;
   double nextHighlight;
   fw_audio_playback_t highlight;
   bool aimingSound;
   fw_alloc_tmp_t acousticScope, matchScope;
   fw_physics_t *acousticWorld;
   fw_audio_playback_t wind, bed, hearth, generator;
   uint64_t reviewId, reviewGridTick;
   ReviewAudio reviewAudio;
   fw_audio_playback_t motor[MOTOR_LAYERS], flames[FIELDS];
   bool headphones;
   fw_net_t *net;
   char announcedRoom[FW_NET_ROOM_MAX + 1];
   bool guest, connected, joiningEditor, editorHost;
   bool editing, scrubbing;
   int bindingPage, bindingRow, bindingSlot;
   MenuInput pendingMenu;
   uint64_t mapRevision;
   struct App *matchScene;  // Presentation only, outside the saved world.
   fw_alloc_t *reviewLevel;  // Owned by the match scene, never the live level.
   bool thirdPerson;
   Multiplayer mp;
   float sfx, uiVol, nameSize, ambience;
   char prefs[1024];
   int checks, coopSteps;
   fw_player_id_t testPlayer;
   Id testPawn;
   struct
   {
      int phase, step;
      unsigned since;
   } trial;
   unsigned readyRun;
   unsigned testStart;
} App;
static inline Id control_id(const App *g, int k)
{
   return k < CONTROL_COUNT ? g->sim->control[k] : g->level->copies[k - CONTROL_COUNT];
}

static inline Wall collectible_stand(V at, float scale, int k)
{
   return (Wall){sub(at, v(0, .44f * scale, 0)), mul(v(.46f, .12f, .46f), scale), 0, k + 1, false};
}
enum { OPEN_HOST = 40, OPEN_JOIN, OPEN_HOME, OPEN_NAMED };
void name_entry(App *g, bool retry);
void save_player_name(App *g);
void name_focus(App *g, bool code);
fw_binding_config_t controls_config(bool local, bool rewind, bool persist);
void cancel_edit(App *g);
bool rewind_branch(fw_game_t *game, fw_track_range_t discarded);
extern const fw_game_timeline_ops_t lodge_timeline;
bool gameplay_message(const fw_net_message_t *event);
bool gameplay_input(const fw_game_t *game, const fw_game_event_t *event);
bool recording_config(Launch *o, fw_game_config_t *config);
void gren_recording_close(Launch *o);
bool recording_begin(App *g);
void recording_tick(App *g);
void host_playback_status(App *g);
void stage_menu(App *g, MenuInput before);
void gren_match_sample(const fw_game_t *game, fw_match_sample_t *out);
enum { CREW = 1, ROBOTS = CREW + MAXP };
enum { MARK_SHOT = 1, MARK_KILL, MARK_SPAWN, MARK_IMPACT, MARK_OBJECTIVE };
fw_match_version_t match_version(const App *g);
fw_match_version_t match_resume(const fw_game_t *game);
fw_match_render_ops_t match_render(void);
bool review_file(App *g);
void gren_mark(App *g, unsigned kind, unsigned actor, unsigned value, V pos);
void mark_objective(App *g);
App *test_app(fw_alloc_t *frame);
void publish_roster(App *g);
extern const fw_game_map_ops_t lodge_maps;
bool lodge_decode(App *g, fw_alloc_t *storage, const void *bytes, size_t size);
void maintain_session(fw_game_t *game, bool restarted);
bool build_round(App *g, fw_alloc_t *level);
void load_round(App *g);
void advance_loading(App *g);
void report_load_failure(App *g);
bool build_world(App *g, fw_alloc_t *level);
void replay_capture(fw_game_t *game, void *root);
void replay_restored(fw_game_t *game, void *root);
uint64_t private_replay_digest(const fw_game_t *game, uint64_t hash);
uint64_t replay_digest(const fw_game_t *game, uint64_t hash);
void resume_controls(App *g);
void replay_presented(fw_game_t *game, fw_frame_info_t info);
void replay_menu_event(fw_game_t *game, uint16_t type, const void *data, size_t size);
const char *lodge_file(void);
// Keep GLB enum names paired with native IDs. Only unarmed loot and
// positional cues with a matching particle burst are offered in F12.
#define LODGE_REWARDS(X) \
   X("Gold Desert Eagle", EAGLE) X("M1911", PISTOL) X("M4", M4) X("Wood Axe", AXE) X("Apple", APPLE)
#define LODGE_CUES(X) X("Buy", S_BUY) X("Pickup", S_PICKUP) X("Heal", S_HEAL) X("Switch", S_SWITCH) \
   X("Breaker", S_BREAKER) X("Generator", S_GENERATOR)
extern const fw_flow_catalog_t lodge_flow;
typedef struct { uint32_t item; V velocity; } SpawnItem;
typedef struct { uint32_t sound; } PlayCue;
typedef struct { uint32_t amount; } Award;
bool bind_control_graphs(App *g);
bool can_collect(const fw_game_t *game, fw_interaction_event_t event);
const fw_flow_graph_t *control_graph(const fw_game_t *game, fw_interaction_event_t event);
fw_component_catalog_t lodge_catalog(void);
bool lodge_bind_prop(App *g, int slot, Id id);
bool lodge_bind_static(App *g);
bool lodge_bind_lights(App *g);
bool load_lodge(fw_game_t *game, const void *bytes, size_t size);
static inline fw_nav_agent_t *bot_agent(App *g, int i)
{
   return fw_entity_lookup(g->reg, g->sim->botId[i]).navigation;
}
uint64_t lighting_hash(const LightSettings *s, const LightRig *rig);
extern const char *const lamp_names[LAMP_COUNT];
void lighting_init(Lighting *lighting, const char *path);
bool lighting_save(Lighting *lighting);
bool lighting_panel(fw_game_t *game, fw_editor_panel_t *panel);
bool lighting_save_map(Lighting *lighting);
bool lighting_check_map(const char *path);
const LightSettings *lighting_current(const App *g);
bool lighting_powered(const App *g);
bool open_match(App *g);
bool bind_player(App *g, int slot, Id id);
void retire_player(App *g, int slot);
bool guest_entities(App *g);
void sync_actors(App *g);
PlayerLinks *FW_NULLABLE player_links(App *g, int slot);
void drain_removals(App *g);
uint32_t spawn_serial(App *g);
void set_drop(App *g, int slot, Drop value);
void set_area(App *g, int slot, Field value);
void set_round(App *g, int slot, Round value);
int attack_owner(const App *g, Id id, int kind);
bool fire_round(App *g, Round value);
bool grid_bind(App *g);
void grid_sync(App *g);
void grid_set_stage(App *g, int stage);
void lighting_environment(const App *g, fw_environment_t *env, fw_environment_t *steady);
fw_light_t lighting_source(const App *g, int index);
fw_light_t lighting_lamp(const App *g, int index, fw_light_t source, float flicker);
void lighting_glass(fw_instance_t *glass, const fw_light_t *source, bool powered);
void clear_controls(App *g, bool cancel);
fw_lobby_status_t crew_lobby(const App *g, bool start_requested);
static inline bool dedicated(const App *g)
{
   // Scripted hosts drive a real local player, even without a display.
   return g->opts.host && g->opts.headless && !g->opts.autoPlay && !g->opts.playtest;
}
static inline bool ready_votes(const App *g)
{
   return (!g->guest || g->connected) && crew_lobby(g, false).policy == FW_LOBBY_ALL_READY;
}
static inline bool loading(const App *g)
{
   return g->input.flow.stage == FW_MATCH_STAGE_LOADING || g->input.flow.stage == FW_MATCH_STAGE_CANCELLED;
}
static inline bool playing(const App *g)
{
   return !loading(g) && g->sim->m.phase >= PREP && g->sim->m.phase <= BREAK;
}
static inline Player *self(App *g)
{
   return &g->sim->m.player[g->input.me];
}
static inline CameraMotion *camera_motion(const App *g)
{
   return &g->sim->cameras[g->input.me];
}
static inline int slots(Player *p)
{
   return p->role == SUPPORT ? 5 : 4;
}
static inline int maxhp(Player *p)
{
   return 5 + (p->role == SUPPORT);
}
static inline Gear *held(Player *p)
{
   return &p->gear[(unsigned)p->sel < 5 ? p->sel : 0];
}
static inline V eye(Player *p)
{
   return add(p->pos, up(p->hp > 0 ? .62f : -.46f));
}
static inline V look(Player *p)
{
   return fw_camera_forward((fw_camera_t){.yaw = p->yaw, .pitch = p->pitch});
}
static inline V shot_origin(Player *p)
{
   V at = add(eye(p), mul(look(p), .42f));
   return p->aim ? at : add(at, add(mul(right(p->yaw), .105f), up(-.1f)));
}
static inline fw_body_t *body(const App *g, Id id)
{
   return fw_entity_lookup(g->reg, id).body;
}
static inline int left(App *g)
{
   int n = 0;
   for (int i = 0; i < ENEMIES; i++)
      n += g->sim->m.enemy[i].hp > 0;
   return n;
}
static inline float botHeight(int k)
{
   return ((float[]){1.8f, 1.8f, 1.35f, 2.7f, .64f})[k];
}
typedef struct
{
   float rise, back, aimRate, inertia;
} Handling;
extern const Handling handling[ITEMS];
float view_fov(App *g);
Gear equip(int type);
int reserve(Player *p, Gear *w);
int pockets(Player *p, Gear *w);
const char *offer_error(Match *m, Player *p, int t);
bool buy(App *g, Player *p, int what);
void build_lodge(App *g, int count);
void preview_owners(App *g, const App *live);
bool reset_world(App *g);
bool place_pawn(App *g, int i);
V arrival_point(App *g, int i);
bool arrive(App *g, int i, bool returning);
void update_lock(App *g);
bool init_level(App *g, fw_alloc_t *level, fw_entity_registry_t *entities);
void release_world(App *g);
void sync_props(App *g);
void paths(App *g);
void reset_routes(App *g, fw_alloc_t *level);
uint64_t route_digest(const Level *level, uint64_t hash);
void pursue(App *g, Robot *r, V target, float speed);
void kick_drone(App *g, Robot *r);
bool sightline(App *g, V from, V to);
Hit sample(App *g, V o, V d, float range, float width, int target, int ignore);
V spread(V d, float angle, unsigned seed);
V aimed_shot(V forward, int gun, int pellet, unsigned seed);
void cameras_tick(App *g, bool sameRun);
void guest_actions_tick(App *g, bool sameRun);
Player display_player(const App *g, int slot, float alpha);
Quad display_bike(const App *g, float alpha);
Robot display_robot(const App *g, int slot, float alpha);
Pose display_prop(const App *g, int slot, float alpha);
V display_drop(const App *g, int slot, float alpha);
Hit cast(App *g, V origin, V dir, float range, int targets, int ignore);
bool clear(App *g, V a, V b);
void start(App *g);
void lobby(App *g);
void simulate(App *g);
bool standing_space(App *g, V *center, int ignore);
void drive(App *g);
void shove(Quad *q, V direction);
V seat_pos(const Quad *q, int seat);
void cue(App *g, V a, V b, int kind, int sound);
void effect(App *g, Effect e);
void emit(App *g, Effect e, int except);
bool network(App *g);
bool gren_network_sample(const fw_game_t *game, fw_game_network_sample_t *out);
void close_net(App *g);
void transmit(App *g);
void receive(App *g);
void go(App *g, int menu);
void set_palette(App *g, int palette);
void message(App *g, const char *msg);
void control(App *g);
bool check_sights(fw_alloc_t *frame);
bool check_assets(const char *directory, bool test_drops);
bool check_character(
    const void *bytes, size_t size, fw_alloc_t *arena, fw_alloc_t *frame, const char *path, bool arms, bool test_drop);
bool load_characters(App *g, bool wait);
void close_studio(App *g);
bool character_dirty(const fw_game_t *game);
void character_tool(fw_game_t *game, fw_editor_tool_t *tool);
bool select_character(fw_game_t *game, const fw_scene_hit_t *hit);
void event(fw_game_t *game, const fw_game_event_t *e);
void overlay(fw_game_t *game, const fw_view_t *view, const fw_scene_draw_t *scene, fw_frame_overlay_t *out);
fw_camera_t camera(const fw_game_t *game, float alpha);
void draw(const fw_scene_context_t *ctx, fw_scene_draw_t *scene);
void draw_map(const fw_scene_context_t *ctx, fw_scene_draw_t *scene);
const void *decode_map_preview(fw_alloc_t *storage, const void *glb, size_t size);
bool media(App *g);
bool open_audio(App *g);
fw_effect_catalog_t gren_effects(void);
void configure_audio(fw_game_config_t *config);
uint32_t sound_id(int id);
uint32_t one_shot_id(int id);
void sound(App *g);
void ui_sound(App *g, int id);
void local_sound(App *g, int id);
void world_sound(App *g, int id, V at);
int shot_sound(int gun, unsigned count);
int load_sound(const Gear *gear, float remaining);
float gust(float t);
void atmosphere(const fw_scene_context_t *ctx, fw_scene_draw_t *scene);
void atmosphere_resolution(fw_game_t *game, const fw_view_t *view);
void guest_acoustics(App *g, bool active);
void sound_listener(App *g, fw_camera_t camera);
void mix_scene(App *g, App *scene, fw_camera_t camera);
void landscape_sound(App *g, App *scene, V listener);
void movement_sound(App *g, App *scene);
void stop_scene_loops(App *g);
void stop_scene_sound(App *g);
bool record_sound(App *g, int id, V at);
void review_audio(App *g, const fw_match_view_t *viewer);
int phase_sound(int phase);
bool spatial_mode(App *g, bool headphones);
void viewmodel(App *g, const fw_view_t *view, float alpha, fw_frame_overlay_t *out);
void test_tick(App *g);
int reload_pocket(Player *p, Gear *w);
void reload_done(Player *p, Gear *w);
bool refill(Player *p, bool one);
bool give(Player *p, Gear w);
bool check_fall_isolation(App *g);
void record_fall(App *g, int i, V hit, V impulse);
bool fall_visible(const Simulation *s, int i, unsigned tick);
float fall_fade(const App *g, int i, float alpha);
void fall_shot(App *g, V from, V to);
void fall_props(App *g);
void frag_impulse(App *g, V origin);
bool valid_impact(const FallImpact *impact);
void tick_falls(App *g);
void clear_falls(App *g);
bool load_survivor_rig(App *g);
void release_survivor(App *g, int i, V from);
void remove_survivor(App *g, int i);
void sync_survivors(App *g);
enum { RECOVERY_TICKS = 24 };
bool valid_fall(const RobotFall *f);
void damage_bot_at(App *g, int i, int dmg, int owner, V hit, V impulse);
void damage_bot(App *g, int i, int dmg, int owner);
void damage_player(App *g, int i, int dmg, V from);
bool drop_item(App *g, Gear gear, V pos, V vel, int owner, bool armed);
void weapons(App *g, int index);
void projectiles(App *g);
void enemies(App *g);
float windup(const Robot *r);
bool can_start_wave(const Match *m);
bool begin_wave(App *g);
extern const fw_interaction_action_t actions[ACTION_COUNT];
void interaction_contact(fw_game_t *game, const fw_physics_contact_t *contact);
void interact(App *g, int i);
void open_supplies(App *g, int i);
void send_cmd(App *g, Cmd c);
V walk_velocity(Player *p, const Cmd *c);
void ground_configure(Lodge *lodge, const fw_surface_patch_t *patch);
fw_surface_layer_t ground_layer(const Level *level);
void ground_draw(const fw_scene_context_t *ctx, fw_scene_draw_t *scene);
void ground_contacts(App *g);
void ground_impact(App *g, Effect e);
void ground_spray(App *g);
void wheel_track(App *g, int wheel, const V *point, float yaw, float slip);
float ground_speed(const Level *level, V pos);
void client_tick(App *g, Cmd c);
void reconcile(App *g, uint64_t ack, bool snap);
void local_flash(App *g, Player *p);
bool network_checks(const App *host);
void defense_check(App *g);
void coop_check(App *g);
void continuity_check(App *g);
void playtest(App *g);

void gaits_tick(App *g);
void visuals_tick(App *g);
void age_effects(Simulation *s);
bool create_effects(fw_alloc_t *level, Simulation *s);
void ambient_tick(App *g);
void combat_overlay(App *g, const fw_view_t *view, fw_frame_overlay_t *out);
void burst_fx(App *g, Effect e);
void surface_mark(App *g, Effect e);
