#include "grenville.h"

// Both the initial local level and an unpublished shared replacement
// must bind every persistent record to their own arena and registry.
bool init_level(App *g, fw_alloc_t *level, fw_entity_registry_t *entities)
{
   g->reg = entities;
   g->level = fw_world_new(level, Level);
   Simulation *s = g->sim = g->level ? &g->level->sim : NULL;
   if (!s || !g->reg || !fw_world_watch_pointer(level, g->level->world) || !fw_world_watch_pointer(level, g->level->routes))
      return false;
   for (int i = 0; i < COUNT(g->level->nav); ++i)
      if (!fw_world_watch_pointer(level, g->level->nav[i]))
         return false;
   if (!fw_players_init(&g->input.players, MAXP, FW_PLAYERS_HOST))
      return false;
   publish_roster(g);
   fw_world_set_root(level, s);
   return grid_bind(g) && create_effects(level, s);
}

void release_world(App *g)
{
   clear_falls(g);
   fw_audio_reset_reverb(g->audio);
   if (g->sim)
   {
      memset(g->sim->falls, 0, sizeof g->sim->falls);
      g->sim->fallSerial = 0;
      memset(g->sim->impacts, 0, sizeof g->sim->impacts);
   }
   if (!g->sim || (!g->sim->group.value && !g->matchScope.alloc))
      return;
   if (g->audio && g->level->world)
      fw_audio_configure_occlusion(g->audio, NULL, NULL);
   for (int i = 0; i < MAXP; i++)
      remove_survivor(g, i);
   // On shutdown the host already drained the registry. Between matches
   // retire just this group before releasing its colliders and nav meshes.
   if (fw_entity_group_request_destroy(g->reg, g->sim->group))
      drain_removals(g);
   memset(g->sim->pawn, 0, sizeof g->sim->pawn);
   memset(g->sim->botId, 0, sizeof g->sim->botId);
   g->sim->atv = (Id){0};
   g->level->match = (Id){0};
   memset(g->level->copies, 0, sizeof g->level->copies);
   memset(g->sim->control, 0, sizeof g->sim->control);
   memset(g->level->fixed, 0, sizeof g->level->fixed);
   g->sim->pool = (SpawnPool){0};
   for (int i = 0; i < PROPS; i++)
      g->level->furn[i].id = (Id){0};
   for (int i = 0; i < 2; i++)
      if (g->level->nav[i])
         fw_nav_mesh_destroy(g->level->nav[i]);
   if (g->level->world)
      fw_physics_destroy(g->level->world);
   g->level->world = NULL;
   g->level->nav[0] = g->level->nav[1] = NULL;
   g->sim->group = (fw_entity_group_id_t){0};
   if (g->matchScope.alloc)
   {
      fw_alloc_tmp_end(&g->matchScope);
      g->matchScope = (fw_alloc_tmp_t){0};
      g->level->routes = NULL;
   }
}
static void shape(Furniture *f, V c, V s)
{
   f->shape[f->count++] = (fw_shape_t){.center = c, .size = s};
}
bool reset_world(App *g)
{
   return build_world(g, g->game->level);
}

