#include "poses.h"

// Weapon coordinates are fractions of the converted mesh's length. Positive
// depth goes toward the muzzle, height is measured down from the sight line.
typedef struct
{
   float grip, drop, support, under, mag, well, bore, gripX;
} Stock;
static const Stock stock[ITEMS] = {
    [PISTOL] = {.218, .412, .235, .423, .205, .518, .079, 0},
    [EAGLE] = {.211, .392, .229, .39, .175, .524, .056, .025},
    [NINE] = {.261, .404, .218, .407, .189, .502, .114, 0},
    [SNUB] = {.173, .462, .2, .47, .19, .51, .125, 0},
    [UZI] = {.367, .34, .67, .188, .394, .41, .123, 0},
    [AK] = {.282, .183, .648, .089, .49, .213, .063, -.015},
    [M4] = {.328, .194, .655, .11, .478, .206, .078, -.006},
    [SAW] = {.32, .18, .672, .14, .496, .19, .074, -.01},
    [SNIPER] = {.274, .128, .543, .057, .401, .143, .033, -.018},
    [HUNT] = {.245, .089, .572, .059, .414, .079, .018, -.004},
    [BENELLI] = {.313, .119, .606, .08, .409, .118, .046, -.008},
    [DOUBLE] = {.25, .086, .528, .059, .349, .09, .042, 0},
    [FIELD] = {.237, .094, .542, .06, .394, .098, .016, -.006},
    [AXE] = {.158, .123, .341, .121, .34, .12, .04, 0}};
static float ease(float t)
{
   t = clamp(t, 0, 1);
   return t * t * (3 - 2 * t);
}
static float ramp(float t, float a, float b)
{
   return ease((t - a) / (b - a));
}
static Pose3 uniform(Pose3 p, float s)
{
   p.x = mul(p.x, s);
   p.y = mul(p.y, s);
   p.z = mul(p.z, s);
   return p;
}
static Pose3 frame(V pos, V x, V y, V forward)
{
   return (Pose3){pos, x, y, mul(forward, -1), {0}};
}
static Pose3 bank(Pose3 p, float angle)
{
   V x = p.x, y = p.y;
   p.x = add(mul(x, cosf(angle)), mul(y, sinf(angle)));
   p.y = add(mul(y, cosf(angle)), mul(x, -sinf(angle)));
   return p;
}
static Pose3 tilt(Pose3 p, float angle)
{
   V z = p.z, y = p.y;
   p.z = sub(mul(z, cosf(angle)), mul(y, sinf(angle)));
   p.y = add(mul(y, cosf(angle)), mul(z, sinf(angle)));
   return p;
}
static Pose3 shift(Pose3 p, float x, float y, float z)
{
   p.origin = fw_part_point(p, v(x, y, -z));
   return p;
}
static V socket(Pose3 p, float x, float y, float z)
{
   return shift(p, x, y, z).origin;
}
typedef struct
{
   Pose3 hand[2];
   Pose3 sightBase, rearBase;
} Aim;

typedef struct
{
   float time, lift, reach, rack, exchange, insert, seat;
   bool cycle;
} Reload;

// Keep the weapon, fingers and detachable parts on the same action clock.
// load_sound follows release, seating and the empty-magazine rack.
static Reload reload_pose(const Gear *gear, float t, bool feeding, bool more)
{
   int id = gear->type;
   bool shell = is_shotgun(id);
   float raised = feeding ? 1 : ramp(t, 0, .24f);
   float lower = more ? 0 : ramp(t, .76f, 1);
   float reach = feeding ? 1 : ramp(t, .035f, .205f);
   bool magazine = is_gun(id) && !shell && id != SNUB;
   bool cycle = magazine && !gear->ammo;
   float rack = cycle ? ramp(t, .63f, .76f) * (1 - ramp(t, .86f, .96f)) : 0;
   return (Reload){
       .time = t,
       .cycle = cycle,
       .lift = raised * (1 - lower),
       .reach = reach * (cycle || shell || id == SNUB ? 1 - lower : 1 - ramp(t, .65f, .87f)),
       .rack = rack,
       .exchange = magazine ? ramp(t, .20f, .385f) * (1 - ramp(t, .425f, .59f)) : 0,
       .insert = ramp(t, .34f, .59f) * (1 - ramp(t, .65f, .8f)),
       .seat = ramp(t, .56f, .60f) * (1 - ramp(t, .60f, .71f))};
}

