#include "grenville.h"

void release_world(App *g)
{
   if (!g->world)
      return;
   if (g->audio)
      fw_audio_configure_occlusion(g->audio, NULL, NULL);
   fw_entity_registry_close(g->reg);
   fw_entity_dispatch(g->reg, NULL, NULL);
   for (int i = 0; i < 2; i++)
      if (g->nav[i])
         fw_nav_mesh_destroy(g->nav[i]);
   fw_physics_destroy(g->world);
   fw_alloc_release(g->arena);
   g->world = NULL;
}
static void shape(Furniture *f, V c, V s)
{
   f->shape[f->count++] = (fw_shape_t){.center = c, .size = s};
}
void reset_world(App *g)
{
   release_world(g);
   g->arena = fw_alloc_create("Grenville", 256u << 20, 0);
   g->reg = fw_entity_registry_create(g->arena, 160);
   g->world = fw_physics_create(g->arena);
   fw_nav_box_t boxes[680];
   Lodge *l = &g->lodge;
   for (int i = 0; i < l->ns; i++)
   {
      Wall w = l->solid[i];
      boxes[i] = (fw_nav_box_t){w.p, w.sz, w.tilt};
      if (!fw_physics_box(g->world, w.p, w.sz, w.tilt, false))
         abort();
   }
   for (int i = 0; i < 2; i++)
   {
      g->nav[i] = fw_nav_mesh_build(g->arena, boxes, l->ns, (fw_nav_profile_t){i ? 2.7 : 1.8, i ? .65 : .34, .22, 43});
      if (!g->nav[i])
         abort();
   }
   for (int i = 0; i < ENEMIES; i++)
   {
      g->botId[i] = fw_entity_register(g->reg, &g->m.enemy[i], 3);
      g->agent[i] = fw_entity_attach_navigation(g->reg, g->botId[i]);
   }
   for (int i = 0; i < PROPS; i++)
   {
      Furniture *f = &g->furn[i];
      V s = f->size;
      f->count = 0;
      if (f->kind == TABLE || f->kind == CHAIR)
      {
         float h = f->kind == CHAIR ? .46f : .77f;
         shape(f, up(h - s.y / 2), v(s.x, .11, s.z));
         if (f->kind == CHAIR)
            shape(f, v(0, .23, -.248), v(s.x, .52, .067));
         for (int j = 0; j < 4; j++)
            shape(
                f,
                v((j % 2 ? 1 : -1) * (s.x * .5 - .057), (h - s.y) / 2, (j < 2 ? 1 : -1) * (s.z * .5 - .057)),
                v(.094, h, .094));
      }
      else
         shape(f, ZERO, s);
      fw_rigid_t rigid = {
          .shapes = f->shape,
          .count = f->count,
          .free_rotation = f->kind != COUCH && f->kind != SHELF,
          .axis = {0, 1, 0},
          .angle = f->yaw};
      f->id = fw_entity_create(
          g->reg,
          (fw_entity_desc_t){
              .object = f,
              .kind = 1,
              .world = g->world,
              .collider = {.dynamic = true, .center = f->pos, .rigid = &rigid}});
      if (!f->id.value)
         abort();
      for (int k = 0; k < 2; k++)
         if (!fw_entity_attach_nav_obstacle(g->reg, f->id, g->nav[k]))
            abort();
   }
   memset(g->pawn, 0, sizeof(g->pawn));
   for (int i = 0; i < MAXP; i++)
   {
      Player *p = &g->m.player[i];
      if (!p->in)
         continue;
      g->pawn[i] = fw_entity_create(
          g->reg,
          (fw_entity_desc_t){
              .object = p,
              .kind = 2,
              .world = g->world,
              .collider = {
                  .center = p->pos, .dimensions = {.64, 1.8, .64}, .type = FW_COLLIDER_CHARACTER, .normal_mask = ~0u}});
      if (!g->pawn[i].value)
         abort();
   }
   sync_props(g);
   if (g->audio)
      fw_audio_configure_occlusion(g->audio, g->world, NULL);
}
void sync_props(App *g)
{
   for (int i = 0; i < PROPS; i++)
   {
      Furniture *f = &g->furn[i];
      fw_body_pose_t p = fw_entity_pose(g->reg, f->id, 1);
      g->m.prop[i].pos = p.position;
      memcpy(g->m.prop[i].q, p.rotation, sizeof(p.rotation));
      f->count = fw_body_shapes(body(g, f->id), 1, f->shape, SHAPES);
   }
   for (int i = 0; i < MAXP; i++)
      if (g->pawn[i].value && g->m.player[i].hp > 0 && !g->m.player[i].seat)
         g->m.player[i].pos = fw_entity_position(g->reg, g->pawn[i]);
}
void paths(App *g)
{
   for (int i = 0; i < 2; i++)
      fw_nav_begin_tick(g->nav[i], 24);
}
V way(App *g, Robot *r, V target)
{
   int i = r - g->m.enemy;
   fw_nav_agent_t *a = g->agent[i];
   V next;
   if ((g->m.ticks + i) % 19 == 0 || fw_nav_status(a) == FW_NAV_IDLE)
      fw_nav_set_goal(a, flat(target));
   fw_nav_status_t s = fw_nav_waypoint(g->nav[r->kind == HEAVY], a, flat(r->pos), &next);
   return s == FW_NAV_FOLLOWING ? next : target;
}
static V local(V p, const fw_shape_t *s)
{
   return v(dot(p, s->axes[0]), dot(p, s->axes[1]), dot(p, s->axes[2]));
}
// One result per ray. Shooting never depends on what a display has culled.
Hit cast(App *g, V o, V d, float range, int targets, int ignore)
{
   Hit answer = {MISS, -1, 0, range, add(o, mul(d, range))};
   if (range <= 0 || !g->world)
      return answer;
   fw_box_part_t parts[ENEMIES][2];
   fw_rigid_batch_t batch[ENEMIES + MAXP];
   fw_instance_t poses[ENEMIES + MAXP];
   Id ids[ENEMIES + MAXP];
   int n = 0;
   if (targets == BOT)
      for (int i = 0; i < ENEMIES; i++)
      {
         Robot *r = &g->m.enemy[i];
         if (r->hp <= 0)
            continue;
         float h = botHeight(r->kind), w = r->kind == HEAVY ? 1.26 : r->kind == BOMB ? .58 : .78;
         parts[i][0] = (fw_box_part_t){.center = up(-.12 * h), .size = {w, .76 * h, w * .8f}};
         parts[i][1] = (fw_box_part_t){.center = up(.38 * h), .size = {w * .79f, .24 * h, w * .78f}, .tag = 1};
         poses[n] = (fw_instance_t){.center = r->pos, .size = {1, 1, 1}, .yaw = -r->yaw};
         ids[n] = g->botId[i];
         batch[n] = (fw_rigid_batch_t){
             .mesh = {parts[i], 2},
             .poses = &poses[n],
             .entities = &ids[n],
             .count = 1,
             .flags = FW_RIGID_PICK,
             .surface_tag = i};
         n++;
      }
   if (targets == HUMAN)
      for (int i = 0; i < MAXP; i++)
      {
         Player *p = &g->m.player[i];
         if (i == ignore || !p->in || !p->hp)
            continue;
         poses[n] = (fw_instance_t){.center = p->pos, .size = {.67, 1.8, .67}};
         ids[n] = g->pawn[i];
         batch[n] = (fw_rigid_batch_t){
             .mesh = fw_unit_cube(),
             .poses = &poses[n],
             .entities = &ids[n],
             .count = 1,
             .flags = FW_RIGID_PICK,
             .surface_tag = i};
         n++;
      }
   fw_scene_draw_t sc = {.rigid = batch, .rigid_count = n};
   fw_scene_ray_query_t q = {&sc, g->world, g->game->frame, {o, d, range + 1e-5f}};
   fw_scene_hit_t h;
   if (fw_scene_ray_next(&q, NULL, &h, NULL))
      answer = (Hit){
          h.kind == FW_SCENE_FIXED ? MAP : targets,
          (int)h.surface_tag,
          h.kind == FW_SCENE_BOX ? (int)h.surface.weights[0].part : 0,
          h.surface.distance,
          h.surface.point};
   for (int i = 0; i < PROPS; i++)
   {
      Furniture *f = &g->furn[i];
      V delta = sub(g->m.prop[i].pos, o);
      float t = clamp(dot(delta, d), 0, answer.dist);
      V gap = sub(delta, mul(d, t));
      if (dot(gap, gap) > .28f * dot(f->size, f->size))
         continue;
      for (unsigned j = 0; j < f->count; j++)
      {
         fw_shape_t *s = &f->shape[j];
         V p = local(sub(o, s->center), s);
         fw_surface_hit_t b;
         fw_instance_t pose = {.size = s->size};
         if (fabsf(p.x) < s->size.x / 2 && fabsf(p.y) < s->size.y / 2 && fabsf(p.z) < s->size.z / 2)
            return (Hit){PROP, i, 0, 0, o};
         if (fw_pick_boxes(fw_unit_cube(), &pose, (fw_pick_ray_t){p, local(d, s), answer.dist}, &b))
            answer = (Hit){PROP, i, 0, b.distance, add(o, mul(d, b.distance))};
      }
   }
   return answer;
}
bool clear(App *g, V a, V b)
{
   V d = sub(b, a);
   return cast(g, a, unit(d), len(d) - .045f, 0, -1).what == MISS;
}

