#pragma once
#include <fieldwork/entity_index.h>
#include <fieldwork/players.h>
#include <fieldwork/ragdoll.h>

// Fieldwork reflects Simulation from this header. Every reachable field is
// public in match review. Keep input queues, routes, preferences and host
// resources in grenville.h, outside the record.
typedef fw_vec3_t V;
typedef fw_entity_id_t Id;

enum
{
   MAXP = 10,
   ENEMIES = 40,
   PROPS = 44,
   DROPS = 128,
   BULLETS = 256,
   FIELDS = 24,
   CUE_HISTORY = 1024
};
enum { CONTROL_BUTTON, CONTROL_STORE, CONTROL_BREAKER, CONTROL_GENERATOR, CONTROL_EYE, CONTROL_COUNT };
enum
{
   LAMP_HALL = 0,
   LAMP_WING = 3,
   LAMP_PORCH = 7,
   LAMP_DISPENSER = 15,
   LAMP_BUTTON,
   LAMP_SHED,
   LAMP_COUNT
};
enum { ENTITY_FURNITURE = 1, ENTITY_PLAYER, ENTITY_ROBOT, ENTITY_GRID, ENTITY_ATV,
       ENTITY_LOOT, ENTITY_SHOT, ENTITY_AREA, ENTITY_CONTROL, ENTITY_LIMB,
       SIM_KINDS, ENTITY_SURFACE = SIM_KINDS, ENTITY_COLLIDER, ENTITY_SCENERY, ENTITY_MATCH, ENTITY_KINDS };

typedef struct
{
   unsigned char type, n, ammo, mag[5], shells;
} Gear;
typedef struct
{
   float yaw, pitch;
   int8_t move, strafe, run, fire, ads, use, toss, slot, role, avatar, waves, buy;
   uint16_t actions, wallet, revision, purchases;
} Cmd;
typedef struct
{
   V pos;
   float hp, jump, rest, yaw, pitch, stamina, kick, load, charge, throwTime, cool, shield, flash, hitDir, swipe,
       gripTime;
   int8_t gripTarget, throwTarget;
   int16_t kills, shots, hits;
   uint16_t revision, generation;
   uint8_t refused;
   int8_t bot, in, joined, blocked, tired, ready, role, avatar, sel, hold, seat, aim, action, target, walk;
   Gear gear[5];
} Player;
typedef struct
{
   V pos;
   float yaw, timer, rest, flash;
   int8_t kind, hp, target;
   // The host owns steering and recoil. Guests only need the pose and attack clocks.
   V waypoint, goal, recoil, anchor;
   unsigned repath, stalled, progress, retry;
   bool navigating;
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
   uint32_t serial;
} Drop;
typedef struct
{
   V pos;
   float time;
   int8_t type, owner;
   uint32_t serial;
} Field;
typedef struct
{
   V pos;
   float yaw, speed, vy;
   float pitch, roll;
   float slip;
   bool powering;
   bool grounded;
   int8_t seats[2];
   float shove, parking, side;
   float cooldown[ENEMIES];
   bool contact[ENEMIES];
} Quad;
enum { POWER_MAINS, POWER_BREAKER, POWER_GENERATOR, POWER_RESTORED };
typedef struct
{
   unsigned run, ticks, powerTick; // Match tick of the last change in supply.
   int phase, wave, waves, count, level, clock, power, balance, upgrades, debug, bots, invulnerable, freeze;
   uint16_t deposits, purchases;
   uint8_t lastBuyer, lastItem, shotPages;
   uint8_t loadFailure, failedSlot; // Lobby only, retained across lost snapshots.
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
   bool centered;
   uint32_t serial;
} Round;

// Surface effects carry the contact point in a and its normal in b.
enum
{
   FX_NONE, FX_TRACER, FX_SPARK, FX_DAMAGE, FX_BLAST, FX_MUZZLE, FX_LASER, FX_DEPOSIT,
   FX_BULLET,
   FX_FRAG,
   FX_MOLOTOV,
   FX_SMOKE, FX_COUNT
};
typedef struct
{
   V a, b;
   int kind, sound;
   float time;
} Effect;