static Aim weapon(Models *m, Pose3 p, int id, float scale, Reload r, float kick, float sweep, float lift)
{
   bool shortGun = is_pistol(id), shell = is_shotgun(id);
   Stock fit = stock[id];
   float length = (id == AXE ? .745f : item[id].length) * scale;
   float reload = r.time, exchange = r.exchange;
   float pull = r.rack * ramp(reload, .76f, .827f);
   // The Eagle locks open on the last shot. The hand only pulls it the
   // remaining distance before release. A tactical reload stays closed.
   if (id == EAGLE && r.cycle)
      pull = .9f + .1f * pull;
   float bolt = fmaxf(kick * kick, pull * (1 - ramp(reload, .84f, .885f)));
   if (id == AXE)
      p = tilt(p, .99 + .39 * lift - sweep * 1.13);
   Pose3 obj = uniform(p, length);
   WeaponParts parts = weapon_parts(id);
   mesh(m, parts.frame, obj);
   // The support hand carries the detached magazine out and back.
   float detached = ease(exchange * 1.6f - .6f);
   float arc = detached * sinf(PI * ramp(reload, .25f, .57f));
   Pose3 mag = shift(
       p,
       -(id == SAW ? .14f : .085f) * arc,
       -(shortGun ? .19f : .265f) * exchange,
       (shortGun ? -.056f : .027f) * exchange - .065f * arc);
   mag = bank(mag, -.17f * detached);
   if (id == AK)
   {
      Pose3 pivot = shift(mag, 0, -.09f * length, .55f * length);
      mag = shift(tilt(pivot, -.35f * ease(exchange * 3)), 0, .09f * length, -.55f * length);
   }
   mesh(m, parts.magazine, uniform(mag, length));
   Pose3 slide = shift(p, 0, 0, -bolt * (id == EAGLE ? .044f : shortGun ? .034 : .065));
   if (id == DOUBLE)
   {
      // Open the barrels about the hinge under the breech.
      Pose3 hinge = shift(p, 0, -.052f * length, .413f * length);
      slide = shift(tilt(hinge, -r.lift * .41), 0, .052f * length, -.413f * length);
   }
   float fetch = 1 - ramp(reload, .2f, .37f) + ramp(reload, .65f, .8f);
   V pocket = sub(add(mul(p.x, -.075f * fetch), mul(p.y, -.135f * fetch)), mul(p.z, shell ? .09f * fetch : 0));
   if (id == SNUB)
   {
      slide = shift(p, -r.lift * .062f, 0, 0);
      if (reload > .22f && reload < .62f)
      {
         for (int chamber = 0; chamber < 6; chamber++)
         {
            float angle = chamber * PI / 3;
            Pose3 brass = shift(slide, .013 * cosf(angle), -.052 + .013 * sinf(angle), .043 + .074 * r.insert);
            brass.origin = add(brass.origin, pocket);
            mesh(m, 90, uniform(tilt(brass, -PI * .5f), .032));
         }
      }
   }
   mesh(m, parts.slide, uniform(slide, length));
   // The sights ride the moving assembly on pistols and the break-action.
   Aim result = {.sightBase = id <= NINE || id == DOUBLE ? slide : p};
   // The Eagle has a fixed barrel and a sliding rear sight.
   result.rearBase = id == EAGLE ? slide : result.sightBase;
   Pose3 rightGrip = shift(p, fit.gripX * length, -fit.drop * length, fit.grip * length);
   Pose3 leftGrip = shift(
       p,
       shortGun ? -.012f : -.007f,
       -fit.under * length + (shortGun ? -.015 : .008),
       fit.support * length + (shortGun ? .012 : 0));
   result.hand[0] = tilt(rightGrip, id == AXE ? -.79f : .135f);
   if (id == AXE)
      leftGrip = tilt(shift(rightGrip, 0, 0, .135 + .028 * lift), -.74);
   float roll = shortGun ? .06 : id == AXE ? .39 : 1.33;
   if (r.reach > 0)
   {
      V well = socket(mag, id == SAW ? -.054f : -.012f, -fit.well * length, fit.mag * length);
      if (id == SNUB)
         well = add(socket(slide, -.01f, -.062f, .032f + .074f * r.insert), pocket);
      if (shell)
      {
         float insert = r.insert;
         well = socket(p, -.009, -fit.well * length - .12 * (1 - insert), fit.mag * length - .055 * (1 - insert));
         if (id == DOUBLE)
            well = socket(slide, 0, -.033 * length, .383 * length - .097 * (1 - insert));
         well = add(well, pocket);
         if (reload > .2f && reload < .64f)
         {
            Pose3 cartridge = tilt(id == DOUBLE ? slide : p, -1.41);
            cartridge.origin = well;
            mesh(m, 91, uniform(cartridge, .064));
         }
      }
      leftGrip.origin = fw_lerp(leftGrip.origin, well, r.reach);
      roll += ((shell ? .69f : .25f) - roll) * r.reach;
      roll -= .17f * detached;
   }
   if (r.rack > 0)
   {
      float handleZ = shortGun ? .255f : id == M4 ? .327f : id == SAW ? .356f : fit.mag;
      V handle = socket(slide, shortGun ? -.012f : -.031f, -.009f, handleZ * length);
      leftGrip.origin = fw_lerp(leftGrip.origin, handle, r.rack);
      roll += (-1.18f - roll) * r.rack;
   }
   result.hand[1] = bank(leftGrip, roll);
   if (!shortGun && id != AXE)
      result.hand[1] = tilt(result.hand[1], -.19f * (1 - r.reach));
   return result;
}
static V wrist(Pose3 palm, int side)
{
   // Roll the support wrist under the fore-end. Its cuff has to stay on
   // the outside of the stock as the fingers turn from the magazine.
   float roll = side < 0 ? clamp(dot(palm.x, up(1)), 0, 1) : 0;
   return socket(palm, side * .009 - .014 * roll, -.027 + .03 * roll, -.082);
}
static float reload_time(const Player *p, int id)
{
   if (p->load <= 0 || (is_shotgun(id) && p->aim))
      return 0;
   float t = id == APPLE ? 2 : item[id].reload;
   return t > 0 ? clamp(1 - p->load / t, 0, 1) : 0;
}

// Mounts are measured from the breech in fractions of the converted gun.
// Height is the clearance above the receiver, in metres. Both references
// live on the same axis. The blade ends exactly at the optical centre.
typedef struct
{
   float rear, front, height;
   bool ring;
} Sight;
static const Sight sights[ITEMS] = {
    [PISTOL] = {.205, .94, .007, false},
    [EAGLE] = {.19, .91, .008, false},
    [NINE] = {.137, .937, .007, false},
    [SNUB] = {.403, .949, .007, false},
    [UZI] = {.128, .787, .013, true},
    [AK] = {.52, .963, .009, false},
    [M4] = {.388, .812, .014, true},
    [SAW] = {.28, .776, .014, true},
    [SNIPER] = {.31, .806, .014, true},
    [HUNT] = {.349, .919, .009, false},
    [BENELLI] = {.379, .94, .014, true},
    [DOUBLE] = {.415, .961, .013, true},
    [FIELD] = {.353, .97, .014, true}};