// Drone waypoints live above the ground navmeshes. Rasterize only the two
// altitudes that fit the chalet's windows, retaining settled and moving cover.
enum
{
   SIDE = 177,
   DECK = SIDE * SIDE,
   AIR = 2 * DECK
};
static float height(int level)
{
   return level ? 2.57f : 1.65f;
}
static V center_of(int cell)
{
   return v((cell % SIDE) * .5f - 44, height(cell / DECK), (cell % DECK / SIDE) * .5f - 44);
}
static int cell_at(V pos)
{
   int x = clamp(roundf((pos.x + 44) * 2), 0, SIDE - 1), z = clamp(roundf((pos.z + 44) * 2), 0, SIDE - 1);
   return x + z * SIDE + (pos.y > 2.11f ? DECK : 0);
}
static void block_cells(int *parent, V pos, V extent)
{
   int x0 = clamp(ceilf((pos.x - extent.x + 43.64f) * 2), 0, SIDE - 1),
       x1 = clamp(floorf((pos.x + extent.x + 44.36f) * 2), 0, SIDE - 1);
   int z0 = clamp(ceilf((pos.z - extent.z + 43.64f) * 2), 0, SIDE - 1),
       z1 = clamp(floorf((pos.z + extent.z + 44.36f) * 2), 0, SIDE - 1);
   for (int layer = 0; layer < 2; layer++)
      if (fabsf(height(layer) - pos.y) < extent.y + .34f)
         for (int z = z0; z <= z1; z++)
            for (int x = x0; x <= x1; x++)
               parent[x + z * SIDE + layer * DECK] = -1;
}
static V absolute(V d)
{
   return v(fabsf(d.x), fabsf(d.y), fabsf(d.z));
}
static V flight_route(App *g, V from, V to)
{
   int parent[AIR] = {0}, queue[AIR];
   for (int i = 0; i < g->lodge.ns; i++)
   {
      Wall *w = g->lodge.solid + i;
      V e = mul(w->sz, .5);
      e.y += fabsf(sinf(w->tilt)) * e.z;
      block_cells(parent, w->p, e);
   }
   for (int i = 0; i < PROPS; i++)
      for (unsigned j = 0; j < g->furn[i].count; j++)
      {
         fw_shape_t *s = &g->furn[i].shape[j];
         V extent =
             add(add(mul(absolute(s->axes[0]), s->size.x), mul(absolute(s->axes[1]), s->size.y)),
                 mul(absolute(s->axes[2]), s->size.z));
         block_cells(parent, s->center, mul(extent, .5));
      }
   int root = cell_at(from), head = 0, tail = 1, best = root;
   to.y = 1.65f;
   float nearest = 1e8f;
   parent[root] = root + 1;
   queue[0] = root;
   while (head < tail)
   {
      int index = queue[head++];
      V diff = sub(center_of(index), to);
      float distance = dot(diff, diff);
      if (distance < nearest)
      {
         nearest = distance;
         best = index;
         if (distance < .22f)
            break;
      }
      int x = index % SIDE, z = index % DECK / SIDE;
      int next[] = {
          x ? index - 1 : index,
          x + 1 < SIDE ? index + 1 : index,
          z ? index - SIDE : index,
          z + 1 < SIDE ? index + SIDE : index,
          index < DECK ? index + DECK : index - DECK};
      for (int j = 0; j < 5; j++)
         if (!parent[next[j]])
         {
            parent[next[j]] = index + 1;
            queue[tail++] = next[j];
         }
   }
   if (best == root)
      return center_of(root);
   int next = best;
   while (parent[next] - 1 != root)
      next = parent[next] - 1;
   int stride = next - root;
   for (int j = best; j != next; j = parent[j] - 1)
      if (j - (parent[j] - 1) != stride)
         best = parent[j] - 1;
   return center_of(best);
}
V flight(App *g, Robot *r, V goal)
{
   V from = r->pos;
   goal.y = 1.65f;
   if (!r->waypoint.y || len(sub(from, r->waypoint)) < .13f || (g->m.ticks + (r - g->m.enemy)) % 48 == 0)
      r->waypoint = flight_route(g, from, goal);
   return r->waypoint;
}
