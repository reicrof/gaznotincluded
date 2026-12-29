#include "grenville.h"

// Ground the entire footprint before choosing a place to stand. Used for
// dismounts and arrivals, both of which bypass ordinary character motion.
bool standing_space(App *g, V *center, int ignore)
{
   Hit ground = cast(g, add(*center, up(.35f)), up(-1), 2.25f, 0, -1);
   if (ground.what != MAP || fabsf(ground.point.y + .91f - center->y) > .7f)
      return false;
   V pos = add(ground.point, up(.92f));
   for (int i = 0; i < MAXP; i++)
   {
      Player *p = g->sim->m.player + i;
      if (i != ignore && p->in && fabsf(p->pos.y - pos.y) < 1.8f && len(flat(sub(p->pos, pos))) < .75f)
         return false;
   }
   for (int i = 0; i < ENEMIES; i++)
   {
      Robot *r = g->sim->m.enemy + i;
      if (r->hp && len(sub(r->pos, pos)) < 1.14f)
         return false;
   }
   for (int i = 0; i < 9; i++)
   {
      V offset = i ? mul(forward(i * PI * .25f), .33f) : ZERO;
      V foot = add(add(ground.point, up(.12f)), offset);
      if (cast(g, foot, up(-1), .31f, 0, -1).what != MAP || cast(g, foot, up(1), 1.73f, 0, -1).what)
         return false;
   }
   *center = pos;
   return true;
}

V seat_pos(const Quad *q, int seat)
{
   float offset = seat ? -.55f : .18f;
   return add(q->pos, add(up(.84f + offset * sinf(q->pitch)), mul(forward(q->yaw), offset)));
}
void shove(Quad *q, V direction)
{
   if (q->shove > 0 || hypotf(q->speed, q->side) > 4)
      return;
   V d = unit(flat(direction));
   q->speed = clamp(q->speed + dot(d, forward(q->yaw)) * 3.8f, -5, 5);
   q->side = dot(d, right(q->yaw)) * 3.8f;
   q->vy = clamp(q->vy + 1.4f, 0, 2);
   q->shove = .8f;
   q->parking = .4f;
}

// The two axle heights and two side heights give the resting chassis
// angles. Damping is relative to the slope, so a ramp carries upward
// velocity into free flight instead of braking the takeoff.
static void suspension(App *g, Quad *q)
{
   float axle[2] = {0}, side[2] = {0}, sum = 0, high = -100;
   V contact[4] = {0};
   bool touches[4] = {0};
   int front[2] = {0}, across[2] = {0}, n = 0;
   for (int a = 0; a < 2; a++)
      for (int b = 0; b < 2; b++)
      {
         V hub = add(q->pos, add(mul(forward(q->yaw), a ? .76f : -.76f), mul(right(q->yaw), b ? .46f : -.46f)));
         Hit h = cast(g, add(hub, up(.45f)), up(-1), 1.47f, 0, -1);
         if (!h.what)
            continue;
         int k = a * 2 + b;
         touches[k] = h.what == MAP && h.normal.y > .85f && hub.y - h.point.y < .77f;
         contact[k] = h.point;
         axle[a] += h.point.y;
         side[b] += h.point.y;
         front[a]++;
         across[b]++;
         n++;
         high = fmaxf(high, h.point.y);
         sum += h.point.y;
      }
   float pitch = q->pitch, roll = q->roll;
   if (front[0] && front[1])
      pitch = atan2f(axle[1] / front[1] - axle[0] / front[0], 1.52f);
   if (across[0] && across[1])
      roll = atan2f(side[1] / across[1] - side[0] / across[0], .92f);
   float floor = n ? sum / n : -100;
   bool grounded = n >= 2 && q->pos.y < floor + .84f;
   if (grounded)
   {
      if (!q->grounded && q->vy < -2.4f)
         cue(g, q->pos, q->pos, 0, S_SUSPENSION);
      float slope = q->speed * tanf(pitch) + q->side * tanf(roll);
      q->vy += DT * (168 * (floor + .60f - q->pos.y) + 21 * (clamp(slope, -5, 5) - q->vy));
   }
   else
   {
      if (q->grounded && q->vy > 0 && (g->sim->m.upgrades & 1))
         q->vy *= sqrtf(1.3f);
      q->vy -= 9.81f * DT;
      pitch = atan2f(q->vy * q->speed, 16 + q->speed * q->speed);
      roll = 0;
   }
   for (int k = 0; k < 4; k++)
      wheel_track(g, k, grounded && touches[k] ? contact + k : NULL, q->yaw, q->slip);
   q->grounded = grounded;
   q->pos.y += q->vy * DT;
   if (n && q->pos.y < high + .31f)
   {
      q->pos.y = high + .31f;
      q->vy = fmaxf(q->vy, 0);
   }
   q->pitch += .21f * (clamp(pitch, -.53f, .53f) - q->pitch);
   q->roll += .18f * (clamp(roll, -.47f, .47f) - q->roll);
}