static float view_scale(int id)
{
   return is_pistol(id) ? 1.02f : .84f;
}

static float gun_length(int id)
{
   return item[id].length * view_scale(id);
}

static Pose3 sight_mount(Pose3 base, int id, bool front)
{
   Sight s = sights[id];
   float depth = gun_length(id) * (front ? s.front : s.rear);
   Pose3 mount = shift(base, 0, s.height, depth);
   // The Uzi aperture is much closer to the eye than a rifle's.
   return id == UZI && !front ? uniform(mount, .64f) : mount;
}

static void irons(Models *m, const Aim *aim, int id)
{
   Pose3 rear = sight_mount(aim->rearBase, id, false);
   Pose3 front = sight_mount(aim->sightBase, id, true);
   mesh(m, sights[id].ring ? REAR_RING : REAR_NOTCH, rear);
   if (!sights[id].ring)
      mesh(m, REAR_PAINT, rear);
   mesh(m, FRONT_BLADE, front);
   mesh(m, FRONT_PAINT, front);
}

// Exact damped spring over a simulation tick (damping ratio 0.6). X/Y are
// angular lag in radians, Z measures recoil in multiples of the gun's travel.
static void spring(WeaponMotion *s, float frequency)
{
   float decay = .6f * frequency, wave = .8f * frequency;
   float damp = expf(-decay * DT);
   float c = damp * cosf(wave * DT), t = damp * sinf(wave * DT) / wave;
   s->previous = s->offset;
   s->offset = add(mul(s->previous, c + decay * t), mul(s->velocity, t));
   s->velocity = sub(mul(s->velocity, c - decay * t), mul(s->previous, frequency * frequency * t));
}

static float weapon_frequency(int id)
{
   return 32 - 14 * handling[id].inertia;
}

static void inertia_tick(App *g, int slot, WeaponMotion *s, bool continuous, float kick)
{
   Player *p = g->sim->m.player + slot;
   float heading = slot == g->input.me ? g->sim->yaw : p->yaw;
   float elevation = slot == g->input.me ? g->sim->pitch : p->pitch;
   int id = held(p)->type;
   if (!continuous || !is_gun(id))
      *s = (WeaponMotion){.yaw = heading, .pitch = elevation};
   if (!is_gun(id))
      return;
   float frequency = weapon_frequency(id);
   Gait gait = g->sim->gait[slot];
   V travel = mul(gait.travel, gait.speed);
   V change = continuous ? sub(travel, s->travel) : ZERO;
   float yaw = remainderf(heading - s->yaw, 2 * PI);
   float pitch = elevation - s->pitch;
   float strafe = dot(change, right(heading)), advance = dot(change, forward(heading));
   s->velocity.x -= clamp(yaw, -.2f, .2f) * 12 + .16f * strafe;
   s->velocity.y -= clamp(pitch, -.2f, .2f) * 10 + .1f * advance;
   if (continuous && gait.landing == .24f)
      s->velocity.y -= 1.25f;
   // A rising edge works for predicted fire and for overlapping automatic shots.
   if (kick > s->kick)
      s->velocity.z += 2 * frequency;
   spring(s, frequency);
   s->travel = travel;
   s->yaw = heading;
   s->pitch = elevation;
   s->kick = kick;
   s->feeding = p->load > 0 && s->load > 0 && (s->feeding || p->load > s->load);
   s->load = p->load;
}

static float draw_duration(int id)
{
   return is_gun(id) ? .19f + .16f * handling[id].inertia : .26f;
}

// Advance presentation only on fixed ticks. Consume an actual stack decrease
// so a rejected throw or a switch to another slot never plays a release.
static void advance_hands(App *g, int slot, ViewMotion *view, bool sameRun)
{
   Player *p = g->sim->m.player + slot;
   Gear w = *held(p);
   bool same = sameRun && p->hp && !p->hold && p->seat != 1 && view->hands.slot == p->sel;
   inertia_tick(g, slot, &view->weaponMotion, same && view->shown == w.type, p->kick);
   bool throwable = view->shown >= FRAG && view->shown <= FIRE;
   bool released = same && view->hands.count > w.n && (!w.type || w.type == view->shown) &&
                   ((throwable && p->cool > 0) || view->hands.toss >= .3f);
   if (!same || view->shown != w.type)
   {
      view->hands.release = 0;
      view->drawTime = draw_duration(w.type);
   }
   if (released)
   {
      view->hands.release = .35f;
      view->drawTime = 0;
   }
   if (p->swipe > view->hands.swipe)
   {
      view->hands.release = 0;
      if (!w.type)
         view->hands.leftPunch = !view->hands.leftPunch;
   }
   view->hands.swipe = p->swipe;
   view->hands.count = w.n;
   view->hands.slot = p->sel;
   view->hands.toss = p->throwTime;
   view->shown = w.type;
   view->hands.release = fmaxf(0, view->hands.release - DT);
   view->drawTime = fmaxf(0, view->drawTime - DT);
}

float advance_ads(const Player *p, float ads)
{
   if (p->aim && p->kick > 0)
      return 1;
   float response = handling[p->gear[p->sel].type].aimRate;
   return ads + (p->aim - ads) * (p->aim ? response : .30f);
}

