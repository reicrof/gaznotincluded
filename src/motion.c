#include "poses.h"

// Weapon coordinates are fractions of the converted mesh's length. Positive
// depth goes toward the muzzle, height is measured down from the sight line.
typedef struct
{
   float grip, drop, support, under, mag, well, bore;
} Stock;
static const Stock stock[AXE + 1] = {
    [PISTOL] = {.218, .412, .235, .423, .205, .518, .079},
    [NINE] = {.197, .404, .218, .407, .189, .502, .114},
    [SNUB] = {.173, .462, .2, .47, .19, .51, .125},
    [UZI] = {.383, .34, .67, .188, .394, .41, .123},
    [AK] = {.308, .188, .648, .089, .49, .213, .063},
    [M4] = {.32, .194, .655, .11, .478, .206, .078},
    [SAW] = {.32, .18, .672, .14, .496, .19, .074},
    [SNIPER] = {.215, .128, .543, .057, .401, .143, .033},
    [HUNT] = {.255, .1, .572, .059, .414, .079, .018},
    [BENELLI] = {.286, .119, .606, .08, .409, .118, .046},
    [DOUBLE] = {.255, .095, .528, .059, .349, .09, .042},
    [FIELD] = {.26, .116, .542, .06, .394, .098, .016},
    [AXE] = {.158, .123, .341, .121, .34, .12, .04}};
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
static void joint(Models *m, V p, float r)
{
   mesh(m, 89, uniform(frame(p, v(1, 0, 0), up(1), v(0, 0, -1)), r));
}
typedef struct
{
   Pose3 hand[2];
   float squeeze;
   bool supportPistol;
} Aim;
static Aim weapon(Models *m, Pose3 p, int id, float scale, float reload, float kick, float sweep, float lift)
{
   bool shortGun = id <= SNUB, shell = id >= BENELLI && id <= FIELD;
   Stock fit = stock[id];
   float length = (id == AXE ? .745f : item[id].length) * scale;
   float rotate = sin(PI * reload);
   float exchange = ramp(reload, .21, .44) * (1 - ramp(reload, .51, .74));
   float reach = ramp(reload, .05, .23) * (1 - ramp(reload, .76, .98));
   float bolt = kick * kick + sin(PI * ramp(reload, .73, .94));
   if (id == AXE)
      p = tilt(p, .99 + .39 * lift - sweep * 1.13);
   Pose3 obj = uniform(p, length);
   mesh(m, id, obj);
   // The support hand carries the detached magazine out and back.
   Pose3 mag =
       shift(p, (id == SAW ? -.12f : -.042f) * exchange, -(shortGun ? .164f : .245f) * exchange, -.063 * exchange);
   if (id == AK)
      mag = tilt(mag, -.24f * exchange);
   mesh(m, id + 50, uniform(mag, length));
   Pose3 slide = shift(p, 0, 0, -bolt * (shortGun ? .034 : .065));
   if (id == DOUBLE)
   {
      // Open the barrels about the hinge under the breech.
      Pose3 hinge = shift(p, 0, -.052f * length, .413f * length);
      slide = shift(tilt(hinge, -rotate * .41), 0, .052f * length, -.413f * length);
   }
   if (id == SNUB)
   {
      slide = shift(p, -rotate * .047, 0, 0);
      if (reload > .16f && reload < .65f)
      {
         float insert = ramp(reload, .16f, .63f);
         for (int chamber = 0; chamber < 6; chamber++)
         {
            float angle = chamber * PI / 3;
            Pose3 brass = shift(slide, .013 * cosf(angle), -.052 + .013 * sinf(angle), .043 + .074 * insert);
            mesh(m, 90, uniform(tilt(brass, -PI * .5f), .032));
         }
      }
   }
   mesh(m, id + 66, uniform(slide, length));
   Aim out = {.squeeze = kick, .supportPistol = shortGun};
   Pose3 rightGrip = shift(p, 0, -fit.drop * length, fit.grip * length);
   Pose3 leftGrip = shift(
       p,
       shortGun ? -.012f : -.007f,
       -fit.under * length + (shortGun ? -.015 : .008),
       fit.support * length + (shortGun ? .012 : 0));
   out.hand[0] = tilt(rightGrip, id == AXE ? -.79f : .135f);
   if (id == AXE)
      leftGrip = tilt(shift(rightGrip, 0, 0, .135 + .028 * lift), -.74);
   float roll = shortGun ? .06 : id == AXE ? .39 : 1.33;
   if (reach > 0)
   {
      V well = socket(mag, -.012, -fit.well * length, fit.mag * length);
      if (id == SNUB)
         well = socket(slide, -.006, -.062, .026 + .066 * ramp(reload, .16, .63));
      if (shell)
      {
         float insert = ramp(reload, .13, .63);
         well = socket(p, -.009, -fit.well * length - .12 * (1 - insert), fit.mag * length - .055 * (1 - insert));
         if (id == DOUBLE)
            well = socket(slide, 0, -.033 * length, .383 * length - .097 * (1 - insert));
         if (reload > .13 && reload < .67)
         {
            Pose3 cartridge = tilt(id == DOUBLE ? slide : p, -1.41);
            cartridge.origin = well;
            mesh(m, 91, uniform(cartridge, .064));
         }
      }
      leftGrip.origin = fw_lerp(leftGrip.origin, well, reach);
      roll += ((shell ? .69 : .25) - roll) * reach;
   }
   if (!shell && id != SNUB && id != AXE && reload > .62f)
   {
      float pull = ramp(reload, .62f, .74f) * (1 - ramp(reload, .89f, 1));
      V handle = socket(slide, shortGun ? -.012f : -.031f, .016f, (shortGun ? .24f : fit.mag) * length);
      leftGrip.origin = fw_lerp(leftGrip.origin, handle, pull);
      roll += (.48f - roll) * pull;
   }
   out.hand[1] = bank(leftGrip, roll);
   if (!shortGun && id != AXE)
      out.hand[1] = tilt(out.hand[1], -.19f * (1 - reach));
   return out;
}
static void glove(Models *m, Pose3 p, int side, Aim aim)
{
   if (side < 0)
      mesh(m, aim.supportPistol ? 93 : 85, p);
   else
   {
      mesh(m, 84, p);
      mesh(m, 86, shift(p, 0, 0, -aim.squeeze * .008));
   }
}
static V wrist(Pose3 palm, int side)
{
   // Roll the support wrist under the fore-end. Its cuff has to stay on
   // the outside of the stock as the fingers turn from the magazine.
   float roll = side < 0 ? clamp(dot(palm.x, up(1)), 0, 1) : 0;
   return socket(palm, side * .009 - .014 * roll, -.027 + .03 * roll, -.082);
}
static void sleeve(Models *m, V elbow, V end, V side)
{
   V y = sub(end, elbow), z = unit(cross(side, y)), x = unit(cross(y, z));
   mesh(m, 88, (Pose3){elbow, mul(x, .87), y, mul(z, .87), {0}});
}
static float reload_time(const Player *p, int id)
{
   if (p->load <= 0)
      return 0;
   float t = id == APPLE ? 2 : item[id].reload;
   return t > 0 ? clamp(1 - p->load / t, 0, 1) : 0;
}
static Pose3 carry(App *g, Pose3 cameraFrame, int id, float kick, float sweep, float load)
{
   float a = ease(g->ads);
   Handling h = handling[id];
   float draw = ease(g->drawTime / .26);
   float hip = 1 - a;
   Gait gait = g->gait[g->me];
   float step = gait.stride, move = gait.weight;
   float breath = .0024f * sinf(g->time * 2.33);
   bool pistol = id <= SNUB;
   float side = (pistol ? .112 : .157) + sinf(step) * move * .011 + g->swayX;
   float down = (pistol ? .069 : .091) + .026 * gait.air - breath + .007 * move * cosf(2 * step) - g->swayY;
   float depth = pistol ? .282 : .036;
   if (id == AXE)
   {
      depth = .219;
      down = .125;
      side = .194;
   }
   if (!id || id > AXE)
   {
      depth = .34;
      down = .127;
      side = .16;
   }
   float sight = id == SNIPER ? .018f : .0075f;
   V x = cameraFrame.x, y = cameraFrame.y, d = mul(cameraFrame.z, -1);
   Pose3 gun = shift(
       cameraFrame,
       hip * side - .093 * sweep + .049 * load,
       -hip * down - a * sight - .18 * draw + .012 * kick + .025 * load,
       depth + (.075 * a) + sweep * .168 - kick * h.back);
   V aim = unit(sub(d, mul(x, hip * (pistol ? .113 : .156) + load * .32f)));
   gun = frame(gun.origin, unit(cross(aim, y)), y, aim);
   gun = bank(
       tilt(gun, hip * .017 + h.rise * kick * kick * (1 - .4 * a) + .294 * load - draw * .64 - sweep * .19),
       -.54 * load - .037 * hip - .28 * sweep - .21 * draw);
   return gun;
}
// Reconstruct the animated barrel only for local presentation. The host's
// ray and all replicated effects retain their authoritative origin.
V display_muzzle(App *g, V origin)
{
   Player *p = self(g);
   int id = held(p)->type;
   if (!id || id > FIELD || !p->hp || len(sub(origin, add(eye(p), mul(look(p), .42)))) > .23f)
      return origin;
   V d = fw_camera_forward((fw_camera_t){.yaw = g->yaw, .pitch = g->pitch});
   V x = right(g->yaw);
   Pose3 gun = carry(g, frame(eye(p), x, cross(x, d), d), id, 1, 0, 0);
   float length = item[id].length * (id <= SNUB ? 1.02f : .84f);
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
void viewmodel(App *g, const fw_view_t *view, fw_frame_overlay_t *out)
{
   Player *p = self(g);
   int id = held(p)->type;
   if (!p->hp || p->hold || p->seat == 1)
      return;
   fw_alloc_t *f = g->game->frame;
   Models m = {.g = g, .capacity = 32, .frame = f, .poses = fw_alloc_push_struct_array(f, Pose3, 32)};
   float kick = clamp(p->kick / .15, 0, 1), sweep = sinf(p->swipe * PI / .32f);
   float progress = reload_time(p, id), load = sinf(PI * progress), lift = clamp(p->charge / .7, 0, 1);
   bool pistol = id <= SNUB;
   V x = view->right;
   Pose3 cameraFrame = frame(view->camera.eye, x, view->up, view->forward);
   Pose3 gun = carry(g, cameraFrame, id, kick, sweep, load);
   Aim targets = {0};
   if (id && id <= AXE)
   {
      targets = weapon(&m, gun, id, pistol ? 1.02 : .84, progress, kick, sweep, lift);
      float age = (1 - kick) * .15;
      if (kick > 0 && id != DOUBLE && id != SNUB && id != AXE)
      {
         Pose3 eject = bank(tilt(gun, age * 30), age * 42);
         eject.origin = socket(gun, .043 + age * 2.6, age * 1.45 - age * age * 6 - .035, pistol ? .115 : .336);
         mesh(&m, id >= BENELLI ? 91 : 90, uniform(eject, id >= BENELLI ? .06 : .038));
      }
   }
   else
   {
      Pose3 hold = shift(gun, 0, id == APPLE ? load * .165 : 0, id == APPLE ? -load * .13 : 0);
      targets.hand[0] = hold;
      targets.hand[1] = bank(shift(cameraFrame, -.173, -.146, .36), .32);
      if (id)
         handheld(&m, id, hold);
   }
   for (int j = 0; j < 2; j++)
   {
      if (j && id > AXE)
         continue;
      int sign = j ? -1 : 1;
      Pose3 hand = targets.hand[j];
      V shoulder = socket(cameraFrame, .17 * sign, -.186, -.087);
      V pole = socket(cameraFrame, .43 * sign, -.48, .075);
      fw_ik_chain_t chain;
      V end = wrist(hand, sign);
      if (fw_ik_two_bone(shoulder, end, pole, .344, .31, &chain))
      {
         // Long stocks can bring the elbow into view. Overlap the two
         // jacket sections at the bend so the underside stays closed.
         sleeve(&m, add(chain.joint, mul(unit(sub(end, chain.joint)), .016f)), shoulder, x);
         sleeve(&m, chain.joint, end, x);
         glove(&m, hand, sign, targets);
      }
   }
   out->parts = grouped(&m);
   // Compensate for the view layer missing indirect light from the timber floor.
   for (unsigned i = 0; i < out->parts.count; i++)
      m.batch[i].tint = v(1.57, 1.51, 1.43);
}

// Character meshes are separated at the original skeleton's pivots during
// offline conversion. Both feet and wrists follow two-link chains in world space.
static Pose3 boneY(V base, V end, V rightAxis, float rest, float width)
{
   V y = mul(sub(base, end), 1 / rest);
   V z = unit(cross(rightAxis, y)), x = unit(cross(y, z));
   return (Pose3){base, mul(x, width), y, mul(z, width), {0}};
}
static Pose3 boneX(V base, V end, V upAxis, float rest, int side, float width)
{
   V x = mul(sub(end, base), side / rest);
   V z = unit(cross(x, upAxis)), y = unit(cross(z, x));
   return (Pose3){base, x, mul(y, width), mul(z, width), {0}};
}
static void character(
    Models *m,
    int i,
    V feet,
    float yaw,
    float height,
    const Player *p,
    int avatar,
    const Robot *r,
    RobotPose *mounts)
{
   const App *g = m->g;
   float scale = height / 1.8f, t = g->time;
   Gait gait = g->gait[i];
   float stride = gait.stride, w = gait.weight * (1 - gait.air);
   float dip = .026 * w * cosf(2 * stride) - .033 * gait.air + .006 * sinf(t * 2.6 + i);
   bool fallen = p && !p->hp, seated = p && p->seat;
   Pose3 base = uniform(frame(feet, right(yaw), up(1), forward(yaw)), scale);
   if (fallen)
      base = tilt(shift(base, 0, .18, -.77), 1.48);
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
   int model = 100 + avatar * 12;
   mesh(m, model, torso);
   float pitch = p ? p->pitch : .29f * hit;
   Pose3 head = tilt(shift(torso, 0, 1.569, -.005), clamp(pitch, -.65, .65) * .73f);
   mesh(m, model + 1, head);
   if (mounts)
   {
      mounts->visor = socket(head, 0, .064f, .142f);
      mounts->chest = socket(torso, 0, 1.31f, .15f);
   }
   int id = p ? p->gear[p->sel].type : 0;
   bool armed = p && id && id <= AXE && !fallen && p->seat != 1 && !p->hold;
   Aim aim = {0};
   if (armed)
   {
      float k = p->kick / .15, sw = sinf(p->swipe * PI / .32), load = reload_time(p, id);
      Pose3 grip =
          tilt(shift(torso, .155, 1.30 + .14 * p->aim, .308 + .116 * sw), pitch * .68 + handling[id].rise * k * k);
      float gunLength = .91f * (id == AXE ? .745f : item[id].length);
      Pose3 gun = shift(grip, 0, stock[id].drop * gunLength, -stock[id].grip * gunLength);
      int first = m->n;
      aim = weapon(m, bank(gun, -.46 * sinf(load * PI)), id, .91, load, k, sw, clamp(p->charge / .7, 0, 1));
      // Bring the entire assembly into reach, preserving the hand offsets on
      // the moving magazine, the fore-end and the trigger throughout the stroke.
      V offset = ZERO;
      for (int j = 0; j < 2; j++)
      {
         int sign = j ? -1 : 1;
         V shoulder = socket(torso, sign * .19, 1.39, -.045);
         V reach = sub(add(wrist(aim.hand[j], sign), offset), shoulder);
         float excess = len(reach) - .647f * scale;
         if (excess > 0)
            offset = sub(offset, mul(unit(reach), excess));
      }
      for (int j = first; j < m->n; j++)
         m->poses[j].origin = add(m->poses[j].origin, offset);
      for (int j = 0; j < 2; j++)
         aim.hand[j].origin = add(aim.hand[j].origin, offset);
   }
   for (int j = 0; j < 2; j++)
   {
      int sign = j ? -1 : 1;
      float arc = stride + (j ? PI : 0);
      V hip = socket(torso, sign * .103, .837, -.02);
      V ankle = socket(
          base,
          sign * .13,
          .064 + w * .133 * fmaxf(0, cosf(arc)) + gait.air * (j ? .16 : .08),
          seated ? .36 : -.035 + gait.air * (j ? -.14 : .11));
      ankle = add(ankle, mul(gait.travel, w * (avatar == 0 ? .141f : .274f) * sinf(arc)));
      fw_ik_chain_t leg;
      fw_ik_two_bone(hip, ankle, socket(base, sign * .16, .49, .48), .406 * scale, .393 * scale, &leg);
      mesh(m, model + 6 + j, boneY(hip, leg.joint, base.x, .402, scale));
      mesh(m, model + 8 + j, boneY(leg.joint, leg.end, base.x, .38, scale));
      Pose3 shoe = base;
      shoe.origin = leg.end;
      mesh(m, model + 10 + j, tilt(shoe, w * .16 * cosf(arc)));
      if (r)
         joint(m, leg.joint, .058 * scale);
      V shoulder = socket(torso, sign * .19, 1.39, -.045);
      Pose3 palm = shift(torso, sign * .265, .814, .134 - .15f * w * sinf(arc));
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
         palm = shift(torso, sign * (.298f + spread), 1.02f + lift, .27f + reach + .16f * w * sinf(arc));
      }
      if (p && p->hold)
         palm = shift(torso, sign * .22, 1.24, .57);
      if (armed)
         palm = aim.hand[j];
      else if (!j && p && id > AXE && !fallen && p->seat != 1 && !p->hold)
      {
         float eat = id == APPLE ? sinf(PI * reload_time(p, id)) : 0;
         palm = shift(torso, .192 - .116 * eat, 1.13 + .39 * eat, .34 - .193 * eat);
         handheld(m, id, palm);
      }
      else
         palm = tilt(palm, -1.11f);
      fw_ik_chain_t arm;
      V target = wrist(palm, sign);
      fw_ik_two_bone(shoulder, target, socket(torso, sign * .367, .95, -.12), .347 * scale, .306 * scale, &arm);
      palm.origin = add(palm.origin, sub(arm.end, target));
      V a = unit(sub(arm.joint, shoulder));
      V hint = fabsf(dot(a, unit(base.y))) > .84 ? mul(base.z, -1) : base.y;
      mesh(m, model + 2 + j, boneX(shoulder, arm.joint, hint, .339, sign, scale));
      V b = unit(sub(arm.end, arm.joint));
      mesh(
          m,
          model + 4 + j,
          boneX(arm.joint, arm.end, fabsf(dot(b, unit(base.y))) > .84 ? mul(base.z, -1) : base.y, .274, sign, scale));
      if (mounts)
      {
         joint(m, arm.joint, .048f * scale);
         mounts->wrist[j] = arm.end;
         mounts->elbow[j] = arm.joint;
      }
      glove(m, palm, sign, aim);
   }
}
void survivor(Models *m, int index, V feet, float yaw, float height, const Player *p, int avatar)
{
   character(m, index, feet, yaw, height, p, avatar, NULL, NULL);
}
RobotPose automaton(Models *m, int index, const Robot *r)
{
   float h = botHeight(r->kind);
   RobotPose mounts;
   character(m, index, sub(r->pos, up(h * .5)), r->yaw, h, NULL, 10, r, &mounts);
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
      V d = sub(m->g->m.player[r->target].pos, r->pos);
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
      float spin = 31 * m->g->time;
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