typedef struct
{
   V last, travel;
   float stride, weight, air, speed, airborne, landing, down, hurt, health;
   int foot;
} Gait;

// Small, seekable presentation records. No solver objects or transient pose pointers.
// The other half of the ring holds the previous generation during the fade.
enum { FALL_LIMIT = 64, FALLS = FALL_LIMIT * 2, FALL_FADE = 4 * FW_TICK_RATE,
       IMPACT_TICKS = 210, FALL_BLASTS = 16, FALL_IMPACTS = FALL_BLASTS + 32 };
enum { FALL_SHOT = 1, FALL_BLAST, FALL_PROP };
typedef struct
{
   unsigned serial, tick, kind;
   V origin, delta;  // Clipped travel this tick. Blasts use just the origin.
   float radius;     // Moving prop half-width.
} FallImpact;
typedef struct
{
   unsigned serial, tick, slot, kind;
   V pos, hit, impulse, travel;
   float yaw, timer, rest, flash, time, stride, weight, air, speed;
} RobotFall;

// Once per level, outside the match group. Store handles only, including
// across quickload and level relocation. Personal settings stay in Lighting.
typedef struct
{
   Id lamps[LAMP_COUNT], sky;
   fw_tag_t tag;
   bool powered;
} PowerGrid;

typedef struct
{
   V previous, offset, velocity, travel;
   float yaw, pitch, kick, load;
   bool feeding;
} WeaponMotion;

typedef struct
{
   float drawTime;
   WeaponMotion weaponMotion;
   struct
   {
      int slot, count;
      float toss, release, swipe;
      bool leftPunch;
   } hands;
   int shown;
} ViewMotion;

// Per-camera motion is recorded alongside the public match and inventory.
typedef struct
{
   ViewMotion view;
   unsigned generation;
   int hits, kills;
   float ads, hitTime, killTime;
} CameraMotion;

typedef struct
{
   Id drops[DROPS], shots[BULLETS], fields[FIELDS];
   uint64_t live[BULLETS / 64];
} SpawnPool;
_Static_assert(BULLETS % 64 == 0, "Whole projectile bitmap words");

typedef struct
{
   Effect effect;
   unsigned tick;
} RecordedCue;

typedef struct
{
   V pos;
   int type;
   unsigned ended;
} FieldTail;

// Ordinary gameplay values reflected for match review. Assets and the
// local solver are rebuilt or bound separately by each owner.
typedef struct
{
   fw_player_roster_t roster;
   uint32_t lastPlayer;
   unsigned teleports;
   PowerGrid grid;
   uint64_t effectTick;
   Gait gait[MAXP + ENEMIES];
   fw_ragdoll_snapshot_t bodies[MAXP];
   unsigned recovery[MAXP];
   RobotFall falls[FALLS];
   unsigned fallSerial;
   FallImpact impacts[FALL_IMPACTS];
   unsigned impactSerial;
   ViewMotion view;
   int seenHits, seenKills;
   unsigned seenRun, seenPurchases, seenDeposits, seenRefused;
   char receipt[96];
   float receiptTime;
   float hitTime, killTime;

   fw_entity_group_id_t group;
   Id pawn[MAXP];
   Id atv, control[CONTROL_COUNT];
   fw_component_type_t type[SIM_KINDS];
   fw_tag_t tag[SIM_KINDS];
   Match m;
   Cmd cmd[MAXP];
   Round round[BULLETS];
   SpawnPool pool;
   uint32_t lastSpawn;
   Effect fx[160];
   int nextFx;
   unsigned now;
   Id botId[ENEMIES];
   int oldphase;
   float yaw, pitch, time, ads;
   RecordedCue cues[CUE_HISTORY];
   unsigned nextCue;
   FieldTail tails[FIELDS];
   CameraMotion cameras[MAXP];
} Simulation;
