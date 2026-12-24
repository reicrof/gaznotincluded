#pragma once
#include <fieldwork/game.h>
#include <fieldwork/animation.h>
#include <fieldwork/particles.h>
#include <fieldwork/network.h>
#include <fieldwork/picking.h>
#include <fieldwork/audio.h>
#include <fieldwork/collider.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

typedef fw_vec3_t V;
typedef fw_entity_id_t Id;
#define v fw_vec3
#define add fw_add
#define sub fw_sub
#define mul fw_scale
#define dot fw_dot
#define ZERO ((V){0})
#define PI 3.14159265f
#define DT FW_TICK_DT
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
   MAXP = 10,
   ENEMIES = 40,
   PROPS = 44,
   DROPS = 128,
   BULLETS = 256,
   FIELDS = 24,
   SHAPES = 16,
   SOUNDS = 35,
   MOTOR_LAYERS = 5,
   AMBIENCE_BUS = 2,
   GRID = 144
};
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
   ITEMS
};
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
   LOSS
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
   CANCEL = 4096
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
   ACT_EXIT
};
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
   unsigned char type, n, ammo, mag[5], shells;
} Gear;
typedef struct
{
   float yaw, pitch;
   int8_t move, strafe, run, fire, ads, use, toss, slot, role, avatar, waves, buy;
   uint16_t actions;
} Cmd;
typedef struct
{
   V pos;
   float hp, jump, rest, yaw, pitch, stamina, kick, load, charge, throwTime, cool, shield, flash, hitDir, swipe,
       gripTime;
   int16_t kills, shots, hits;
   int8_t bot, in, joined, blocked, tired, ready, role, avatar, sel, hold, seat, aim, action, target, walk;
   Gear gear[5];
} Player;
typedef struct
{
   V pos;
   float yaw, timer, rest, flash;
   int8_t kind, hp, target;
   V waypoint;
} Robot;
typedef struct
{
   V pos;
   float q[4];
} Pose;
typedef struct
{
   V pos, vel;
   unsigned born;
   Gear gear;
   float timer;
   uint8_t armed, owner, thrown;
} Drop;
typedef struct
{
   V pos;
   float time;
   int8_t type, owner;
} Field;
typedef struct
{
   V pos;
   float yaw, speed, vy;
   bool grounded;
   int8_t seats[2];
} Quad;
typedef struct
{
   unsigned run, ticks;
   int phase, wave, waves, count, level, clock, power, balance, upgrades, debug, bots, invulnerable, freeze;
   Quad bike;
   Player player[MAXP];
   Robot enemy[ENEMIES];
   Pose prop[PROPS];
   Drop loot[DROPS];
   Field area[FIELDS];
} Match;
typedef struct
{
   V pos, dir;
   float left;
   int gun, owner;
} Round;
typedef struct
{
   V a, b;
   int kind, sound;
   float time;
} Effect;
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
} Wall;
typedef struct
{
   fw_instance_t art[4300];
   int n, ns, doors, windows;
   int lights[48], nl;
   Wall solid[680];
   int mesh[620];
   V xyz[620];
   float scale[620], angle[620];
   int nm;
} Lodge;
typedef struct
{
   int what, index, part;
   float dist;
   V point;
} Hit;
enum
{
   MISS,
   MAP,
   PROP,
   BOT,
   HUMAN
};
typedef struct
{
   int clients;
   bool defense, test, headless, autoPlay, threaded, solo, host, relay, netStats, coopTest;
   int frames, style;
   const char *connect, *code, *cert, *key, *roots;
   int port, directoryPort;
} Launch;
typedef struct
{
   V last, travel;
   float stride, weight, air;
} Gait;

