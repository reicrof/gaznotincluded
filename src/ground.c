#include "grenville.h"

// The art table is immutable. The checkpoint stores only brush indices,
// segment endpoints and gait history, never a rig or GPU handle.
static const fw_surface_brush_t brushes[PRINT_TYPES] = {
    [SOLE] = {.width = .145f, .length = .314f, .rim = .17f, .pitch = .061f, .profile = {.79f, .81f, .64f, 1, .9f}},
    [METAL_FOOT] = {.width = .18f, .length = .29f, .rim = .14f, .pitch = .074f},
    [HEAVY_FOOT] = {.width = .32f, .length = .47f, .rim = .24f, .pitch = .105f},
    [TREAD] = {.width = .22f, .length = .125f, .rim = .15f, .pitch = .112f},
    [BODY_DRAG] = {.width = .55f, .length = .87f, .rim = .21f},
    [SCUFF] = {.width = .13f, .length = .14f, .rim = .09f},
    [PUNCTURE] = {.width = .093f, .length = .096f, .rim = .26f},
    [CRATER] = {.width = 1.47f, .length = 1.47f, .rim = .33f}};

fw_surface_layer_t ground_cover(const Simulation *s, unsigned material, float depth, float recovery)
{
   const Lodge *l = &s->lodge;
   bool mud = material == COVER_MUD;
   return (fw_surface_layer_t){
       .center = add(l->ground.center, up(l->ground.size.y * .5f)),
       .width = fminf(l->ground.size.x, 96),
       .length = fminf(l->ground.size.z, 96),
       .thickness = material ? depth : 0,
       .loose = mud ? v(.34f, .192f, .097f) : l->ground.tint,
       .packed = mud ? v(.109f, .051f, .028f) : v(.405f, .545f, .708f),
       .variation = mud ? .24f : .46f,
       .sparkle = mud ? 0 : .84f,
       .half_opening = {20, 0, 17},
       .resolution = 4096,
       .tick = s->m.ticks,
       .recovery_ticks = (unsigned)roundf(recovery * FW_TICK_RATE),
       .brushes = brushes,
       .brush_count = PRINT_TYPES,
       .history = &s->tracks.marks};
}

fw_surface_layer_t ground_layer(const Simulation *s)
{
   const Lodge *l = &s->lodge;
   return ground_cover(s, l->coverMaterial, l->coverDepth, l->coverRecovery);
}

// The solid floor remains the foot support. Deep cover changes stride
// speed equally on the server and in guest prediction. Shallow powder
// has no gameplay penalty and compacted pixels never decide movement.
float ground_speed(const Simulation *s, V pos)
{
   if (s->lodge.coverDepth <= .1f)
      return 1;
   fw_surface_layer_t l = ground_layer(s);
   if (!fw_surface_contains(&l, pos) || fabsf(pos.y - .9f - l.center.y) > .09f)
      return 1;
   return 1 - clamp((l.thickness - .1f) * 1.45f, 0, .36f);
}

static bool supported(const App *g, const fw_surface_layer_t *l, V p)
{
   if (!g->sim->world || !fw_surface_contains(l, p) || fabsf(p.y - l->center.y) > .16f)
      return false;
   fw_ray_hit_t hit = fw_physics_ray_fixed(g->sim->world, add(p, up(.27f)), up(-1), .48f);
   return hit.body && hit.normal.y > .9f && hit.body == body(g, g->sim->fixed[g->sim->lodge.coverNode]);
}

void ground_impact(App *g, Effect e)
{
   if (g->guest || (e.kind != FX_BULLET && e.kind != FX_FRAG && e.kind != FX_MOLOTOV))
      return;
   fw_surface_layer_t l = ground_layer(g->sim);
   if (l.thickness && e.b.y > .85f && fabsf(e.a.y - l.center.y) < .04f && supported(g, &l, e.a))
      fw_surface_stamp(&g->sim->tracks.marks, &l, e.kind == FX_BULLET ? PUNCTURE : CRATER, e.a, 0, .97f);
}