void hands_tick(App *g, bool sameRun)
{
   Simulation *s = g->sim;
   if (g->guest && g->connected && playing(g))
      guest_actions_tick(g, sameRun);
   advance_hands(g, g->input.me, &s->view, sameRun);
   if (g->guest)
      return;
   for (int i = 0; i < MAXP; ++i)
   {
      const Player *p = s->m.player + i;
      CameraMotion *c = g->sim->cameras + i;
      if (!p->in || !sameRun || c->generation != p->generation)
         *c = (CameraMotion){.generation = p->generation, .hits = p->hits, .kills = p->kills};
      if (!p->in || i == g->input.me)
         continue;
      advance_hands(g, i, &c->view, sameRun);
      c->ads = advance_ads(p, c->ads);
      c->hitTime = p->hits > c->hits ? .14f : fmaxf(0, c->hitTime - DT);
      c->killTime = p->kills > c->kills ? .26f : fmaxf(0, c->killTime - DT);
      c->hits = p->hits;
      c->kills = p->kills;
   }
}

static Pose3 carry(App *g, Pose3 cameraFrame, int id, V motion, float kick, float sweep, Reload reload, float toss)
{
   bool gunHeld = is_gun(id);
   float load = gunHeld ? reload.lift : 0;
   // Once the reticle fades, the physical sights alone mark the aim ray.
   float a = gunHeld ? ramp(g->sim->ads, 0, ADS_ALIGNED) : 0;
   if (gunHeld && kick > 0 && self(g)->aim)
      a = 1;  // The muzzle flash is emitted before the next ADS update.
   Handling h = handling[id];
   float draw = ease(g->sim->view.drawTime / draw_duration(id)) * (1 - a);
   float hip = 1 - a;
   Gait gait = g->sim->gait[g->input.me];
   float step = gait.stride - h.inertia * .54f, move = gait.weight * (1 - gait.air);
   float run = move * ramp(gait.speed, 3, 5.8f);
   float lag = hip * (1 - .68f * load) * (1 - draw);
   float yaw = lag * clamp(motion.x, -.105f, .105f);
   float pitch = lag * clamp(motion.y, -.083f, .083f);
   float recoil = clamp(motion.z, -.21f, 1.24f);
   float breath = .0024f * sinf(g->sim->time * 2.33);
   bool pistol = is_pistol(id);
   float side = (pistol ? .112 : .157) + sinf(step) * move * .011;
   float down = (pistol ? .069 : .091) + .026 * gait.air - breath + .007 * move * cosf(2 * step);
   float depth = pistol ? .282 : .036;
   if (id == AXE)
   {
      depth = .345;
      down = .202;
      side = .159;
   }
   if (!is_weapon(id))
   {
      depth = .34;
      down = .127;
      side = .16;
   }
   float sight = gunHeld ? sights[id].height : 0;
   float thrust = pistol ? .168f : id == AXE ? .118f : .103f;
   float stride = sinf(step - .65f) * move;
   float rise = hip * h.rise * recoil;
   float settle = gunHeld ? sinf(PI * ramp(g->sim->view.drawTime, 0, .36f * draw_duration(id))) * hip : 0;
   float spin = -hip * (pistol ? .113f : .156f) + yaw + .014f * hip * stride;
   float lift = hip * .017f + pitch + rise - draw * .64f - sweep * .19f;
   float roll = -.037f * hip - .28f * sweep - .21f * draw;
   if (gunHeld)
   {
      spin -= load * (pistol ? .64f : .35f);
      lift += load * (pistol ? .42f : .31f) + .048f * settle - lag * run * .052f;
      roll += .53f * yaw - .24f * rise + hip * (.026f * stride - .085f * run);
      roll -= load * (id == SNUB ? .32f : is_shotgun(id) ? .94f : .66f);
      // Present the loading port toward the eye, then let the wrists absorb
      // the impact when a magazine or shell seats.
      float unload = reload.exchange;
      float pull = reload.rack * ramp(reload.time, .76f, .84f);
      // Keep the port exposed across consecutive shells. The stock dips
      // under the feeding hand, then rocks back when the thumb lets go.
      float feed = is_shotgun(id) ? reload.insert : 0;
      down += .014f * unload - .012f * reload.seat;
      lift += .047f * reload.seat - .085f * unload + .068f * pull - .04f * feed;
      roll += .044f * reload.seat + .17f * unload + .43f * reload.rack - .085f * feed;
      spin += .092f * unload + .16f * reload.rack;
      depth -= .02f * pull;
   }
   // Pivot around the firing hand. A long barrel travels further than the
   // wrist when the player turns, stops or absorbs a shot.
   float pivot = gunHeld ? stock[id].grip * gun_length(id) : 0;
   Pose3 gun = shift(
       cameraFrame,
       hip * (side - .15f * pivot) + .17f * yaw - .093f * sweep + (pistol ? .048f : .024f) * load,
       -hip * down - a * sight - .18f * draw + .15f * pitch + .012f * recoil * hip + .024f * load,
       depth + pivot + .075f * a + sweep * thrust - recoil * h.back + load * (pistol ? .035f : .059f));
   V x = gun.x;
   gun.x = add(mul(x, cosf(spin)), mul(gun.z, sinf(spin)));
   gun.z = sub(mul(gun.z, cosf(spin)), mul(x, sinf(spin)));
   gun = shift(bank(tilt(gun, lift), roll), 0, 0, -pivot);
   if (is_weapon(id) && toss > 0)
   {
      float wind = hip * ramp(toss, 0, .4f);
      gun = bank(shift(gun, .035f * wind, .03f * wind, -.04f * wind), -.35f * wind);
   }
   return gun;
}
// Reconstruct the animated barrel only for local presentation. The host's
// ray and all replicated effects retain their authoritative origin.
V display_muzzle(App *g, V origin)
{
   Player *p = self(g);
   int id = held(p)->type;
   if (!is_gun(id) || !p->hp || len(sub(origin, add(eye(p), mul(look(p), .42)))) > .23f)
      return origin;
   V d = p->aim ? look(p) : fw_camera_forward((fw_camera_t){.yaw = g->sim->yaw, .pitch = g->sim->pitch});
   V x = right(p->aim ? p->yaw : g->sim->yaw);
   // A local flash precedes hands_tick. Preview that tick on a copy so the
   // flash and the gun receive the same impulse exactly once.
   WeaponMotion motion = g->sim->view.weaponMotion;
   if (!g->recordedMotion)
      inertia_tick(g, g->input.me, &motion, g->sim->view.shown == id && g->sim->view.hands.slot == p->sel, .15f);
   Pose3 gun = carry(g, frame(eye(p), x, cross(x, d), d), id, motion.offset, 1, 0, (Reload){0}, 0);
   float length = gun_length(id);
   return socket(gun, 0, -stock[id].bore * length, length + .025f);
}
static void handheld(Models *m, int id, Pose3 hold)
{
   V size = id == FIRE ? v(.1, .294, .1) : v(.119, .144, .119);
   Pose3 obj = shift(hold, 0, .047, .023);
   if (id == CORE)
      mesh(m, 92, obj);
   else
   {
      obj.x = mul(obj.x, size.x);
      obj.y = mul(obj.y, size.y);
      obj.z = mul(obj.z, size.z);
      mesh(m, id == FIRE ? 49 : id == APPLE ? 32 : id == SMOKE ? 34 : 33, obj);
   }
}
static fw_ik_target_t grasp(Pose3 palm, int sign, V pole)
{
   Pose3 hand = {.origin = wrist(palm, sign), .x = mul(palm.z, -sign), .y = mul(palm.x, sign), .z = mul(palm.y, -1)};
   return fw_ik_hand_target(hand, ZERO, pole);
}

