#include "grenville.h"

// Keep the game's wheel, robot and weapon shapes in the original journal
// slots. The two standard contacts inherit the selected surface material.
static void configure_brushes(fw_surface_brush_t *out, const fw_surface_brush_t *preset)
{
   static const fw_surface_brush_t shapes[PRINT_TYPES] = {
       [METAL_FOOT] = {.width = .18f, .length = .29f, .rim = .14f, .pitch = .074f},
       [HEAVY_FOOT] = {.width = .32f, .length = .47f, .rim = .24f, .pitch = .105f},
       [TREAD] = {.width = .22f, .length = .125f, .rim = .15f, .pitch = .112f},
       [BODY_DRAG] = {.width = .55f, .length = .87f, .rim = .21f},
       [SCUFF] = {.width = .13f, .length = .14f, .rim = .09f},
       [CRATER] = {.width = 1.47f, .length = 1.47f, .rim = .33f}};
   memcpy(out, shapes, sizeof shapes);
   out[SOLE] = preset[FW_SURFACE_BOOT];
   out[PUNCTURE] = preset[FW_SURFACE_IMPACT];
   out[PUNCTURE].width *= .55f;
   out[PUNCTURE].length *= .55f;
}

void ground_configure(Lodge *l, const fw_surface_patch_t *patch)
{
   l->cover = *patch;
   configure_brushes(l->brushes, patch->material.brushes);
}

static void ground_shape(fw_surface_layer_t *layer, const fw_surface_brush_t *brushes)
{
   layer->resolution = 4096;
   layer->brushes = brushes;
   layer->brush_count = PRINT_TYPES;
}

fw_surface_layer_t ground_layer(const Level *level)
{
   fw_surface_layer_t layer = fw_surface_layer(&level->lodge.cover, &level->tracks.marks, level->sim.m.ticks);
   ground_shape(&layer, level->lodge.brushes);
   return layer;
}

void ground_draw(const fw_scene_context_t *ctx, fw_scene_draw_t *scene)
{
   const App *g = ctx->state;
   const Simulation *s = g->sim;
   const Lodge *l = &g->level->lodge;
   fw_surface_layer_t *layers = fw_scene_surfaces(ctx, scene, &l->cover, &g->level->tracks.marks,
                                                  l->coverNode != 0, s->m.ticks, 4096);
   for (unsigned i = 0; layers && i < scene->layer_count; ++i)
   {
      if (ctx->editor_map)
      {
         fw_surface_brush_t *preview = fw_alloc_push_struct_array(ctx->frame, fw_surface_brush_t, PRINT_TYPES);
         configure_brushes(preview, layers[i].brushes);
         ground_shape(layers + i, preview);
      }
      else
         ground_shape(layers + i, l->brushes);
   }
}

// The solid floor remains the foot support. Deep cover changes stride
// speed equally on the server and in guest prediction. Shallow powder
// has no gameplay penalty and compacted pixels never decide movement.
float ground_speed(const Level *level, V pos)
{
   if (level->lodge.cover.material.thickness <= .1f)
      return 1;
   fw_surface_layer_t l = ground_layer(level);
   if (!fw_surface_contact(&l, sub(pos, up(.9f)), .09f))
      return 1;
   return 1 - clamp((l.thickness - .1f) * 1.45f, 0, .36f);
}

static bool supported(const App *g, const fw_surface_layer_t *l, V p)
{
   if (!g->level->world || !fw_surface_contact(l, p, .16f))
      return false;
   fw_ray_hit_t hit = fw_physics_ray_fixed(g->level->world, add(p, up(.27f)), up(-1), .48f);
   return hit.body && hit.normal.y > .9f && hit.body == body(g, g->level->fixed[g->level->lodge.coverNode]);
}

void ground_impact(App *g, Effect e)
{
   if (g->guest || (e.kind != FX_BULLET && e.kind != FX_FRAG && e.kind != FX_MOLOTOV))
      return;
   fw_surface_layer_t l = ground_layer(g->level);
   if (e.b.y > .85f && fw_surface_contact(&l, e.a, .04f) && supported(g, &l, e.a))
      fw_surface_stamp(&g->level->tracks.marks, &l, e.kind == FX_BULLET ? PUNCTURE : CRATER, e.a, 0, .97f);
}

void wheel_track(App *g, int wheel, const V *point, float yaw, float slip)
{
   fw_surface_layer_t l = ground_layer(g->level);
   const V *touch = point && fw_surface_contact(&l, *point, .025f) ? point : NULL;
   fw_surface_trail(g->level->tracks.wheels + wheel, &g->level->tracks.marks, &l, 1, touch, yaw, TREAD,
                    .65f + .19f * slip, .19f, 1.05f);
}