// Sweep the leading edge of the chassis at bumper and rack height.
// Lateral travel after a push uses the shorter half-width.
static float travel(App *g, Quad *q, V d, float distance)
{
   V f = forward(q->yaw), r = right(q->yaw);
   float x = dot(d, r), z = dot(d, f);
   float best = distance;
   for (int axis = 0; axis < 2; axis++)
   {
      float along = axis ? x : z;
      if (fabsf(along) < .001f)
         continue;
      V front = axis ? r : f, span = axis ? f : r;
      for (int j = -2; j <= 2; j++)
      {
         V edge = add(mul(front, copysignf(axis ? .61f : 1.12f, along)), mul(span, (axis ? .55f : .30f) * j));
         for (int k = 0; k < 2; k++)
         {
            V origin = add(add(q->pos, edge), up(k ? .4f : dot(edge, f) * sinf(q->pitch) - .035f));
            // Start inside the bumper so contact remains stable on the next step.
            Hit h = cast(g, sub(origin, mul(d, .25f)), d, best + .28f, 0, -1);
            if (h.what)
               best = fminf(best, fmaxf(0, h.dist - .28f));
         }
      }
   }
   return best;
}

static void ram(App *g, Quad *q, V velocity, int driver)
{
   V f = forward(q->yaw), side = right(q->yaw);
   for (int i = 0; i < ENEMIES; i++)
   {
      Robot *r = &g->sim->m.enemy[i];
      q->cooldown[i] = fmaxf(0, q->cooldown[i] - DT);
      V d = sub(r->pos, q->pos);
      float x = dot(side, d), z = dot(f, d);
      V normal = add(mul(side, x - clamp(x, -.61f, .61f)), mul(f, z - clamp(z, -1.12f, 1.12f)));
      bool touching =
          r->hp && fabsf(d.y) < .53f + botHeight(r->kind) * .5f && len(normal) < (r->kind == HEAVY ? .64f : .39f);
      bool first = touching && !q->contact[i];
      q->contact[i] = touching;
      if (!first || q->cooldown[i] > 0 || driver < 0)
         continue;
      float closing = dot(velocity, normal) / fmaxf(len(normal), 1e-5f);
      int damage = (closing >= 2.5f) + (closing >= 5) + (closing >= 8);
      if (!damage || !clear(g, q->pos, r->pos))
         continue;
      q->cooldown[i] = .75f;
      damage_bot_at(g, i, damage, driver, sub(r->pos, up(.32f)), add(mul(velocity, 9), up(30)));
      q->speed *= .83f;
      cue(g, r->pos, r->pos, FX_SPARK, S_CRASH);
   }
}
void drive(App *g)
{
   Quad *q = &g->sim->m.bike;
   int driver = q->seats[0] - 1;
   if (driver >= 0)
   {
      Player *p = &g->sim->m.player[driver];
      if (!p->in || !p->hp || p->seat != 1)
         driver = -1;
   }
   Cmd c = driver >= 0 ? g->sim->cmd[driver] : (Cmd){0};
   bool brake = c.actions & JUMP;
   q->parking = fmaxf(0, q->parking - DT);
   q->shove = fmaxf(0, q->shove - DT);
   if (c.move || c.strafe || brake)
      q->parking = 0;
   if (q->grounded)
   {
      float power = (g->sim->m.upgrades & 1) ? 1.3f : 1;
      // The suspension rests 60 cm above support, versus 90 cm for a pawn.
      power *= ground_speed(g->level, add(q->pos, up(.30f)));
      q->speed = clamp(q->speed + c.move * DT * 12 * power, -7 * power, 12 * power);
      // Resolve momentum in the new wheel frame before applying lateral grip.
      float turn = c.strafe * DT * 1.85f * clamp(q->speed, -1, 1);
      float old = q->speed;
      q->speed = old * cosf(turn) + q->side * sinf(turn);
      q->side = q->side * cosf(turn) - old * sinf(turn);
      q->yaw += turn;
      if (brake)
      {
         if (hypotf(q->speed, q->side) > 2)
            cue(g, q->pos, q->pos, 0, S_BRAKE);
         q->speed = q->side = 0;
      }
   }
   V velocity = add(mul(forward(q->yaw), q->speed), mul(right(q->yaw), q->side));
   if (len(velocity) > .01f)
   {
      float ds = len(velocity) * DT;
      float step = travel(g, q, unit(velocity), ds);
      q->pos = add(q->pos, mul(unit(velocity), step));
      if (step < ds)
      {
         if (ds > 3 * DT)
            cue(g, q->pos, q->pos, 0, S_CRASH);
         q->speed = q->side = 0;
      }
      velocity = mul(velocity, step / ds);
   }
   suspension(g, q);
   q->powering = driver >= 0 && c.move * q->speed > 0 && !brake;
   q->slip = q->grounded && fabsf(q->speed) > 4 ? clamp((fabsf(q->side) - .65f) * 1.4f, 0, 1) : 0;
   ram(g, q, velocity, driver);
   if (q->grounded)
   {
      q->speed *= driver < 0 && !q->parking ? .80f : .992f;
      q->side *= q->parking ? .99f : .72f;
   }
   for (int k = 0; k < 2; k++)
      if (q->seats[k])
         g->sim->m.player[q->seats[k] - 1].pos = seat_pos(q, k);
}