// Curl the support fingers across the fore-end. Rotate the wrist back to
// a vertical grip as it leaves the gun to fetch a magazine or a shell.
static fw_ik_target_t support_grip(fw_ik_target_t loading, Pose3 gun, int id, Reload r, float sweep)
{
   float reach = fmaxf(r.reach, r.rack);
   float length = gun_length(id);
   // Slide back along the fore-end to brace a quick melee strike.
   float brace = fminf(.155f, (stock[id].support - stock[id].mag) * length) * sweep;
   Pose3 hand = shift(gun, -.071f, -stock[id].under * length - .024f, stock[id].support * length - .027f - brace);
   hand.x = mul(hand.x, -1);
   hand.y = mul(hand.y, -1);
   fw_ik_target_t hold = fw_ik_hand_target(hand, ZERO, loading.pole);
   hold.position = fw_lerp(hold.position, loading.position, reach);
   // Clear the receiver on the way to the magazine and again before
   // catching the bolt. The palm stays locked at each contact.
   float arc = 4 * (reach * (1 - reach) + r.rack * (1 - r.rack));
   hold.position = sub(hold.position, mul(gun.x, .078f * arc));
   float dotProduct = 0;
   for (int i = 0; i < 4; i++)
      dotProduct += hold.orientation[i] * loading.orientation[i];
   float norm = 0;
   for (int i = 0; i < 4; i++)
   {
      float q = (1 - reach) * hold.orientation[i] + reach * (dotProduct < 0 ? -1 : 1) * loading.orientation[i];
      hold.orientation[i] = q;
      norm += q * q;
   }
   for (int i = 0; i < 4; i++)
      hold.orientation[i] /= sqrtf(norm);
   return hold;
}

static Aim free_hands(Models *m, Pose3 cameraFrame, Pose3 gun, int id, float progress, float sweep, float release, float toss)
{
   const App *g = m->g;
   float draw = ease(g->sim->view.drawTime / .26f);
   Aim targets = {0};
   for (int i = 0; i < 2; i++)
   {
      float punch = (g->sim->view.hands.leftPunch == i) ? sweep : 0;
      int sign = i ? -1 : 1;
      Pose3 fist = shift(
          cameraFrame, sign * (.151f - .103f * punch), -.134f + .077f * punch - .155f * draw, .339f + .274f * punch);
      targets.hand[i] = bank(tilt(fist, .25f - .21f * punch), sign * (.32f + .96f * punch));
   }
   if (release > 0)
   {
      // Follow through with an open hand. The world pickup owns the item now.
      float reach = ramp(1 - release, 0, .23f) * ramp(release, 0, .77f);
      targets.hand[0] = bank(
          tilt(
              shift(cameraFrame, .15f - .126f * reach, -.134f + .207f * reach, .34f + .245f * reach),
              .31f - .64f * reach),
          .98f * reach);
      return targets;
   }
   if (!id)
      return targets;
   float wind = ramp(toss, 0, .4f);
   Pose3 held = bank(tilt(shift(gun, .023f * wind, .044f * wind, -.071f * wind), .34f * wind), -.52f * wind);
   if (id == APPLE)
   {
      // Lift, pause for two bites, then lower the hand before the heal.
      float lift = ramp(progress, .02f, .24f) * (1 - ramp(progress, .77f, .99f));
      float bite = sinf(4 * PI * progress) * lift;
      held = tilt(shift(held, -.126f * lift, .025f * lift, -.161f * lift - .024f * bite), .32f * lift + .08f * bite);
   }
   else if (id == FIRE)
      held = shift(tilt(held, -.18f), .01f, -.024f, 0);
   targets.hand[0] = held;
   if (id == CORE)
      targets.hand[1] = bank(shift(held, -.093f, -.012f, .01f), .96f);
   else
      targets.hand[1] = shift(targets.hand[1], -.025f, -.123f, 0);
   handheld(m, id, held);
   return targets;
}