bool build_world(App *g, fw_alloc_t *level)
{
   release_world(g);
   // Managed levels recycle native blocks and own their allocation cursor.
   if (!g->opts.managed)
      g->matchScope = fw_alloc_tmp_begin(level);
   if (!open_match(g))
      goto failed;
   g->level->world = fw_physics_create(level);
   if (!g->level->world || !lodge_bind_static(g))
      goto failed;
   fw_nav_box_t boxes[680];
   Lodge *l = &g->level->lodge;
   for (int i = 0; i < l->ns; i++)
   {
      Wall w = l->solid[i];
      boxes[i] = (fw_nav_box_t){w.p, w.sz, w.tilt};
      if (!w.control)
      {
         if (!w.authored && !fw_physics_box(g->level->world, w.p, w.sz, w.tilt, false))
            goto failed;
         continue;
      }
      // Reuse the existing solid so interaction hits respect the first real obstruction.
      int k = w.control - 1;
      Id *handle = k < CONTROL_COUNT ? &g->sim->control[k] : &g->level->copies[k - CONTROL_COUNT];
      Id id = *handle = fw_entity_create(g->reg, (fw_entity_desc_t){
          .group = g->sim->group, .object = l->solid + i, .kind = ENTITY_CONTROL, .world = g->level->world,
          .collider = {.center = w.p, .dimensions = w.sz, .tilt = w.tilt, .surface_tag = w.control,
                       .report_contacts = g->map->contacts[k]}});
      if (!id.value || !fw_entity_bind_authored(g->reg, id, (fw_placement_id_t){1}, g->map->controlIds[k]) ||
          !fw_entity_set_name(g->reg, id, g->map->controlNames[k]))
         goto failed;
      for (unsigned slot = 0; slot < FW_INTERACTION_SLOTS; ++slot)
      {
         const fw_interaction_t *r = &g->map->actions[k][slot];
         if (r->action && fw_component_attach(g->reg, id, fw_interaction_schema_at(slot), r) != FW_COMPONENT_OK)
            goto failed;
      }
   }
   if (!bind_control_graphs(g))
      goto failed;
   for (int i = 0; i < 2; i++)
   {
      g->level->nav[i] = fw_nav_mesh_build(level, boxes, l->ns, (fw_nav_profile_t){i ? 2.7 : 1.8, i ? .65 : .34, .22, 43});
      if (!g->level->nav[i])
         goto failed;
   }
   for (int i = 0; i < PROPS; i++)
   {
      Furniture *f = &g->level->furn[i];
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
              .group = g->sim->group,
              .object = f,
              .kind = ENTITY_FURNITURE,
              .world = g->level->world,
              .collider = {.dynamic = true, .center = f->pos, .rigid = &rigid, .collision_layers = 1,
                           .contact_categories = CONTACT_FURNITURE}});
      if (!f->id.value || !lodge_bind_prop(g, i, f->id))
         goto failed;
      for (int k = 0; k < 2; k++)
         if (!fw_entity_attach_nav_obstacle(g->reg, f->id, g->level->nav[k]))
            goto failed;
   }
   for (int i = 0; i < MAXP; i++)
   {
      Player *p = &g->sim->m.player[i];
      if (!p->in)
         continue;
      if (!place_pawn(g, i))
         goto failed;
   }
   // A physics rebuild can keep the current inventory and attacks.
   for (int i = 0; i < DROPS; ++i)
      if (g->sim->m.loot[i].serial)
         set_drop(g, i, g->sim->m.loot[i]);
   for (int i = 0; i < FIELDS; ++i)
      if (g->sim->m.area[i].serial)
         set_area(g, i, g->sim->m.area[i]);
   for (int i = 0; i < BULLETS; ++i)
      if (g->sim->round[i].serial)
         set_round(g, i, g->sim->round[i]);
   sync_actors(g);
   sync_props(g);
   reset_routes(g, level);
   if (g->audio)
      fw_audio_configure_occlusion(g->audio, g->level->world, NULL);
   return true;