enum
{
   INPUT_HISTORY = 64,
   REQUESTS = 32,
   LOOT_PAGES = 4,
   SCENE_PAGES = 2 + LOOT_PAGES,
   LOOT_PER_PAGE = DROPS / LOOT_PAGES
};
typedef struct
{
   unsigned run, id;
   bool lobby;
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
typedef struct
{
   Match target;  // Latest authoritative state. Only the guest's display is smoothed.
   Prediction prediction;
   uint64_t seq, lastFrame, input[MAXP];
   Cmd continuous[MAXP];
   unsigned heard[MAXP], arrived, lastRun, requestId;
   Requests requests[MAXP];  // Slot zero is the guest's outgoing queue.
   ScenePage pages[SCENE_PAGES];
   int blend, propBlend, lootBlend[LOOT_PAGES], lastRole, lastAvatar;
   fw_net_path_t path[MAXP];
   unsigned maxQueue, maxGap, rejected, ackSamples, snaps;
   double ackMs;
   float maxCorrection;
} Multiplayer;
typedef struct
{
   fw_game_t *game;
   fw_particle_system_t *dust;
   Gait gait[MAXP + ENEMIES];
   float swayX, swayY, lastYaw, lastPitch, drawTime;
   int shown;

   Launch opts;
   fw_physics_t *world;
   Id pawn[MAXP];
   Furniture furn[PROPS];
   V grip[MAXP];
   Lodge lodge;
   Match m;
   Cmd cmd[MAXP], local;
   Round round[BULLETS];
   Effect fx[160];
   int nextFx;
   unsigned now;
   fw_nav_mesh_t *nav[2];
   Id botId[ENEMIES];
   fw_nav_agent_t *agent[ENEMIES];
   fw_alloc_t *arena;
   fw_entity_registry_t *reg;
   int menu, back, me, tab, focus, hover, palette, oldphase, style, debugCmd;
   bool keys[256], mouse[4], click, enter;
   float x, y, sens, vol, yaw, pitch, time, ads;
   char code[26], notice[128];
   int ttl;
   fw_ui_canvas_t ui;
   const fw_particle_atlas_t *winter;
   const fw_part_t *model[240];
   fw_audio_t *audio;
   const fw_audio_clip_t *sounds[SOUNDS];
   bool headphones;
   fw_audio_playback_t wind, hearth, generator;
   fw_audio_playback_t motor[MOTOR_LAYERS], flames[FIELDS];
   fw_net_t *net;
   fw_peer_t peers[MAXP];
   bool guest, connected;
   Multiplayer mp;
   bool toggle, aiming;
   bool leave;
   int lastSeat;
   float sfx, uiVol, nameSize;
   char prefs[1024];
   int checks, coopSteps;
   unsigned readyRun;
   unsigned testStart;
} App;
static inline bool playing(App *g)
{
   return g->m.phase >= PREP && g->m.phase <= BREAK;
}
static inline Player *self(App *g)
{
   return &g->m.player[g->me];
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
static inline fw_body_t *body(App *g, Id id)
{
   return fw_entity_lookup(g->reg, id).body;
}
static inline int left(App *g)
{
   int n = 0;
   for (int i = 0; i < ENEMIES; i++)
      n += g->m.enemy[i].hp > 0;
   return n;
}
static inline float botHeight(int k)
{
   return ((float[]){1.8f, 1.8f, 1.35f, 2.7f, .64f})[k];
}
#define BUTTON v(4.45f, 1.1f, 1.f)
#define STORE v(5.2f, 1.3f, -1.f)
#define BREAKER v(2.f, 1.5f, -14.5f)
#define GENERATOR v(3, 1, -23)
Gear equip(int type);
int reserve(Player *p, Gear *w);
bool buy(App *g, Player *p, int what);
void build_lodge(App *g, int count);
void reset_world(App *g);
void release_world(App *g);
void sync_props(App *g);
void paths(App *g);
V way(App *g, Robot *r, V target);
Hit cast(App *g, V origin, V dir, float range, int targets, int ignore);
bool clear(App *g, V a, V b);
void start(App *g);
void lobby(App *g);
void simulate(App *g);
void cue(App *g, V a, V b, int kind, int sound);
void effect(App *g, Effect e);
void emit(App *g, Effect e, int except);
bool network(App *g);
void close_net(App *g);
void transmit(App *g);
void receive(App *g);
void go(App *g, int menu);
void message(App *g, const char *msg);
void control(App *g);
void event(fw_game_t *game, const fw_game_event_t *e);
void overlay(fw_game_t *game, const fw_view_t *view, const fw_scene_draw_t *scene, fw_frame_overlay_t *out);
fw_camera_t camera(const fw_game_t *game, float alpha);
void draw(const fw_scene_context_t *ctx, fw_scene_draw_t *scene);
bool media(App *g);
bool open_audio(App *g);
bool spatial_mode(App *g, bool headphones);
void landscape_sound(App *g, V listener);
void sound(App *g);
void viewmodel(App *g, const fw_view_t *view, fw_frame_overlay_t *out);
void test_tick(App *g);
int reload_pocket(Player *p, Gear *w);
void reload_done(Player *p, Gear *w);
bool refill(Player *p, bool one);
bool give(Player *p, Gear w);
void damage_bot(App *g, int i, int dmg, int owner);
void damage_player(App *g, int i, int dmg, V from);
bool drop_item(App *g, Gear gear, V pos, V vel, int owner, bool armed);
void weapons(App *g, int index);
void projectiles(App *g);
void enemies(App *g);
void begin_wave(App *g);
void interact(App *g, int i);
void send_cmd(App *g, Cmd c);
V walk_velocity(Player *p, const Cmd *c);
void client_tick(App *g, Cmd c);
void reconcile(App *g, uint64_t ack, bool snap);
void local_flash(App *g, Player *p);
bool network_checks(void);
void defense_check(App *g);
void coop_check(App *g);
V flight(App *g, Robot *r, V goal);

void visuals_tick(App *g);
void burst_fx(App *g, Effect e);