void viewmodel(App *g, const fw_view_t *view, float alpha, fw_frame_overlay_t *out)
{
   Player posePlayer = display_player(g, g->input.me, alpha);
   Player *p = &posePlayer;
   int id = held(p)->type;
   if (!p->hp || p->hold || p->seat == 1)
      return;
   fw_alloc_t *f = g->game->frame;
   Models m = {.g = g, .owner = g->sim->pawn[g->input.me], .capacity = 32, .frame = f, .poses = fw_alloc_push_struct_array(f, Pose3, 32)};
   fw_view_t *overlay = fw_alloc_push_struct(f, fw_view_t);
   *overlay = *view;
   overlay->near_clip = .015f;
   out->first_person = overlay;

   float kick = is_gun(id) ? clamp(p->kick / .15f, 0, 1) : 0;
   float swing = p->swipe > 0 ? clamp(1 - p->swipe / .32f, 0, 1) : 0;
   float sweep = sinf(PI * swing);
   float progress = reload_time(p, id), lift = clamp(p->charge / .7, 0, 1);
   bool shell = is_shotgun(id) && p->load > 0 && !p->aim;
   bool more = shell && held(p)->ammo + 1 < item[id].cap && held(p)->shells > 1;
   Reload reload = reload_pose(held(p), progress, shell && g->sim->view.weaponMotion.feeding, more);
   float release = clamp(g->sim->view.hands.release / .35f, 0, 1);
   bool pistol = is_pistol(id);
   Pose3 cameraFrame = frame(view->camera.eye, view->right, view->up, view->forward);
   WeaponMotion *s = &g->sim->view.weaponMotion;
   V motion = fw_lerp(s->previous, s->offset, alpha);
   if (kick == 1)
      motion = s->offset;
   if (g->reviewLevel && !g->recordedMotion && kick > 0)
   {
      // Older matches store the kick timer, not the hand spring. Sample the
      // same impulse as display_muzzle, even on a seek into the recoil.
      WeaponMotion shot = {0};
      inertia_tick(g, g->input.me, &shot, false, p->kick);
      int age = (int)roundf((.15f - p->kick) * FW_TICK_RATE);
      for (int i = 0; i < age; ++i)
         spring(&shot, weapon_frequency(id));
      motion = shot.offset;
   }
   Pose3 gun = carry(g, cameraFrame, id, motion, kick, sweep, reload, p->throwTime);
   Aim targets;
   if (is_weapon(id) && !release)
   {
      if (id == AXE)
      {
         // Keep the raised pose on release. The longer cooldown of a
         // charged chop distinguishes it from a quick cross-body swing.
         bool heavy = p->swipe > 0 && p->cool - p->swipe > .7f;
         if (heavy)
            lift = 1 - ramp(swing, 0, .47f);
         float across = heavy ? .098f : .21f;
         gun = bank(
             shift(gun, .045f * lift - across * sweep, .043f * lift + .053f * sweep, -.02f * lift),
             -.26f * lift + (heavy ? .28f : .72f) * sweep);
      }
      targets = weapon(&m, gun, id, view_scale(id), reload, kick, sweep, lift);
      if (id != AXE)
         irons(&m, &targets, id);
      float age = (1 - kick) * .15;
      if (kick > 0 && id != DOUBLE && id != SNUB)
      {
         Pose3 eject = bank(tilt(gun, age * 30), age * 42);
         eject.origin = socket(gun, .043 + age * 2.6, age * 1.45 - age * age * 6 - .035, pistol ? .115 : .336);
         mesh(&m, is_shotgun(id) ? 91 : 90, uniform(eject, is_shotgun(id) ? .06 : .038));
      }
   }
   else
      targets = free_hands(&m, cameraFrame, gun, id, progress, sweep, release, p->throwTime);

   HandPose pose = {
       .item = release ? EMPTY : id,
       .kick = kick,
       .reload = progress,
       .swing = swing,
       .release = release,
       .lift = reload.lift,
       .reach = reload.reach,
       .rack = reload.rack,
       .cycle = reload.cycle,
       .draw = ease(g->sim->view.drawTime / draw_duration(id)) * (1 - g->sim->ads)};
   for (int i = 0; i < 2; i++)
   {
      int sign = i ? -1 : 1;
      Pose3 palm = targets.hand[i];
      // Wrap around the grip, leaving the trigger finger on the outside.
      palm = shift(palm, .018f * sign, id >= UZI && id <= FIELD ? .003f : .017f, .015f);
      if (!i && is_gun(id) && !release)
      {
         bool stockGrip = id == HUNT || id == FIELD || id == DOUBLE;
         palm = shift(palm, 0, stockGrip ? .038f : pistol ? .015f : .023f, 0);
      }
      pose.wrists[i] = grasp(palm, sign, socket(cameraFrame, .43f * sign, -.48f, .075f));
   }
   if (id >= UZI && id <= FIELD && !release)
      pose.wrists[1] = support_grip(pose.wrists[1], targets.sightBase, id, reload, sweep);
   skin_arms(g, overlay, &pose, out);
   out->parts = grouped(&m);
   for (unsigned i = 0; i < out->parts.count; i++)
   {
      const fw_part_t *part = m.batch[i].part;
      bool paint = part == g->model[FRONT_PAINT] || part == g->model[REAR_PAINT];
      m.batch[i].tint = paint ? v(5, 5, 5) : id == EAGLE ? v(1, 1, 1) : v(1.57, 1.51, 1.43);
   }
}
// The weapon owns both hand targets, including the moving magazine. The
// character rig owns limb lengths, skinning and the final world-space sockets.
static Character prepare_character(Models *equipment, Character actor, V feet, float yaw, float height)
{
   const Player *p = actor.player;
   const Robot *r = actor.robot;
   float scale = height / 1.8f, t = actor.animation.time;
   float stride = actor.gait.stride, w = actor.gait.weight * (1 - actor.gait.air);
   float dip = .026 * w * cosf(2 * stride) - .033 * actor.gait.air + .006 * sinf(t * 2.6 + actor.index);
   bool fallen = p && !p->hp, seated = p && p->seat;
   Pose3 base = uniform(frame(feet, right(yaw), up(1), forward(yaw)), scale);
   Pose3 torso = shift(base, .026 * w * sinf(stride), dip - (seated ? .22 : 0), 0);
   float brace = r ? ease(windup(r)) : 0, slam = 0;
   if (r && r->kind == HEAVY)
   {
      // Plant the feet, raise both fists and commit to one forward swing.
      float swing = r->timer > 0 ? ramp(windup(r), .81f, 1) : 0;
      slam = r->rest > 0 ? ramp(r->rest, 1.02f, 1.36f) : swing;
      brace *= 1 - swing;
      torso = shift(torso, 0, -.08f * brace - .13f * slam, .095f * slam);
   }
   if (r && r->kind == BOMB && r->timer > 0)
      torso = shift(torso, .018f * brace * sinf(t * 68), -.15f * brace, 0);
   float hit = r ? clamp(r->flash / .12f, 0, 1) : 0;
   if (hit > 0)
      torso = shift(bank(torso, .06f * hit), 0, 0, -.086f * hit);
   float pitch = p ? p->pitch : .29f * hit;
   int id = p ? p->gear[p->sel].type : 0;
   bool armed = p && is_weapon(id) && !fallen && p->seat != 1 && !p->hold;
   actor.animation.position = feet;
   actor.animation.scale = scale;
   actor.animation.yaw = -yaw;
   actor.armed = armed;
   actor.hipOffset = r ? mul(sub(torso.origin, feet), 1 / scale) : up(seated ? -.22f : 0);
   Aim aim = {0};
   if (armed)
   {
      actor.reload = reload_time(p, id);
      float k = p->kick / .15, sw = sinf(p->swipe * PI / .32), load = actor.reload;
      Pose3 grip =
          tilt(shift(torso, .155, 1.30 + .14 * p->aim, .308 + .116 * sw), pitch * .68 + handling[id].rise * k * k);
      float gunLength = .91f * (id == AXE ? .745f : item[id].length);
      Pose3 gun = shift(grip, 0, stock[id].drop * gunLength, -stock[id].grip * gunLength);
      const Gear *gear = &p->gear[p->sel];
      bool shell = is_shotgun(id) && p->load > 0 && !p->aim;
      bool more = shell && gear->ammo + 1 < item[id].cap && gear->shells > 1;
      bool feeding = shell && equipment && equipment->g->guest && equipment->g->mp.actions[actor.index].feeding;
      Reload reload = reload_pose(gear, load, feeding, more);
      int first = equipment ? equipment->n : 0;
      aim = weapon(equipment, bank(gun, -.46 * reload.lift), id, .91, reload, k, sw, clamp(p->charge / .7, 0, 1));
      actor.weaponParts = equipment ? equipment->n - first : 0;
      if (actor.weaponParts)
         actor.weapon = equipment->poses + first;
   }
   for (int j = 0; j < 2; j++)
   {
      int sign = j ? -1 : 1;
      float arc = stride + (j ? PI : 0);
      if (seated)
         actor.goals[2 + j] = (fw_ik_target_t){
             .position = socket(base, sign * .13f, .1f, .36f),
             .pole = socket(base, sign * .16f, .49f, .48f),
             .weight = 1};
      Pose3 palm;
      if (r)
      {
         float lift = 0, reach = 0, spread = 0;
         if (r->kind == HEAVY)
         {
            lift = .81f * brace + .055f * slam;
            reach = .34f * slam;
            spread = .11f * brace;
         }
         else if (r->kind == BOMB)
         {
            spread = -.14f * brace;
            lift = .24f * brace;
         }
         else if (r->kind == WALK && !j)
         {
            float punch = ramp(r->rest, .42f, .65f);
            lift = .28f * punch;
            reach = .31f * punch;
         }
         else if (r->kind == LASER)
            lift = .24f * brace;
         palm = tilt(shift(torso, sign * (.298f + spread), 1.02f + lift, .27f + reach + .16f * w * sinf(arc)), -1.11f);
      }
      else if (p && p->hold && !fallen)
         palm = tilt(shift(torso, sign * .22, 1.24, .57), -1.11f);
      else if (armed)
         palm = aim.hand[j];
      else if (!j && p && id && !is_weapon(id) && !fallen && p->seat != 1)
      {
         float eat = id == APPLE ? sinf(PI * reload_time(p, id)) : 0;
         palm = shift(torso, .192 - .116 * eat, 1.13 + .39 * eat, .34 - .193 * eat);
         handheld(equipment, id, palm);
      }
      else
         continue;  // Free hands follow the clip.
      V pole = socket(torso, sign * .39f, .95f, -.12f);
      actor.goals[j] = grasp(palm, sign, pole);
   }
   return actor;
}