static void trail(
    Simulation *s,
    const fw_surface_layer_t *l,
    Trail *t,
    unsigned id,
    V p,
    float yaw,
    unsigned brush,
    float pressure,
    float spacing)
{
   V delta = sub(p, t->point);
   float distance = len(delta);
   if (t->contact != id || distance > 1.05f)
   {
      *t = (Trail){.contact = id, .point = p};
      fw_surface_stamp(&s->tracks.marks, l, brush, p, yaw, pressure);
      return;
   }
   if (distance < spacing)
      return;
   fw_surface_stroke(&s->tracks.marks, l, brush, t->point, p, yaw, pressure, t->phase);
   if (brushes[brush].pitch)
      t->phase = remainderf(t->phase + dot(delta, forward(yaw)) / brushes[brush].pitch, 1);
   t->point = p;
}

void wheel_track(App *g, int wheel, const V *point, float yaw, float slip)
{
   Simulation *s = g->sim;
   Trail *t = s->tracks.wheels + wheel;
   fw_surface_layer_t l = ground_layer(s);
   if (!point || !l.thickness || !fw_surface_contains(&l, *point) || fabsf(point->y - l.center.y) > .025f)
   {
      t->contact = 0;
      return;
   }
   trail(s, &l, t, 1, *point, yaw, TREAD, .65f + .19f * slip, .19f);
}

static void
foot(App *g, const fw_surface_layer_t *l, V p, float yaw, int side, const Gait *stride, unsigned brush, bool landing)
{
   float spread = brush == HEAVY_FOOT ? .235f : .112f;
   V toe = add(p, add(mul(right(yaw), spread * side), mul(stride->travel, landing ? 0 : .14f)));
   if (!supported(g, l, toe))
      return;
   float pressure = landing || brush == HEAVY_FOOT ? .98f : .74f + .17f * clamp(stride->speed / 6.72f, 0, 1);
   fw_surface_stamp(&g->sim->tracks.marks, l, brush, toe, yaw + side * .106f, pressure);
   // The toe grazes loose material on fast strides or in a deeper drift.
   if (!landing && (stride->speed > 5 || l->thickness > .12f))
   {
      V heel = sub(toe, mul(stride->travel, .29f));
      fw_surface_stroke(&g->sim->tracks.marks, l, SCUFF, heel, toe, yaw, .27f, 0);
   }
}