static void
foot(App *g, const fw_surface_layer_t *l, V p, float yaw, int side, const Gait *stride, unsigned brush, bool landing)
{
   float spread = brush == HEAVY_FOOT ? .235f : .112f;
   V toe = add(fw_surface_foot(p, yaw, spread * side), mul(stride->travel, landing ? 0 : .14f));
   if (!supported(g, l, toe))
      return;
   float pressure = landing || brush == HEAVY_FOOT ? .98f : .74f + .17f * clamp(stride->speed / 6.72f, 0, 1);
   if (brush == SOLE)
      pressure = fminf(1, pressure * g->level->lodge.cover.material.boot_pressure / .9f);
   fw_surface_stamp(&g->level->tracks.marks, l, brush, toe, yaw + side * .106f, pressure);
   // The toe grazes loose material on fast strides or in a deeper drift.
   if (!landing && (stride->speed > 5 || l->thickness > .12f))
   {
      V heel = sub(toe, mul(stride->travel, .29f));
      fw_surface_stroke(&g->level->tracks.marks, l, SCUFF, heel, toe, yaw, .27f, 0);
   }
}

void ground_contacts(App *g)
{
   Simulation *s = g->sim;
   fw_surface_layer_t layer = ground_layer(g->level);
   if (!layer.thickness || !g->level->world)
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
         fw_surface_trail_t *path = g->level->tracks.boots + i;
         fw_surface_trail_t *bodyPath = g->level->tracks.bodies + i;
         if (!p->in || p->seat || !p->hp || p->jump || a->airborne)
         {
            path->contact = 0;
            if (p->in && !p->hp && g->level->downed[i].count)
            {
               V hips = fw_entity_position(g->reg, g->level->downed[i].bodies[0]);
               if (fw_surface_contact(&layer, hips, .36f))
               {
                  fw_surface_trail(bodyPath, &g->level->tracks.marks, &layer, i + 1, &hips, p->yaw,
                                   BODY_DRAG, .85f, .14f, 1.05f);
                  continue;
               }
            }
            bodyPath->contact = 0;
            continue;
         }
         bodyPath->contact = 0;
         V feet = sub(p->pos, up(.90f));
         if (!fw_surface_contact(&layer, feet, .08f))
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
      fw_surface_trail_t *path = g->level->tracks.bodies + MAXP + i;
      V pos;
      if (g->fallen.serial[i] != f->serial || !g->fallen.scene ||
          !fw_ragdoll_center(g->fallen.scene, g->fallen.id[i], &pos))
      {
         if (s->m.ticks - f->tick != 24)
            continue;
         pos = add(f->pos, mul(unit(flat(f->impulse)), .36f));
         pos.y = layer.center.y;
      }
      if (fw_surface_contact(&layer, pos, .39f))
         fw_surface_trail(path, &g->level->tracks.marks, &layer, f->serial, &pos, f->yaw, BODY_DRAG, .85f, .15f, 1.05f);
      else
         path->contact = 0;
   }
}

void ground_spray(App *g, unsigned age)
{
   const Simulation *s = g->sim;
   if (!playing(g) || age > FW_TICKS_MS(1600) || age > s->m.ticks || !g->level->lodge.coverNode)
      return;
   const fw_surface_history_t *h = &g->level->tracks.marks;
   unsigned tick = s->m.ticks - age;
   unsigned seen = g->guest ? g->mp.spraySerial : 0;
   const fw_surface_patch_t *p = &g->level->lodge.cover;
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
         if (serial > g->mp.spraySerial)
            g->mp.spraySerial = serial;
         if (tick - m->tick > 6)
            continue;
      }
      else if (m->tick < tick)
         break;
      else if (tick != m->tick || !m->pressure)
         continue;
      fw_surface_spray_kind_t kind;
      switch (m->brush)
      {
         case SOLE:
         case METAL_FOOT:
         case HEAVY_FOOT:
            kind = FW_SURFACE_SPRAY_STEP;
            break;
         case TREAD:
         case BODY_DRAG:
            // Keep the tire stream sparse and reproducible on seek.
            if (m->brush == TREAD && (serial - 1 + m->tick) % 3)
               continue;
            kind = FW_SURFACE_SPRAY_TRAIL;
            break;
         case PUNCTURE:
            kind = FW_SURFACE_SPRAY_SHOT;
            break;
         case CRATER:
            kind = FW_SURFACE_SPRAY_BLAST;
            break;
         default:
            continue; // A toe scuff belongs to the same step as its sole.
      }

      // The stroke direction follows reversing wheels too. Derive all visual
      // choices from the same mark during live play, guest updates and review.
      V travel = (m->ax != m->bx || m->az != m->bz) ? v(m->bx - m->ax, 0, m->bz - m->az)
                                                   : forward(m->yaw * (2 * PI / 256));
      V at = add(p->center, v(m->bx / 128.f, 0, m->bz / 128.f));
      fw_surface_spray(g->reviewLevel ? g->reviewLevel : g->game->level, p, at, (fw_surface_spray_t){
          .kind = kind, .seed = m->tick * 7891u + serial, .travel = travel,
          .fleck = p->preset == FW_SURFACE_SNOW ? 8 : 5, .cloud = 5, .cloud_count = 2});
   }
}