// The authority needs the same hand targets without submitting any meshes.
Character survivor_character(const Level *level, Models *equipment, int index, V feet, float yaw, float height,
                             const Player *p, int avatar)
{
   Character c = {.index = index, .player = p, .animation = {.binding = avatar, .time = level->sim.time, .loop = true}};
   if (p)
   {
      c.gait = level->sim.gait[index];
      if (p->hp && !p->seat)
         c.lift = (1 - ground_speed(level, p->pos)) * .5f;
   }
   return prepare_character(equipment, c, feet, yaw, height);
}

void survivor(Models *m, int index, V feet, float yaw, float height, const Player *p, int avatar)
{
   Character c = survivor_character(m->g->level, m, index, feet, yaw, height, p, avatar);
   skin_character(m, &c, NULL);
}

Character robot_character(int index, const Robot *r, Gait gait, float time)
{
   float h = botHeight(r->kind);
   Character c = {.index = index, .robot = r, .gait = gait, .animation = {.binding = AVATARS, .time = time, .loop = true}};
   return prepare_character(NULL, c, sub(r->pos, up(h * .5f)), r->yaw, h);
}

RobotPose automaton(Models *m, int index, const Robot *r)
{
   const Simulation *s = m->g->sim;
   Character c = robot_character(index, r, s->gait[index], s->time);
   RobotPose mounts = {0};
   skin_character(m, &c, &mounts);
   return mounts;
}