failed:
   release_world(g);
   return false;
}
void sync_props(App *g)
{
   for (int i = 0; i < PROPS; i++)
   {
      Furniture *f = &g->level->furn[i];
      fw_body_pose_t p = fw_entity_pose(g->reg, f->id, 1);
      g->sim->m.prop[i].pos = p.position;
      memcpy(g->sim->m.prop[i].q, p.rotation, sizeof(p.rotation));
      f->count = fw_body_shapes(body(g, f->id), 1, f->shape, SHAPES);
   }
   for (int i = 0; i < MAXP; i++)
      if (g->sim->pawn[i].value && g->sim->m.player[i].hp > 0 && !g->sim->m.player[i].seat)
         g->sim->m.player[i].pos = fw_entity_position(g->reg, g->sim->pawn[i]);
}
static V local(V p, const fw_shape_t *s)
{
   return v(dot(p, s->axes[0]), dot(p, s->axes[1]), dot(p, s->axes[2]));
}
// One result per ray. Shooting never depends on what a display has culled.
Hit cast(App *g, V o, V d, float range, int targets, int ignore)
{
   Hit answer = {MISS, -1, 0, range, add(o, mul(d, range)), ZERO};
   if (range <= 0 || !g->level->world)
      return answer;
   fw_box_part_t parts[ENEMIES][2];
   fw_rigid_batch_t batch[ENEMIES + MAXP];
   fw_instance_t poses[ENEMIES + MAXP];
   Id ids[ENEMIES + MAXP];
   int n = 0;
   if (targets == BOT)
      for (int i = 0; i < ENEMIES; i++)
      {
         Robot *r = &g->sim->m.enemy[i];
         if (r->hp <= 0)
            continue;
         float h = botHeight(r->kind), w = r->kind == HEAVY ? 1.26 : r->kind == BOMB ? .58 : .78;
         parts[i][0] = (fw_box_part_t){.center = up(-.12 * h), .size = {w, .76 * h, w * .8f}};
         parts[i][1] = (fw_box_part_t){.center = up(.38 * h), .size = {w * .79f, .24 * h, w * .78f}, .tag = 1};
         poses[n] = (fw_instance_t){.center = r->pos, .size = {1, 1, 1}, .yaw = -r->yaw};
         ids[n] = g->sim->botId[i];
         batch[n] = (fw_rigid_batch_t){
             .mesh = {parts[i], 2},
             .poses = &poses[n],
             .entities = &ids[n],
             .count = 1,
             .geometry = {.enable = FW_GEOMETRY_PICK, .disable = FW_GEOMETRY_VISIBLE},
             .surface_tag = i};
         n++;
      }
   if (targets == HUMAN)
      for (int i = 0; i < MAXP; i++)
      {
         Player *p = &g->sim->m.player[i];
         if (i == ignore || !p->in || !p->hp)
            continue;
         poses[n] = (fw_instance_t){.center = p->pos, .size = {.67, 1.8, .67}};
         ids[n] = g->sim->pawn[i];
         batch[n] = (fw_rigid_batch_t){
             .mesh = fw_unit_cube(),
             .poses = &poses[n],
             .entities = &ids[n],
             .count = 1,
             .geometry = {.enable = FW_GEOMETRY_PICK, .disable = FW_GEOMETRY_VISIBLE},
             .surface_tag = i};
         n++;
      }
   fw_scene_draw_t sc = {.rigid = batch, .rigid_count = n};
   fw_scene_ray_query_t q = {&sc, g->level->world, g->game->frame, {o, d, range + 1e-5f}};
   fw_scene_hit_t h;
   if (fw_scene_ray_next(&q, NULL, &h, NULL))
      answer = (Hit){
          h.kind == FW_SCENE_FIXED ? MAP : targets,
          (int)h.surface_tag,
          h.kind == FW_SCENE_BOX ? (int)h.surface.weights[0].part : 0,
          h.surface.distance,
          h.surface.point,
          h.surface.normal};
   for (int i = 0; i < PROPS; i++)
   {
      Furniture *f = &g->level->furn[i];
      V delta = sub(g->sim->m.prop[i].pos, o);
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
            return (Hit){PROP, i, 0, 0, o, ZERO};
         if (fw_pick_boxes(fw_unit_cube(), &pose, (fw_pick_ray_t){p, local(d, s), answer.dist}, &b))
            answer = (Hit){PROP, i, 0, b.distance, add(o, mul(d, b.distance)), ZERO};
      }
   }
   return answer;
}
bool clear(App *g, V a, V b)
{
   V d = sub(b, a);
   return cast(g, a, unit(d), len(d) - .045f, 0, -1).what == MISS;
}

// A peer can enter an already live world. Reuse its Fieldwork entity
// across transport outages without resetting the other players' bodies.
bool place_pawn(App *g, int i)
{
   Player *p = g->sim->m.player + i;
   V pos = p->hp ? p->pos : v(-48, -6, i);
   if (g->sim->pawn[i].value)
   {
      PlayerLinks *links = player_links(g, i);
      if (links && fw_entity_teleport(g->reg, g->sim->pawn[i], pos, &ZERO))
      {
         links->use = (fw_interaction_button_t){0};
         links->positioned = false;
         return true;
      }
      retire_player(g, i);
   }
   Id id = fw_entity_create(
       g->reg,
       (fw_entity_desc_t){
           .group = g->sim->group,
           .object = p,
           .kind = ENTITY_PLAYER,
           .world = g->level->world,
           .collider = {
               .center = pos, .dimensions = {.64, 1.8, .64}, .type = FW_COLLIDER_CHARACTER, .collision_layers = 1,
               .contact_categories = CONTACT_UPRIGHT, .normal_mask = ~0u}});
   return bind_player(g, i, id);
}