void ground_contacts(App *g)
{
   Simulation *s = g->sim;
   fw_surface_layer_t layer = ground_layer(s);
   if (!layer.thickness || !s->world)
      return;
   for (int i = 0; i < MAXP + ENEMIES; i++)
   {
      const Gait *a = s->gait + i;
      bool landing = i < MAXP && a->landing == .24f;
      int phase = a->stride >= PI;
      bool plant = phase != a->foot && a->weight >= .23f && a->air <= .3f && a->landing <= .12f;
      if (i < MAXP)
      {
         const Player *p = s->m.player + i;
         Trail *path = s->tracks.boots + i;
         Trail *bodyPath = s->tracks.bodies + i;
         if (!p->in || p->seat || !p->hp || p->jump || a->airborne)
         {
            path->contact = 0;
            if (p->in && !p->hp && s->downed[i].count)
            {
               V hips = fw_entity_position(g->reg, s->downed[i].bodies[0]);
               if (fabsf(hips.y - layer.center.y) < .36f && fw_surface_contains(&layer, hips))
               {
                  trail(s, &layer, bodyPath, i + 1, hips, p->yaw, BODY_DRAG, .85f, .14f);
                  continue;
               }
            }
            bodyPath->contact = 0;
            continue;
         }
         bodyPath->contact = 0;
         V feet = sub(p->pos, up(.90f));
         if (fabsf(feet.y - layer.center.y) > .08f || !fw_surface_contains(&layer, feet))
         {
            path->contact = 0;
            continue;
         }
         if (!path->contact || len(sub(path->point, feet)) > 1.5f || landing)
         {
            foot(g, &layer, feet, p->yaw, -1, a, SOLE, true);
            foot(g, &layer, feet, p->yaw, 1, a, SOLE, true);
         }
         else if (plant)
            foot(g, &layer, feet, p->yaw, phase ? 1 : -1, a, SOLE, false);
         path->point = feet;
         path->contact = 1;
      }
      else if (plant)
      {
         const Robot *r = s->m.enemy + i - MAXP;
         if (r->hp && r->kind != DRONE)
            foot(
                g,
                &layer,
                sub(r->pos, up(.5f * botHeight(r->kind))),
                r->yaw,
                phase ? 1 : -1,
                a,
                r->kind == HEAVY ? HEAVY_FOOT : METAL_FOOT,
                false);
      }
   }
   // Cosmetic robots can be absent on a dedicated host. The recorded
   // release still provides a broad landing impression in that case.
   for (int i = 0; i < FALLS; i++)
   {
      const RobotFall *f = s->falls + i;
      if (!f->serial || !fall_visible(s, i, s->m.ticks))
         continue;
      Trail *path = s->tracks.bodies + MAXP + i;
      V pos;
      if (g->fallen.serial[i] != f->serial || !g->fallen.scene ||
          !fw_ragdoll_center(g->fallen.scene, g->fallen.id[i], &pos))
      {
         if (s->m.ticks - f->tick != 24)
            continue;
         pos = add(f->pos, mul(unit(flat(f->impulse)), .36f));
         pos.y = layer.center.y;
      }
      if (fabsf(pos.y - layer.center.y) < .39f && fw_surface_contains(&layer, pos))
         trail(s, &layer, path, f->serial, pos, f->yaw, BODY_DRAG, .85f, .15f);
      else
         path->contact = 0;
   }
}

void ground_powder(App *g, unsigned age)
{
   const Simulation *s = g->sim;
   if (!playing(g) || age > 30 || age > s->m.ticks || s->lodge.coverMaterial != COVER_SNOW)
      return;
   const fw_surface_history_t *h = &s->tracks.marks;
   unsigned tick = s->m.ticks - age;
   unsigned seen = g->guest ? g->mp.powderSerial : 0;
   fw_surface_layer_t l = ground_layer(s);
   for (unsigned i = 0; i < FW_SURFACE_MARKS && i < h->serial; i++)
   {
      unsigned serial = h->serial - i;
      const fw_surface_mark_t *m = h->marks + (serial - 1) % FW_SURFACE_MARKS;
      if (g->guest)
      {
         // The same host tick may be displayed several times. Emit once
         // for each new contact, never for late historical repairs.
         if (serial <= seen || i >= 48)
            break;
         if (m->tick > tick || !m->pressure)
            continue;
         if (serial > g->mp.powderSerial)
            g->mp.powderSerial = serial;
         if (tick - m->tick > 6)
            continue;
      }
      else if (m->tick < tick)
         break;
      else if (tick != m->tick || !m->pressure)
         continue;
      if (m->brush == SCUFF || (m->brush == TREAD && (m - h->marks + m->tick) % 3))
         continue;
      V toe = add(l.center, v(m->bx / 128.f, l.thickness * .78f, m->bz / 128.f));
      float a = m->yaw * (2 * PI / 256);
      fw_particles_emit(
          g->reviewLevel ? g->reviewLevel : g->game->level,
          toe,
          (fw_particle_burst_t){
              .count = m->brush == BODY_DRAG ? 13 : 5,
              .seed = m->tick * 7891u + (unsigned)m->ax * 47u + (unsigned)m->az,
              .sprite = 8,
              .lifetime_ms = 420,
              .lifetime_variation = .32f,
              .radius = .023f,
              .end_radius = .006f,
              .velocity = add(up(1.1f), mul(forward(a), -.49f)),
              .spread = .94f,
              .spread_drag = 1.1f,
              .gravity = 7.5f,
              .opacity = .54f,
              .color = {.52f, .68f, .92f},
              .flags = FW_PARTICLE_ALPHA});
   }
}