// The airframe and both rotors share a pivot. Only the pose tumbles. The
// server moves the collision body along the opposite of the shot vector.
V drone_pose(Models *m, const Robot *r)
{
   float age = 1.5f - r->rest;
   float tumble = 2 * PI * ramp(age, 0, .91f);
   float settle = ramp(age, .66f, .94f) * (1 - ramp(age, .97f, 1.5f));
   float pitch = tumble + .29f * settle * sinf((age - .89f) * 17);
   if (r->timer > 0)
   {
      V d = sub(display_player(m->g, r->target, m->alpha).pos, r->pos);
      pitch = atan2f(d.y, len(flat(d))) * ramp(windup(r), 0, .32f);
   }
   Pose3 base = frame(r->pos, right(r->yaw), up(1), forward(r->yaw));
   base = bank(tilt(base, pitch), .17f * settle * sinf(age * 19) + r->flash * 1.2f);
   Pose3 hull = base;
   hull.x = mul(hull.x, .64f);
   hull.y = mul(hull.y, .39f);
   hull.z = mul(hull.z, .66f);
   mesh(m, 80, hull);
   mesh(m, 83, uniform(shift(base, 0, -.03f, .31f), .31f));
   for (int sign = -1; sign <= 1; sign += 2)
   {
      Pose3 hub = shift(base, .58f * sign, 0, 0), housing = hub;
      housing.x = mul(hub.x, .59f);
      housing.y = mul(hub.y, .21f);
      housing.z = mul(hub.z, .59f);
      mesh(m, 81, housing);
      // Integrate a slow rotor through the tumble, accelerating back up
      // to cruising speed over the final half second of recovery.
      float spin = 31 * m->g->sim->time;
      if (r->rest > 0)
      {
         float coast = fminf(.5f, r->rest);
         spin += 25 * (r->rest - coast + coast * coast);
      }
      spin *= sign;
      Pose3 blades = hub;
      blades.x = mul(add(mul(hub.x, cosf(spin)), mul(hub.z, sinf(spin))), .49f);
      blades.z = mul(sub(mul(hub.z, cosf(spin)), mul(hub.x, sinf(spin))), .49f);
      blades.y = mul(hub.y, .13f);
      mesh(m, 82, blades);
   }
   return socket(base, 0, .075f, .332f);
}

// Verify the actual mount transforms against the shot pattern, independently
// of the GPU. Include a moving, recoiling and mid-draw weapon at the ADS gate.
bool check_sights(fw_alloc_t *scratch)
{
   App *g = test_app(scratch);
   if (!g)
      return false;
   bool ok = true;
   float worst = 0;
   Models models = {.g = g};  // No render assets needed to compute the transforms.
   g->sim->gait[0] = (Gait){.air = .8f, .stride = 1.3f, .weight = 1};
   g->sim->view.drawTime = .17f;
   int count = 0;
   for (int id = PISTOL; id < ITEMS; id++)
   {
      if (!is_gun(id))
         continue;
      count++;
      Player *p = self(g);
      p->gear[0] = equip(id);
      p->aim = 1;
      for (int i = 0; i < 15; i++)
      {
         bool raising = i >= 12;
         g->sim->ads = raising ? .13f : (i % 2) ? ADS_ALIGNED : 1;
         p->yaw = .57f * i;
         p->pitch = -1.51f + 3.02f * i / 14;
         float kick = raising ? 1 : (i % 3) * .5f;
         fw_camera_t cam = {.eye = {18, 1.67f, -13}, .yaw = p->yaw, .pitch = p->pitch, .vertical_fov = view_fov(g)};
         float w = (i % 3 == 0) ? 1280 : (i % 3 == 1) ? 1920 : 2560;
         fw_view_t view = fw_view_prepare(cam, (fw_viewport_t){w, 1080, w / 1080});
         Pose3 basis = frame(cam.eye, view.right, view.up, view.forward);
         Pose3 gun = carry(g, basis, id, v(-.105f, .083f, kick ? 1.24f : -.21f), kick, 0, (Reload){0}, 0);
         Aim aim = weapon(&models, gun, id, view_scale(id), (Reload){0}, kick, 0, 0);
         for (int j = 0; j < 2; j++)
         {
            V point = sight_mount(j ? aim.sightBase : aim.rearBase, id, j).origin;
            V pixel;
            if (!fw_view_project(&view, point, &pixel))
               ok = false;
            else
               worst = fmaxf(worst, hypotf(pixel.x - w * .5f, pixel.y - 540));
         }
         V pattern = ZERO, d = look(p);
         for (int j = 0; j < item[id].pellets; j++)
         {
            V ray = aimed_shot(d, id, j, 91u * i);
            if (!j && len(sub(ray, view.forward)) > 1e-5f)
               ok = false;
            pattern = add(pattern, ray);
         }
         if (len(sub(unit(pattern), view.forward)) > 1e-5f)
            ok = false;
      }
   }
   printf("%d ADS sight lines, worst offset %.4f px at 1080p\n", count, worst);
   return ok && worst < .05f;
}
