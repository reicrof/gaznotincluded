#include "grenville.h"
#define CHECK(x)                                                                          \
   do                                                                                     \
   {                                                                                      \
      if (!(x))                                                                           \
      {                                                                                   \
         fprintf(stderr, "Check failed on tick %u, line %d: %s\n", g->sim->now, __LINE__, #x); \
         fw_game_exit(g->game, 1);                                                        \
         return;                                                                          \
      }                                                                                   \
      g->checks++;                                                                        \
   } while (0)
// Standalone math and wire checks have no game runtime to supply a level.
App *test_app(void)
{
   typedef struct { App host; Simulation sim; } Fixture;
   Fixture *f = calloc(1, sizeof *f);
   if (!f)
      return NULL;
   f->host.sim = &f->sim;
   return &f->host;
}

static bool weapon_motion_checks(void)
{
   App *app = test_app();
   if (!app)
      return false;
   Player *p = self(app);
   p->hp = 1;
   WeaponMotion *s = &app->sim->weaponMotion;
   float lag[FIELD + 1] = {0};
   bool ok = true;
   for (int id = PISTOL; id <= FIELD; id++)
   {
      p->gear[0] = equip(id);
      app->sim->yaw = PI - .01f;
      hands_tick(app, false);
      ok &= len(s->offset) == 0 && len(s->velocity) == 0;
      app->sim->yaw = -PI + .01f;
      hands_tick(app, true);
      ok &= s->offset.x < 0 && s->offset.x > -.005f;
      for (int i = 0; i < 8; i++)
      {
         app->sim->yaw += .025f;
         hands_tick(app, true);
      }
      lag[id] = -s->offset.x;
      p->kick = .15f;
      hands_tick(app, true);
      float first = s->offset.z, peak = first;
      bool rebound = false;
      for (int i = 0; i < FW_TICK_RATE; i++)
      {
         p->kick = fmaxf(0, p->kick - DT);
         hands_tick(app, true);
         peak = fmaxf(peak, s->offset.z);
         rebound |= s->offset.z < 0;
      }
      ok &= first > 0 && peak > first && peak < 1.1f && rebound && len(s->offset) < .001f;
   }
   ok &= lag[SAW] > lag[M4] && lag[M4] > lag[NINE];
   app->sim->gait[0].landing = .24f;
   hands_tick(app, true);
   ok &= s->offset.y < 0;
   p->gear[0] = equip(AXE);
   hands_tick(app, true);
   ok &= len(s->offset) == 0 && len(s->velocity) == 0;
   free(app);
   return ok;
}

// Place actors explicitly to exercise host rules independently of rendering or real-time input.
static void aim(Player *p, V target)
{
   V d = unit(sub(target, eye(p)));
   p->yaw = atan2f(d.x, -d.z);
   p->pitch = asinf(d.y);
}
static void audio_checks(App *g)
{
   CHECK(open_audio(g));
   CHECK(spatial_mode(g, true));
   guest_acoustics(g, true);
   CHECK(g->acousticWorld);
   g->sim->m.bike = (Quad){.pos = {0, .5, 21}, .speed = 9, .grounded = true, .seats = {1, 0}, .powering = true, .slip = .7f};
   sound(g);
   for (int i = 0; i < COUNT(g->motor); i++)
      CHECK(fw_audio_playing(g->audio, g->motor[i]));
   CHECK(fw_audio_playing(g->audio, g->wind) && fw_audio_playing(g->audio, g->hearth));
   CHECK(fw_audio_playing(g->audio, g->generator));
   fw_audio_playback_t generator = g->generator, motor[MOTOR_LAYERS];
   memcpy(motor, g->motor, sizeof(motor));
   int power = g->sim->m.power;
   Field saved[FIELDS];
   memcpy(saved, g->sim->m.area, sizeof(saved));
   for (int i = 0; i < FIELDS; i++)
      g->sim->m.area[i] = (Field){.type = FIRE, .time = 8, .pos = v(i - 12, 0, 2)};
   g->sim->m.power = 1;
   g->sim->m.bike.speed = 0;
   sound(g);
   CHECK(g->generator == generator && fw_audio_playing(g->audio, generator));
   CHECK(!memcmp(motor, g->motor, sizeof(motor)));
   for (int i = 0; i < FIELDS; i++)
   {
      CHECK(fw_audio_playing(g->audio, g->flames[i]));
      for (int j = 0; j < i; j++)
         CHECK(g->flames[i] != g->flames[j]);
   }
   fw_audio_playback_t fire = g->flames[1];
   g->sim->m.area[0] = (Field){0};
   g->sim->m.area[1].time = .5f;
   g->sim->m.power = 3;
   g->sim->m.bike.powering = false;
   g->sim->m.bike.speed = 12;
   sound(g);
   CHECK(g->flames[1] == fire && fw_audio_playing(g->audio, fire));
   CHECK(g->generator == generator && fw_audio_playing(g->audio, generator));
   for (int i = 0; i < MOTOR_LAYERS; ++i)
      CHECK(g->motor[i] == motor[i] && fw_audio_playing(g->audio, motor[i]));
   CHECK(fw_audio_playing(g->audio, g->wind) && fw_audio_playing(g->audio, g->hearth));
   g->sim->m.power = power;
   memcpy(g->sim->m.area, saved, sizeof(saved));
   CHECK(spatial_mode(g, false));
   guest_acoustics(g, false);
   g->sim->m.bike = (Quad){.pos = {0, .56f, 21}};
   sound(g);
   fw_audio_configure_occlusion(g->audio, g->sim->world, NULL);
   printf("All %d audio assets, HRTF, ambience layers and guest occlusion passed\n", SOUNDS);
}

static unsigned tagged(const App *g, fw_tag_t tag)
{
   fw_query_t query = fw_entities_tagged(g->reg, (fw_placement_id_t){0}, tag);
   unsigned n = 0;
   Id id;
   while (fw_query_next(&query, &id))
      ++n;
   return n;
}

static int compare_times(const void *a, const void *b)
{
   uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
   return (x > y) - (x < y);
}

static void query_cost(App *g)
{
   enum { SAMPLES = 61, LOOPS = 1024 };
   Simulation *s = g->sim;
   Id ids[PROPS];
   for (int i = 0; i < PROPS; ++i)
      ids[i] = s->furn[(17 * i) % PROPS].id;
   uint64_t reads[SAMPLES], edits[SAMPLES], sum = 0;
   unsigned chairs = tagged(g, s->chairs);
   uint64_t mark = fw_alloc_pos(g->game->level);
   for (int sample = -8; sample < SAMPLES; ++sample)
   {
      uint64_t start = fw_monotonic_ns();
      for (int j = 0; j < LOOPS; ++j)
         for (int i = 0; i < PROPS; ++i)
         {
            const Carryable *prop = fw_component_read(g->reg, ids[i], s->carryType);
            sum += prop->slot;
         }
      uint64_t mid = fw_monotonic_ns();
      for (int j = 0; j < LOOPS; ++j)
      {
         fw_query_t q = fw_entities_tagged_with(g->reg, (fw_placement_id_t){0}, s->chairs, s->carryType);
         Id id;
         while (fw_query_next(&q, &id))
         {
            Carryable *prop = fw_component_edit(g->reg, id, s->carryType);
            prop->grabbable = !prop->grabbable;
            sum += prop->grabbable;
         }
      }
      uint64_t end = fw_monotonic_ns();
      if (sample >= 0)
      {
         reads[sample] = mid - start;
         edits[sample] = end - mid;
      }
   }
   CHECK(chairs && sum == (uint64_t)(SAMPLES + 8) * LOOPS * (PROPS * (PROPS - 1) + chairs) / 2);
   CHECK(fw_alloc_pos(g->game->level) == mark);
   qsort(reads, SAMPLES, sizeof(*reads), compare_times);
   qsort(edits, SAMPLES, sizeof(*edits), compare_times);
   double count = LOOPS * PROPS;
   printf("Lodge median/p95, ID read %.2f/%.2f ns, edit %u chairs by tag %.2f/%.2f ns, level growth 0\n",
          reads[30] / count, reads[57] / count, chairs, (double)edits[30] / LOOPS, (double)edits[57] / LOOPS);
}

static void lodge_checks(App *g)
{
   Simulation *s = g->sim;
   CHECK(tagged(g, s->grid) == LAMP_COUNT + 1 && tagged(g, s->lamps) == LAMP_COUNT);
   CHECK(tagged(g, s->tags[LODGE_PROP]) == PROPS && tagged(g, s->tags[LODGE_PLAYER]) == 1);
   CHECK(tagged(g, s->tags[LODGE_ATV]) == 1 && !tagged(g, s->tags[LODGE_ROBOT]));
   for (int i = 0; i < PROPS; ++i)
   {
      const Carryable *c = carryable(g, i);
      Id source = fw_entity_find_authored(g->reg, (fw_placement_id_t){0}, g->map->furniture[i]);
      CHECK(c && c->slot == (unsigned)i && c->definition.value == source.value && c->grabbable);
      CHECK(fw_has_tag(g->reg, s->furn[i].id, s->chairs) == (s->furn[i].kind == CHAIR));
   }
   for (int i = 0; i < CONTROL_COUNT; ++i)
      CHECK(lodge_point(g, s->controls[i])->radius > 0 && len(sub(control_position(g, i), g->map->locations[i])) == 0);
   for (int i = 1; i < LODGE_KINDS; ++i)
      CHECK(s->tags[i].value && lodge_hierarchy.name(i));

   // Fill the bounded transient pools together. Exercise same-kind reuse
   // without an intervening empty snapshot or an entity leaking into the map.
   unsigned available = fw_entity_registry_available(g->reg);
   Match original = s->m;
   for (int i = 0; i < ENEMIES; ++i)
      s->m.enemy[i] = (Robot){.hp = 3, .pos = {0, .9f, 15}};
   for (int i = 0; i < DROPS; ++i)
      s->m.loot[i] = (Drop){.gear = equip(CORE), .born = ++s->m.nextObject};
   for (int i = 0; i < FIELDS; ++i)
      s->m.area[i] = (Field){.type = SMOKE, .time = 4, .born = ++s->m.nextObject};
   for (int i = 0; i < BULLETS; ++i)
   {
      s->round[i] = (Round){.left = 1, .gun = PISTOL};
      lodge_round(g, i);
   }
   lodge_sync(g);
   CHECK(tagged(g, s->tags[LODGE_DROP]) == DROPS && tagged(g, s->tags[LODGE_ZONE]) == FIELDS);
   CHECK(tagged(g, s->tags[LODGE_ROUND]) == BULLETS && tagged(g, s->tags[LODGE_ROBOT]) == ENEMIES);
   CHECK(fw_entity_registry_available(g->reg) == available - DROPS - FIELDS - BULLETS - ENEMIES);
   CHECK(interaction_radius(g, s->zoneId[0]) == 4 && fw_entity_lookup(g->reg, s->botId[0]).navigation);
   const Ballistics *shot = fw_component_read(g->reg, s->roundId[0], s->ballisticsType);
   CHECK(shot && shot->speed == item[PISTOL].speed);
   Id old = s->dropId[0], bot = s->botId[0];
   Interaction *action = fw_component_edit(g->reg, old, s->interactionType);
   action->enabled = false;
   CHECK(!interaction_radius(g, old));
   CHECK(drop_item(g, equip(CORE), ZERO, ZERO, -1, false));
   CHECK(!fw_entity_lookup(g->reg, old).object && !fw_has_tag(g->reg, old, s->tags[LODGE_DROP]));
   CHECK(s->dropId[0].value != old.value && interaction_radius(g, s->dropId[0]) > 0);
   CHECK(tagged(g, s->tags[LODGE_DROP]) == DROPS && s->botId[0].value == bot.value);
   if (getenv("GREN_ENTITY_BENCH"))
      query_cost(g);
   s->m = original;
   memset(s->round, 0, sizeof s->round);
   lodge_sync(g);
   fw_game_drain_entities(g->game);
   CHECK(!fw_entity_lookup(g->reg, bot).object && fw_entity_registry_available(g->reg) == available);
}

static void furniture_checks(App *g)
{
   Match *m = &g->sim->m, original = *m;
   Player *p = m->player, *mate = p + 1;
   p->role = ASSAULT;
   p->pos = v(0, .9, 2);
   // Switching between two nearby targets must restart the grab timer.
   fw_entity_teleport(g->reg, g->sim->furn[1].id, v(-.5, .54, .66), &ZERO);
   fw_entity_teleport(g->reg, g->sim->furn[2].id, v(.5, .54, .66), &ZERO);
   sync_props(g);
   p->pos = v(0, .9, 2);
   g->sim->cmd[0] = g->sim->cmd[1] = (Cmd){.use = 1};
   for (int i = 1; i <= 2; i++)
   {
      aim(p, add(m->prop[i].pos, up(-.05)));
      for (int j = 0; j < 8; j++)
         interact(g, 0);
      CHECK(!p->hold && p->gripTarget == i + 1);
   }
   for (int j = 0; j < 4; j++)
      interact(g, 0);
   CHECK(p->hold == 3);
   mate->pos = p->pos;
   mate->yaw = p->yaw;
   mate->pitch = p->pitch;
   for (int j = 0; j < 12; j++)
      interact(g, 1);
   CHECK(!mate->hold);
   // Publish the grab impulse before calculating the throw, as in a live tick.
   fw_physics_step(g->sim->world);
   sync_props(g);
   p->pos = v(0, .9, 2);
   p->throwTime = .45f;
   g->sim->cmd[0].actions = DROP;
   interact(g, 0);
   CHECK(!p->hold && held(p)->type == PISTOL);
   fw_physics_step(g->sim->world);
   V velocity = fw_entity_velocity(g->reg, g->sim->furn[2].id);
   printf("Chair speed %.3f\n", len(velocity));
   CHECK(len(velocity) > 2 && len(velocity) <= 8.001f);
   *m = original;
   reset_world(g);
   g->sim->cmd[0] = g->sim->cmd[1] = (Cmd){0};
}

static void vehicle_checks(App *g)
{
   Match *m = &g->sim->m, original = *m;
   Player *p = m->player;
   Quad *q = &m->bike;
   Cmd *cmd = g->sim->cmd;
   for (int i = 0; i < 60; i++)
      drive(g);
   printf("ATV y %.3f vy %.3f grounded %d\n", q->pos.y, q->vy, q->grounded);
   CHECK(q->grounded && fabsf(q->pos.y - .50f) < .015f && fabsf(q->vy) < .01f);
   p->pos = v(1.3, .92, 21);
   aim(p, q->pos);
   *cmd = (Cmd){.actions = PUSH, .toss = 1};
   interact(g, 0);
   CHECK(q->side < -3 && q->parking > 0 && q->shove > .79f && !p->throwTime);
   float sideways = q->side;
   shove(q, right(q->yaw));
   CHECK(q->side == sideways);
   for (int j = 0; j < 50; j++)
      drive(g);
   CHECK(q->grounded && !q->parking && !q->shove && q->pos.x < -.7f);
   *cmd = (Cmd){0};
   p->seat = 1;
   for (int j = 0; j < 5; j++)
   {
      float speed = ((float[]){2.4f, 2.5f, 5, 8, -5})[j];
      int dmg = ((int[]){0, 1, 2, 3, 2})[j];
      *q = (Quad){.pos = {0, .6, 21}, .speed = speed, .grounded = true, .seats = {1, 0}};
      Robot *r = m->enemy;
      *r = (Robot){.pos = {0, .92, 21 - copysignf(1.5f, speed)}, .hp = 12};
      drive(g);
      CHECK(r->hp == 12 - dmg);
      // Holding contact beyond cooldown cannot cause a second impact.
      q->cooldown[0] = 0;
      drive(g);
      CHECK(r->hp == 12 - dmg);
   }
   *q = (Quad){.pos = {0, .6, 21}, .speed = 9, .grounded = true};
   m->enemy[0] = (Robot){.pos = {0, .9, 19.5}, .hp = 3};
   drive(g);
   CHECK(m->enemy[0].hp == 3);
   *q = (Quad){.pos = {0, .6, 21}, .speed = 9, .grounded = true, .seats = {1, 0}};
   drive(g);
   CHECK(!m->enemy[0].hp && p->kills == 1 && !p->shots);
   *q = (Quad){.pos = {1.61, .6, 19}, .speed = 11, .grounded = true, .seats = {1, 0}};
   cmd->move = 1;
   for (int j = 0; j < 30; j++)
      drive(g);
   CHECK(q->pos.z > 17.84f && q->pos.z < 18.35f && !q->speed);
   *q = (Quad){.pos = {26, .6, 0}, .yaw = PI, .speed = 7, .grounded = true, .seats = {1, 0}};
   float height = 0, tilt = 0;
   bool launched = false;
   for (int j = 0; j < 97; j++)
   {
      drive(g);
      height = fmaxf(height, q->pos.y);
      tilt = fmaxf(tilt, q->pitch);
      launched |= !q->grounded && q->vy > 1;
   }
   printf("Ramp peak %.2fm pitch %.2f airborne %d z %.2f\n", height, tilt, launched, q->pos.z);
   CHECK(launched && height > 2.3f && tilt > .15f && q->pos.z > 11);
   *q = (Quad){.pos = {0, .5, 21}, .speed = 10, .grounded = true, .seats = {1, 0}};
   cmd->strafe = 1;
   for (int j = 0; j < 7; j++)
      drive(g);
   CHECK(q->powering && q->slip > 0);
   cmd->actions = JUMP;
   drive(g);
   CHECK(q->slip == 0 && !q->speed && !q->powering);
   q->pos = v(0, 4, 21);
   p->pos = seat_pos(q, 0);
   damage_player(g, 0, 10, q->pos);
   CHECK(!q->seats[0] && !p->seat && p->pos.y < 1 && p->pos.y > .78f);
   Player *mate = p + 1;
   mate->pos = add(p->pos, v(0, 0, 1.25));
   aim(mate, add(p->pos, up(-.49)));
   g->sim->cmd[1].actions = USE;
   fw_entity_teleport(g->reg, g->sim->furn[35].id, add(p->pos, v(.44, .5, 0)), &ZERO);
   sync_props(g);
   mate->pos = add(p->pos, v(0, 0, 1.25));
   interact(g, 1);
   CHECK(!p->hp);
   fw_entity_teleport(g->reg, g->sim->furn[35].id, g->sim->furn[35].pos, &ZERO);
   sync_props(g);
   mate->pos = add(p->pos, v(0, 0, 1.25));
   interact(g, 1);
   CHECK(p->hp == 3);
   // Block every landing point at once while the ATV is airborne.
   for (int j = 0; j < 12; j++)
   {
      V ring = mul(right(q->yaw + j * PI / 6), 1.68f);
      m->enemy[j] = (Robot){.hp = 3, .pos = add(v(0, .86, 21), ring)};
   }
   p->shield = 0;
   p->seat = 1;
   q->seats[0] = 1;
   p->pos = seat_pos(q, 0);
   damage_player(g, 0, 10, q->pos);
   CHECK(!p->hp && p->pos.y < 1 && p->pos.z < 10 && standing_space(g, &p->pos, 0));
   g->sim->cmd[1] = (Cmd){0};
   *m = original;
   reset_world(g);
   *cmd = (Cmd){0};
}

static void trade_checks(App *g)
{
   Match *m = &g->sim->m, original = *m;
   Player *p = m->player;
   m->balance = 40;
   p->pos = v(3.45, .91, -1);
   aim(p, control_position(g, DISPENSER));
   interact(g, 0);
   CHECK(!offer_error(m, p, AMMO));  // Support starts with one empty bonus pocket.
   CHECK(buy(g, p, AMMO) && reserve(p, held(p)) == 35);
   CHECK(offer_error(m, p, AMMO) && !buy(g, p, AMMO) && m->balance == 38);
   CHECK(offer_error(m, p, PISTOL) && !buy(g, p, PISTOL));
   CHECK(!offer_error(m, p, AK) && p->gear[2].type == EMPTY);
   send_cmd(g, (Cmd){.buy = AK});
   p->revision++;
   interact(g, 0);
   CHECK(!p->gear[2].type && m->balance == 38 && p->refused == 1);
   send_cmd(g, (Cmd){.buy = AK});
   m->balance--;
   interact(g, 0);
   CHECK(!p->gear[2].type && p->refused == 2);
   send_cmd(g, (Cmd){.buy = AK});
   interact(g, 0);
   CHECK(p->gear[2].type == AK && m->balance == 30 && m->purchases == 2);
   g->sim->cmd[0] = (Cmd){0};
   CHECK(buy(g, p, GAS) && buy(g, p, HEAL) && buy(g, p, REFILL) && !m->balance);
   held(p)->mag[0] = held(p)->mag[1] = 0;
   m->phase = WAVE;
   m->wave = m->waves;
   p->hp = 3;
   m->player[1].hp = 0;
   simulate(g);
   CHECK(m->phase == WIN && fabsf(p->hp - 4.2f) < .001f && !m->player[1].hp);
   CHECK(reserve(p, held(p)) == 28);
   simulate(g);
   CHECK(reserve(p, held(p)) == 28 && fabsf(p->hp - 4.2f) < .001f);
   *m = original;
   p->pitch = .44f;
   for (int i = 0; i < 2; i++)
   {
      p->gear[0] = equip(i ? CORE : APPLE);
      p->throwTime = .45f;
      g->sim->cmd[0].actions = DROP;
      interact(g, 0);
   }
   CHECK(m->loot[0].gear.type == APPLE && m->loot[1].gear.type == CORE);
   CHECK(m->loot[0].vel.y == m->loot[1].vel.y && fabsf(6 * m->loot[0].vel.z - m->loot[1].vel.z) < .001f);
   *m = original;
   g->sim->cmd[0] = (Cmd){0};
   CHECK(drop_item(g, equip(CORE), v(4.25, 1.3, -1), ZERO, -1, false));
   CHECK(drop_item(g, equip(CORE), v(5.95, 1.3, -1), ZERO, 0, false));
   projectiles(g);
   CHECK(!m->deposits && m->loot[0].gear.type == CORE && m->loot[1].gear.type == CORE);
   CHECK(drop_item(g, equip(CORE), v(4.2, 1.3, 1), v(0, 0, -240), 0, false));
   projectiles(g);
   CHECK(m->deposits == 1 && !m->loot[2].gear.type);
   projectiles(g);
   CHECK(m->deposits == 1);
   *m = original;
   reset_world(g);
}
static void inventory_checks(App *g)
{
   Match *m = &g->sim->m;
   Player *p = m->player, *mate = p + 1;
   Cmd *c = g->sim->cmd;
   CHECK(m->count == 2 && mate->hp == 5 && held(mate)->type == AXE);
   p->pos = v(2, .9, -12.9);
   aim(p, control_position(g, CIRCUIT_BREAKER));
   c->actions = USE;
   m->power = 1;
   interact(g, 0);
   CHECK(m->power == 2);
   p->pos = v(3, .9, -21.5);
   aim(p, control_position(g, GENERATOR_SWITCH));
   interact(g, 0);
   CHECK(m->power == 3 && m->balance == 2);
   interact(g, 0);
   CHECK(m->balance == 2);
   p->pos = v(3.45, .9, -1);
   aim(p, control_position(g, DISPENSER));
   interact(g, 0);
   CHECK(p->action == ACT_SHOP);
   CHECK(buy(g, p, FRAG));
   CHECK(!buy(g, p, SMOKE) && m->balance == 0);
   m->balance = 40;
   CHECK(buy(g, p, GAS) && !buy(g, p, GAS) && m->balance == 32);
   CHECK(buy(g, p, REFILL) && buy(g, p, HEAL));
   CHECK(m->balance == 10);
   CHECK(give(p, equip(CORE)));
   p->sel = 3;
   c->toss = 1;
   c->actions = 0;
   for (int t = 0; t < 25; t++)
      interact(g, 0);
   hands_tick(g, false);
   CHECK(g->sim->hands.toss >= .4f && !g->sim->hands.release);
   c->toss = 0;
   c->actions = DROP;
   interact(g, 0);
   hands_tick(g, true);
   CHECK(!held(p)->type && g->sim->hands.release > 0);
   for (int t = 0; t < 10; t++)
      projectiles(g);
   CHECK(m->balance == 11);
   p->pos = v(-1, .9, 2);
   mate->pos = v(0, .9, 2);
   damage_player(g, 1, 5, p->pos);
   CHECK(!mate->hp);
   aim(p, add(mate->pos, up(-.49)));
   c->actions = USE;
   interact(g, 0);
   CHECK(mate->hp == 3 && mate->shield == 2);
   damage_player(g, 1, 5, p->pos);
   CHECK(mate->hp == 3);
   V pos = v(-.5, .27, 1.38);
   CHECK(drop_item(g, equip(M4), pos, ZERO, -1, false));
   aim(p, pos);
   aim(mate, pos);
   g->sim->cmd[1].actions = USE;
   interact(g, 0);
   interact(g, 1);
   CHECK(held(p)->type == M4 && held(mate)->type == AXE && !m->loot[0].gear.type);
   // A failed drop must not consume the weapon. A successful handoff must
   // keep both the chamber and every reserve magazine, even mid-reload.
   held(p)->ammo = 7;
   held(p)->mag[0] = 11;
   Gear carried = *held(p);
   p->yaw = PI * .5f;
   p->load = .9f;
   *c = (Cmd){.actions = DROP_WEAPON};
   Drop saved[DROPS];
   memcpy(saved, m->loot, sizeof saved);
   for (int j = 0; j < DROPS; j++)
      m->loot[j].gear = equip(CORE);
   interact(g, 0);
   CHECK(!memcmp(held(p), &carried, sizeof carried) && p->load == .9f);
   memcpy(m->loot, saved, sizeof saved);
   interact(g, 0);
   Drop *gun = m->loot;
   CHECK(!held(p)->type && !p->load && !gun->armed && !gun->thrown);
   CHECK(!memcmp(&gun->gear, &carried, sizeof carried));
   for (int t = 0; t < 64; t++)
      projectiles(g);
   CHECK(gun->pos.y > 0 && gun->pos.y < .18f);
   aim(mate, gun->pos);
   aim(p, gun->pos);
   c->actions = USE;
   interact(g, 1);
   interact(g, 0);
   CHECK(!held(p)->type && !memcmp(held(mate), &carried, sizeof carried) && !gun->gear.type);
   p->pos = v(-1, .9, 20);
   aim(p, m->bike.pos);
   interact(g, 0);
   CHECK(p->seat == 1);
   m->bike.grounded = true;
   interact(g, 0);
   CHECK(!p->seat && !m->bike.seats[0]);
   p->pos = v(-1.8, .9, 2);
   p->gear[0] = equip(APPLE);
   p->hp = 3;
   p->sel = 0;
   p->cool = 0;
   hands_tick(g, true);
   CHECK(!g->sim->hands.release && g->sim->drawTime > 0);
   c->actions = DOWN;
   weapons(g, 0);
   CHECK(p->load == 2);
   c->actions = 0;
   for (int t = 0; t < 122; t++)
      weapons(g, 0);
   hands_tick(g, true);
   CHECK(p->hp == 4.5 && !p->gear[0].type && !g->sim->hands.release);
   V location = m->prop[1].pos;
   fw_body_t *b = body(g, g->sim->furn[1].id);
   CHECK(fw_body_mass(b) > 0 && fw_body_push(b, v(.18, .12, .3), add(location, up(.22))));
   CHECK(!fw_body_push(b, v(NAN, 0, 0), location));
   for (int gun = PISTOL; gun <= FIELD; gun++)
   {
      p->gear[0] = equip(gun);
      p->cool = p->kick = p->charge = p->load = 0;
      if (gun >= BENELLI)
         p->load = item[gun].reload * .5f; // Interrupt a shell insertion.
      *c = (Cmd){.actions = DOWN, .ads = 1};
      m->enemy[0] = (Robot){.pos = add(p->pos, v(0, 0, -2.8)), .hp = 12};
      int before = p->hits;
      aim(p, add(m->enemy[0].pos, up(.22)));
      int startFx = g->sim->nextFx;
      weapons(g, 0);
      CHECK(p->aim && !p->load && g->sim->nextFx >= startFx + 2);
      Effect tracer = g->sim->fx[(startFx + 1) % COUNT(g->sim->fx)];
      CHECK(tracer.kind == 1 && len(sub(tracer.a, add(eye(p), mul(look(p), .42f)))) < .00001f);
      CHECK(len(sub(unit(sub(tracer.b, tracer.a)), look(p))) < .00001f);
      if (item[gun].speed)
      {
         bool centered = false;
         for (int k = 0; k < BULLETS; k++)
         {
            Round r = g->sim->round[k];
            if (r.left > 0 && r.gun == gun && !r.owner)
               centered |= r.centered && len(sub(r.pos, tracer.a)) < .00001f && len(sub(r.dir, look(p))) < .00001f;
         }
         CHECK(centered);
      }
      projectiles(g);
      projectiles(g);
      CHECK(held(p)->ammo == item[gun].cap - 1 && p->hits == before + 1 && m->enemy[0].hp < 12);
   }
   unsigned marks = fw_decals_count(g->game->level);
   p->gear[0] = equip(PISTOL);
   p->cool = p->kick = 0;
   aim(p, v(-1.8, 0, .96));
   weapons(g, 0);
   projectiles(g);
   CHECK(fw_decals_count(g->game->level) == marks + 1);
   p->gear[0] = equip(AXE);
   p->cool = 0;
   c->fire = 1;
   c->actions = DOWN;
   m->enemy[0] = (Robot){.pos = add(p->pos, v(0, 0, -1.38)), .hp = 3};
   aim(p, m->enemy[0].pos);
   for (int t = 0; t < 44; t++)
      weapons(g, 0);
   c->fire = 0;
   c->actions = UP;
   weapons(g, 0);
   CHECK(!m->enemy[0].hp);
   m->enemy[0] = (Robot){.pos = v(-1, .91, 0), .hp = 3};
   marks = fw_decals_count(g->game->level);
   CHECK(drop_item(g, equip(FRAG), v(-1, .7, 0), ZERO, 0, true));
   for (int t = 0; t < 152; t++)
      projectiles(g);
   CHECK(!m->enemy[0].hp && p->hp == 4.5);
   CHECK(fw_decals_count(g->game->level) == marks + 1);
   for (int t = SMOKE; t <= FIRE; t++)
   {
      marks = fw_decals_count(g->game->level);
      CHECK(drop_item(g, equip(t), v(-1, .3, 0), up(-3), 0, true));
      for (int j = 0; j < 122; j++)
         projectiles(g);
      CHECK(m->area[t - SMOKE].type == t);
      CHECK(fw_decals_count(g->game->level) == marks + (t == FIRE ? 2 : 1));
   }
   // The north porch post is closer than the logical muzzle. A blocked
   // throw keeps both items, and a sighted shot must hit the near surface.
   p->pos = v(2.05f, .9f, 17.08f);
   p->pitch = p->yaw = p->cool = p->swipe = 0;
   *c = (Cmd){.actions = DOWN};
   *held(p) = equip(FRAG);
   held(p)->n = 2;
   hands_tick(g, false);
   weapons(g, 0);
   hands_tick(g, true);
   CHECK(held(p)->n == 2 && !g->sim->hands.release);
   *held(p) = equip(PISTOL);
   c->ads = 1;
   marks = fw_decals_count(g->game->level);
   weapons(g, 0);
   CHECK(p->aim && fw_decals_count(g->game->level) == marks + 1);
   p->pos = v(-1.8f, .9f, 2);
   p->cool = 0;
   *held(p) = equip(FRAG);
   held(p)->n = 2;
   hands_tick(g, false);
   weapons(g, 0);
   hands_tick(g, true);
   CHECK(held(p)->n == 1 && g->sim->hands.release > 0);
   printf("Host rules, all twelve weapons, axe, grenade fields and recovery passed\n");
}

static void advance_enemies(App *g, int ticks)
{
   for (int t = 0; t < ticks; t++)
   {
      g->sim->m.ticks++;
      enemies(g);
   }
}

static void enemy_checks(App *g)
{
   Match original = g->sim->m;
   Match *m = &g->sim->m;
   Player *p = m->player, *mate = p + 1;
   Robot *r = m->enemy;
   // The closer survivor is behind the west wall. A visible survivor
   // stepping behind cover or deploying smoke must cancel the charge.
   p->pos = v(-8.4, .9, -3);
   mate->pos = v(0, .9, -3);
   *r = (Robot){.kind = LASER, .hp = 3, .pos = {-5, .9, -3}};
   advance_enemies(g, 1);
   CHECK(r->target == 1 && r->timer > 0);
   mate->pos = v(-8.4, .9, -2);
   advance_enemies(g, 1);
   CHECK(!r->timer && mate->hp == 5);
   mate->pos = v(0, .9, -3);
   advance_enemies(g, 1);
   CHECK(r->timer > 0);
   m->area[0] = (Field){v(-2, .9, -3), 10, SMOKE, 0, 0};
   lodge_sync(g);
   advance_enemies(g, 18);
   CHECK(!r->timer && mate->hp == 5);
   m->area[0] = (Field){0};
   lodge_sync(g);
   advance_enemies(g, 18);
   CHECK(r->timer > 0 && mate->hp == 5);
   advance_enemies(g, 1);
   CHECK(mate->hp == 4 && r->rest > 1.19f);
   CHECK(g->sim->fx[(g->sim->nextFx - 1) % COUNT(g->sim->fx)].kind == 3);

   // A center ray fits beside the post but the beam edge would hit it.
   // Reposition instead of repeatedly firing into the same doorway.
   *r = (Robot){.kind = LASER, .hp = 3, .pos = {1.51, .9, 16}};
   mate->pos = v(1.51, .9, 14);
   p->pos = v(-16, .9, -12);
   CHECK(clear(g, r->pos, mate->pos));
   advance_enemies(g, 1);
   CHECK(!r->timer && r->navigating);

   // Heavy facing stays fixed. The original victim can dodge and a
   // replacement inside the cone receives the committed attack.
   p->pos = v(0, .9, -1.5);
   mate->pos = v(0, .9, 1.5);
   mate->shield = 0;
   *r = (Robot){.kind = HEAVY, .hp = 12, .pos = {0, 1.35, 0}};
   advance_enemies(g, 1);
   CHECK(r->timer > 0 && r->target == 0);
   p->pos = v(1.4, .9, 0);
   mate->pos = v(0, .9, -1.5);
   advance_enemies(g, 47);
   CHECK(r->timer > 0 && fabsf(r->yaw) < .001 && mate->hp == 4);
   advance_enemies(g, 1);
   CHECK(mate->hp == 2 && p->hp == 6 && r->rest > 1.39f);

   // A kill disarms a fuse. An armed runner that loses its target still
   // detonates once. The pillar protects the other player.
   *r = (Robot){.kind = BOMB, .hp = 2, .pos = {0, .675, 0}};
   advance_enemies(g, 1);
   CHECK(r->timer > 0);
   damage_bot(g, 0, 2, 0);
   advance_enemies(g, 40);
   CHECK(p->hp == 6 && p->kills == 1 && m->loot[0].gear.type == CORE);
   *r = (Robot){.kind = BOMB, .hp = 2, .pos = {1.3, .675, 16.68}};
   p->pos = v(.2, .9, 16.68);
   mate->pos = v(2.9, .9, 16.68);
   mate->shield = 0;
   advance_enemies(g, 1);
   CHECK(r->timer > 0);
   p->pos = v(-1.4, .9, 16.68);
   m->area[0] = (Field){p->pos, 10, SMOKE, 0, 0};
   lodge_sync(g);
   advance_enemies(g, 39);
   CHECK(!r->hp && p->hp == 4 && mate->hp == 2 && p->kills == 1 && m->loot[1].gear.type == CORE);
   m->area[0] = (Field){0};
   lodge_sync(g);

   // Nine pellets share one damage cap. Recoil takes 15 ticks along
   // the complete shot vector, truncating against wood even at 50 m/s.
   mate->in = 0;
   p->pos = v(0, 1.65, -2);
   p->shield = 0;
   *r = (Robot){.kind = DRONE, .hp = 3, .pos = {0, 1.65, 0}};
   advance_enemies(g, 33);
   CHECK(r->timer > 0 && p->hp == 4);
   int before = g->sim->nextFx;
   advance_enemies(g, 1);
   CHECK(p->hp == 2 && g->sim->nextFx - before == 10 && r->pos.z == 0);
   advance_enemies(g, 1);
   CHECK(r->pos.z > .82 && r->pos.z < .84);
   advance_enemies(g, 14);
   CHECK(fabsf(r->pos.z - 12.5f) < .002f);
   advance_enemies(g, 1);
   CHECK(fabsf(r->pos.z - 12.5f) < .002f);
   r->pos = v(4, 1.65, 13);
   r->rest = 1.5f;
   r->recoil = unit(v(0, .15, 1));
   advance_enemies(g, 15);
   CHECK(r->pos.z > 14.5f && r->pos.z < 14.53f && r->pos.y > 1.85 && !len(r->recoil));

   r->pos = v(0, 1.65, 0);
   r->recoil = up(1);
   r->rest = 1.5f;
   advance_enemies(g, 15);
   CHECK(r->pos.y > 8 && r->pos.y < 9 && !len(r->recoil));
   r->pos = v(0, 1.65, 15);
   r->recoil = up(1);
   r->rest = 1.5f;
   advance_enemies(g, 15);
   CHECK(fabsf(r->pos.y - 2.9f) < .001f && !len(r->recoil));

   // Park three drones against the east limit with unreachable goals.
   // Two searches fit per tick. The third must get a turn on the next tick.
   for (int i = 0; i < 3; i++)
      m->enemy[i] = (Robot){.kind = DRONE, .hp = 3, .pos = {43.5, 1.65, 2 * i}};
   for (int t = 0; t < 2; t++)
   {
      m->ticks++;
      paths(g);
      for (int i = 0; i < 3; i++)
         pursue(g, m->enemy + i, v(46, 1.65, 2 * i), 2.4f);
   }
   for (int i = 0; i < 3; i++)
      CHECK(m->enemy[i].retry > m->ticks);
   memset(m->enemy, 0, sizeof m->enemy);

   // The south window admits a drone and excludes a ground unit.
   *r = (Robot){.kind = DRONE, .hp = 3, .pos = {12, 1.65, 18}};
   V goal = v(12, .9, 12);
   for (int i = 0; i < 130; i++)
   {
      paths(g);
      pursue(g, r, goal, 2.4f);
   }
   CHECK(r->pos.z < 14);
   *r = (Robot){.kind = WALK, .hp = 3, .pos = {12, .9, 18}};
   for (int i = 0; i < 130; i++)
   {
      paths(g);
      pursue(g, r, goal, 2.4f);
   }
   CHECK(r->pos.z > 15.45f);

   // Changing goals discards an unfinished recovery detour.
   r->waypoint = v(11, .9, 18);
   r->repath = m->ticks + 480;
   r->goal = goal;
   pursue(g, r, v(2, .9, 9), 1.6f);
   CHECK(!r->waypoint.y && r->goal.x == 2);

   // Let an actual table settle across the south opening. A walker
   // must make it around the lodge to the remaining north entrance.
   fw_entity_teleport(g->reg, g->sim->furn[0].id, v(0, .42, 15), &ZERO);
   sync_props(g);
   for (int i = 0; i < 45; i++)
      paths(g);
   *r = (Robot){.kind = WALK, .hp = 3, .pos = {0, .9, 19}};
   goal = v(0, .9, 0);
   bool north = false;
   for (int i = 0; i < 4200 && len(sub(r->pos, goal)) > 1; i++)
   {
      m->ticks++;
      paths(g);
      pursue(g, r, goal, 1.6f);
      if (r->pos.z < -15)
         north = true;
   }
   printf(
       "Barricade detour ended at %.2f, %.2f via north %d status %d\n",
       r->pos.x,
       r->pos.z,
       north,
       fw_nav_status(bot_agent(g, 0)));
   CHECK(north && len(sub(r->pos, goal)) <= 1);
   // Barricade the other door too. An approach from off-axis has to
   // reach a real opening and apply force to the furniture.
   fw_entity_teleport(g->reg, g->sim->furn[5].id, v(0, .42, -15), &ZERO);
   sync_props(g);
   for (int i = 0; i < 45; i++)
      paths(g);
   *r = (Robot){.kind = HEAVY, .hp = 12, .pos = {5, 1.35, 20}};
   int contact = g->sim->nextFx;
   for (int i = 0; i < 1100 && g->sim->nextFx == contact; i++)
   {
      m->ticks++;
      paths(g);
      pursue(g, r, goal, 1);
   }
   CHECK(g->sim->nextFx > contact && r->pos.z > 15.5f && fabsf(r->pos.x) < 1.2f);
   fw_entity_teleport(g->reg, g->sim->furn[5].id, g->sim->furn[5].pos, &ZERO);
   fw_entity_teleport(g->reg, g->sim->furn[0].id, g->sim->furn[0].pos, &ZERO);
   sync_props(g);
   *r = (Robot){.kind = HEAVY, .hp = 12, .pos = {0, 1.35, 19}};
   for (int i = 0; i < 360; i++)
   {
      m->ticks++;
      paths(g);
      pursue(g, r, goal, 1);
   }
   CHECK(r->pos.z < 14);
   *m = original;
   reset_world(g);
   printf("Enemy target selection, cover, attack timing, flight and barricades passed\n");
}

// Drive every approach in the large layout into a firing lane. This
// isolates route failures from ammunition, damage and aim.
static bool siege_check(App *g)
{
   Match *m = &g->sim->m;
   m->debug = 0;
   build_lodge(g, 10);
   reset_world(g);
   for (int w = 4; w <= 5; w++)
   {
      m->phase = BREAK;
      m->wave = w - 1;
      begin_wave(g);
      int n = left(g);
      for (int tick = 0; tick < 4500 && left(g); tick++)
      {
         m->ticks++;
         paths(g);
         for (int i = 0; i < n; i++)
         {
            Robot *r = m->enemy + i;
            if (!r->hp)
               continue;
            V goal = ZERO;
            float best = 1e6;
            for (int j = 0; j < MAXP; j++)
            {
               V d = sub(r->pos, m->player[j].pos);
               if (len(d) < best)
               {
                  best = len(d);
                  goal = m->player[j].pos;
               }
            }
            V head = add(r->pos, up(.35f * botHeight(r->kind)));
            if (best < 14 && clear(g, add(goal, up(.62f)), head))
               r->hp = 0;
            else
               pursue(g, r, goal, r->kind == HEAVY ? 1 : r->kind == DRONE ? 2.4f : 1.6f);
         }
      }
      for (int i = 0; i < n; i++)
      {
         Robot *r = m->enemy + i;
         if (r->hp)
            fprintf(
                stderr,
                "Stalled in wave %d: #%d type %d at %.3f %.3f %.3f nav %d goal %.2f %.2f\n",
                w,
                i,
                r->kind,
                r->pos.x,
                r->pos.y,
                r->pos.z,
                fw_nav_status(bot_agent(g, i)),
                r->goal.x,
                r->goal.z);
      }
      if (left(g))
         return false;
   }
   return true;
}

void test_tick(App *g)
{
   Match *m = &g->sim->m;
   Player *p = m->player;
   if (g->testStart)
   {
      switch (g->sim->now - g->testStart)
      {
         case 1:
            m->player[1] = (Player){.in = 1, .joined = 1, .ready = 1};
            g->sim->local.role = SUPPORT;
            g->sim->local.actions = GO;
            break;
         case 3:
            furniture_checks(g);
            vehicle_checks(g);
            trade_checks(g);
            enemy_checks(g);
            inventory_checks(g);
            break;
         case 4:
            CHECK(len(fw_body_velocity_at(body(g, g->sim->furn[1].id), m->prop[1].pos)) > .01f);
            m->phase = LOSS;
            g->sim->local.actions = STOP;
            break;
         case 5:
            CHECK(m->phase == LOBBY && !g->sim->world);
            m->player[1] = (Player){0};
            g->sim->local.actions = FREE | TOOL;
            break;
         case 6:
            CHECK(m->debug && m->bots == 1);
            m->bots = 9;
            g->sim->local.actions = GO;
            break;
         case 7:
            CHECK(m->count == 10 && m->bots == 9 && g->sim->lodge.doors == 4 && g->sim->lodge.windows == 6);
            g->sim->debugCmd = 1;
            break;
         case 8:
            damage_player(g, 0, 99, ZERO);
            CHECK(p->hp == 6);
            g->sim->debugCmd = 3;
            break;
         case 9:
            CHECK(m->phase == WAVE && left(g) == 20);
            break;
         case 210:
         {
            int shots = 0;
            for (int i = 1; i < MAXP; i++)
               shots += m->player[i].shots;
            CHECK(shots > 0);
            CHECK(siege_check(g));
            printf("Nine computer teammates fired %d shots. PASS %d checks\n", shots, g->checks);
            fw_game_exit(g->game, 0);
            break;
         }
      }
      return;
   }
   switch (g->sim->now)
   {
      case 1:
      {
         CHECK(network_checks(g->map));
         CHECK(weapon_motion_checks());
         CHECK(check_sights());
         for (int library = 0; library < 2; library++)
         {
            FILE *f = fopen(library ? "assets/equipment.glb" : "assets/grenville.glb", "rb");
            CHECK(f);
            fseek(f, 0, SEEK_END);
            long n = ftell(f);
            rewind(f);
            void *data = malloc(n);
            CHECK(data && fread(data, 1, n, f) == (size_t)n);
            fclose(f);
            unsigned count;
            const fw_part_colliders_t *parts;
            const char *err = fw_part_decode_colliders(data, n, g->game->frame, &parts, &count);
            if (err)
               fprintf(stderr, "%s\n", err);
            CHECK(!err && count == (library ? 10 : 59));
            free(data);
            printf("Decoded %u parts\n", count);
         }
         for (int i = 1; i <= 10; i++)
         {
            build_lodge(g, i);
            CHECK(g->sim->lodge.doors == (i <= 3 ? 2 : i <= 6 ? 3 : 4));
         }
         for (int i = 1; i <= FIELD; i++)
         {
            Gear w = equip(i);
            CHECK(reserve(p, &w) > 0);
            w.ammo--;
            reload_done(p, &w);
            CHECK(w.ammo == item[i].cap);
         }
         g->sim->local.actions = GO;
         g->sim->local.waves = 2;
         break;
      }
      case 2:
         CHECK(g->sim->world && m->phase == PREP && p->hp == 6 && held(p)->type == PISTOL);
         lodge_checks(g);
         const char *driver = getenv("SDL_AUDIODRIVER");
         if (driver && !strcmp(driver, "dummy"))
            audio_checks(g);
         printf("Lodge %d walls, %d boxes, %d meshes\n", g->sim->lodge.ns, g->sim->lodge.n, g->sim->lodge.nm);
         for (int sign = -1; sign <= 1; sign += 2)
         {
            CHECK(clear(g, v(0, 1.43, sign * 18.2), v(0, 1.43, sign * 14.2)));
            for (int side = -1; side <= 1; side += 2)
               for (int j = 0; j < 5; j++)
               {
                  float x = side * ((float[]){2.05, 6.41, 9.92, 14.12, 17.62})[j];
                  V d = v(0, 0, -sign);
                  Hit timber = cast(g, v(x, 1.4f, sign * 18.2f), d, 2, 0, -1);
                  Hit stone = cast(g, v(x, .23f, sign * 18.2f), d, 2, 0, -1);
                  CHECK(timber.what == MAP && fabsf(timber.dist - 1.35f) < .025f);
                  CHECK(stone.what == MAP && fabsf(stone.dist - 1.24f) < .025f);
               }
         }
         g->opts.headless = false;
         visuals_tick(g);
         unsigned flakes = fw_particles_count(g->game->level);
         burst_fx(g, (Effect){.kind = 4});
         g->opts.headless = true;
         CHECK(flakes > 0);
         CHECK(fw_particles_count(g->game->level) >= flakes + 109);

         break;
      case 20:
         CHECK(p->pos.y > .84 && p->pos.y < 1);
         g->sim->local.actions = JUMP;
         break;
      case 40:
         printf("Jump y %.3f\n", p->pos.y);
         CHECK(p->pos.y > 1.55);
         break;
      case 64:
         fw_entity_teleport(g->reg, g->sim->pawn[0], v(2.05, .92, 18.6), &ZERO);
         g->sim->keys[FW_KEY_W] = true;
         break;
      case 90:
         printf("Porch collision z %.3f\n", p->pos.z);
         CHECK(p->pos.z > 17.09 && p->pos.z < 17.45);
         CHECK(g->sim->gait[0].stride > 0);
         g->sim->keys[FW_KEY_W] = false;
         fw_entity_teleport(g->reg, g->sim->pawn[0], v(-1.8, .92, 2), &ZERO);
         break;
      case 100:
      {
         begin_wave(g);
         CHECK(left(g) == 2);
         m->enemy[0].pos = add(p->pos, v(0, 0, -4));
         Hit h = cast(g, eye(p), look(p), 12, BOT, -1);
         CHECK(h.what == BOT && h.part);
         g->sim->local.actions = DOWN;
         break;
      }
      case 104:
         CHECK(p->shots == 1 && p->hits == 1 && p->kills == 1);
         g->sim->local.actions = RELOAD;
         break;
      case 205:
         CHECK(held(p)->ammo == 7 && reserve(p, held(p)) == 27);
         damage_bot(g, 1, 12, 0);
         break;
      case 206:
         CHECK(m->phase == BREAK && !tagged(g, g->sim->tags[LODGE_ROBOT]));
         m->clock = 1;
         break;
      case 207:
         CHECK(m->wave == 2 && left(g) == 4);
         break;
      case 310:
         CHECK(m->power == 1 && !g->sim->powered && m->powerTick == 300);
         for (int i = 0; i < 4; i++)
            damage_bot(g, i, 12, 0);
         break;
      case 311:
         CHECK(m->phase == WIN);
         g->sim->local.actions = STOP;
         break;
      case 312:
         CHECK(!g->sim->world && m->phase == LOBBY);
         g->sim->local.role = ENGINEER;
         g->sim->local.actions = GO;
         break;
      case 315:
         CHECK(held(p)->type == FIELD && m->run == 2);
         damage_player(g, 0, 6, ZERO);
         break;
      case 316:
         CHECK(m->phase == LOSS);
         g->sim->local.actions = STOP;
         break;
      case 317:
         g->sim->local.actions = GO;
         break;
      case 318:
         begin_wave(g);
         break;
      default:
         if (g->sim->now > 318 && m->phase == LOSS)
         {
            printf("Contact robots reached the spawn and knocked out the player in %.1fs\n", m->ticks * DT);
            CHECK(m->ticks > 420);
            g->sim->local.actions = STOP;
            g->testStart = g->sim->now;
         }
         else if (g->sim->now > 318 && !(g->sim->now % 600))
         {
            printf(
                "tick %d HP %.1f bot positions %.1f, %.1f and %.1f, %.1f\n",
                g->sim->now,
                p->hp,
                m->enemy[0].pos.x,
                m->enemy[0].pos.z,
                m->enemy[1].pos.x,
                m->enemy[1].pos.z);
            CHECK(g->sim->now < 3600);
         }
         break;
   }
}

// A stationary marksman uses the same trigger and reload commands as a human.
// The test accelerates breaks and replenishes supplies between waves.
void defense_check(App *g)
{
   Match *m = &g->sim->m;
   Player *p = &m->player[0];
   if (m->phase == LOBBY)
   {
      g->sim->local.actions = GO;
      return;
   }
   if (m->phase == WIN)
   {
      printf("Five waves complete with %d kills from %d shots.\n", p->kills, p->shots);
      fw_game_exit(g->game, 0);
      return;
   }
   if (m->phase == LOSS || g->sim->now - g->testStart > 5000)
   {
      fprintf(stderr, "Wave %d failed at %.1fs, HP %.2f\n", m->wave, m->ticks * DT, p->hp);
      for (int i = 0; i < ENEMIES; i++)
         if (m->enemy[i].hp)
         {
            Robot *r = &m->enemy[i];
            fprintf(
                stderr,
                "Unit %d type %d at %.2f %.2f %.2f nav %d\n",
                i,
                r->kind,
                r->pos.x,
                r->pos.y,
                r->pos.z,
                fw_nav_status(bot_agent(g, i)));
         }
      fw_game_exit(g->game, 1);
      return;
   }
   if (m->phase == PREP || m->phase == BREAK)
   {
      g->testStart = g->sim->now;
      printf("Starting wave %d with %d kills at tick %u\n", m->wave + 1, p->kills, m->ticks);
      refill(p, false);
      m->clock = 1;
      return;
   }
   if (!held(p)->ammo)
   {
      g->sim->local.actions = RELOAD;
      return;
   }
   V o = eye(p);
   float best = 1e6;
   for (int i = 0; i < ENEMIES; i++)
   {
      Robot *r = &m->enemy[i];
      if (!r->hp)
         continue;
      V pos = add(r->pos, up(botHeight(r->kind) * .35f)), dir = sub(pos, o);
      float dist = len(dir);
      if (dist >= best || !clear(g, o, pos))
         continue;
      best = dist;
      g->sim->yaw = atan2f(dir.x, -dir.z);
      g->sim->pitch = asinf(dir.y / dist);
   }
   if (best < 28)
      g->sim->local.actions = DOWN;
}

// Two real networked runs. The fixture positions the party, shortens breaks
// and stocks magazines. Every robot in the first run dies from normal gameplay.
static void face(App *g, V target)
{
   Player p = *self(g);
   aim(&p, target);
   g->sim->yaw = p.yaw;
   g->sim->pitch = p.pitch;
}

// The Python fixture starts peers after the host has begun combat and
// drops traffic until Fieldwork reports the two connection losses.
void continuity_check(App *g)
{
   Match *m = &g->sim->m;
   Player *p = m->player + 1, *fresh = p + 1;
   CHECK(g->sim->now < 3600);
   if (g->guest)
   {
      if (g->testStart)
      {
         unsigned t = g->sim->now - g->testStart;
         if (g->sim->me == 2 && t == 35)
         {
            g->sim->keys[FW_KEY_Q] = false;
            g->sim->local.actions = DROP;
         }
         if (t > 70)
         {
            CHECK(held(self(g))->type == (g->sim->me == 1 ? EMPTY : PISTOL) && m->bike.pos.x > 2.f);
            fw_game_exit(g->game, 0);
         }
         return;
      }
      if (!g->connected)
         return;
      CHECK(m->count == 1 && g->sim->lodge.doors == 2);
      if (g->sim->me == 1 && m->phase == WAVE && p->hp && !g->coopSteps)
      {
         g->sim->local.actions |= DOWN;
         g->coopSteps = 1;
      }
      if (m->phase == BREAK && fresh->in && p->in && p->hp == 6 && fresh->hp == 6)
      {
         Player *local = self(g);
         CHECK(local->role == SUPPORT && held(local)->type == PISTOL);
         CHECK(local->shots == (g->sim->me == 1) && local->kills == (g->sim->me == 1));
         CHECK(held(local)->ammo == (g->sim->me == 1 ? 6 : 7));
         CHECK((local->gear[2].type == APPLE) == (g->sim->me == 1));
         if (g->sim->me == 1)
         {
            face(g, m->player[0].pos);
            event(g->game, &(fw_game_event_t){.type = FW_GAME_KEY_DOWN, .key = FW_KEY_G});
            event(g->game, &(fw_game_event_t){.type = FW_GAME_KEY_UP, .key = FW_KEY_G});
         }
         else
         {
            face(g, m->bike.pos);
            g->sim->local.actions = PUSH;
            g->sim->keys[FW_KEY_Q] = true;
         }
         printf("Result continuity wave=1 players=3 resumed=1 fresh=1\n");
         g->testStart = g->sim->now;
      }
      return;
   }
   if (m->phase == LOBBY)
   {
      g->sim->local.actions = GO;
      return;
   }
   if (m->phase == PREP)
   {
      m->invulnerable = 1;
      begin_wave(g);
      printf("Waiting for late player\n");
      return;
   }
   switch (g->coopSteps)
   {
      case 0:
         if (!p->in)
            break;
         CHECK(!p->hp && !p->kills && m->count == 1 && left(g) == 2);
         face(g, add(p->pos, up(-.49f)));
         g->sim->local.actions = USE;
         g->coopSteps++;
         break;
      case 1:
         CHECK(p->hp == 3);
         if (!p->shots)
            break;
         CHECK(give(p, equip(APPLE)));
         damage_bot(g, 0, 12, 1);
         printf("Interrupt wave connection\n");
         g->coopSteps++;
         break;
      case 2:
      case 5:
         if (!p->in)
         {
            CHECK(!p->seat && !p->hold && g->peers[1]);
            printf("Reservation %d active\n", g->coopSteps == 2 ? 1 : 2);
            g->coopSteps++;
         }
         break;
      case 3:
         if (!p->in)
            break;
         CHECK(!p->hp && p->kills == 1 && p->shots == 1 && held(p)->ammo == 6 && p->gear[2].type == APPLE);
         face(g, add(p->pos, up(-.49f)));
         g->sim->local.actions = USE;
         g->coopSteps++;
         break;
      case 4:
         CHECK(p->hp == 3);
         if (m->phase == WAVE)
            damage_bot(g, 1, 12, 0);
         else if (m->clock < 3570)
         {
            printf("Interrupt break connection\n");
            g->coopSteps++;
         }
         break;
      case 6:
         if (!p->in)
            break;
         CHECK(p->hp == 6 && held(p)->ammo == 6 && p->kills == 1 && p->gear[2].type == APPLE);
         printf("Waiting for intermission player\n");
         g->coopSteps++;
         break;
      case 7:
         if (!fresh->in)
            break;
         m->bike = (Quad){.pos = {1.28f, .60f, 2.0f}, .grounded = true};
         // Make room for the returning guest's partially spent pistol.
         m->player[0].gear[0] = equip(AXE);
         CHECK(fresh->hp == 6 && held(fresh)->ammo == 7 && !fresh->kills && !fresh->gear[2].type);
         printf("Result continuity wave=1 players=3 resumed=1 fresh=1\n");
         g->testStart = g->sim->now;
         g->coopSteps++;
         break;
      case 8:
         for (int i = 0; i < DROPS; i++)
            if (m->loot[i].gear.type == PISTOL && m->loot[i].pos.y < .18f)
            {
               CHECK(!held(p)->type && m->loot[i].gear.ammo == 6);
               face(g, m->loot[i].pos);
               g->sim->local.actions = USE;
               g->coopSteps++;
               break;
            }
         CHECK(g->sim->now - g->testStart < 100);
         break;
      default:
         if (g->sim->now - g->testStart > 100)
         {
            CHECK(held(self(g))->type == PISTOL && held(self(g))->ammo == 6);
            printf("Host picked up the guest's six-round pistol\n");
            CHECK(m->bike.pos.x > 2 && held(fresh)->type == PISTOL);
            printf("Guest ATV shove preserved inventory\n");
            fw_game_exit(g->game, 0);
         }
   }
}

void coop_check(App *g)
{
   Match *m = &g->sim->m;
   Player *p = self(g);
   unsigned t = m->ticks;
   if (!g->guest && m->phase == WAVE && t % 900 == 0 && left(g) <= 3)
      for (int j = 0; j < ENEMIES; j++)
      {
         Robot *r = m->enemy + j;
         if (r->hp)
            printf(
                "Wave %d tick %u, remaining unit %d kind %d at %.2f %.2f %.2f nav %d\n",
                m->wave,
                t,
                j,
                r->kind,
                r->pos.x,
                r->pos.y,
                r->pos.z,
                fw_nav_status(bot_agent(g, j)));
      }
   if (g->sim->now > 24000)
   {
      fprintf(stderr, "Co-op timeout in run %u wave %d with %d enemies\n", m->run, m->wave, left(g));
      fw_game_exit(g->game, 8);
      return;
   }
   if (g->guest && !g->connected)
      return;
   if (!m->phase)
   {
      if (g->guest)
      {
         if (!p->ready && g->readyRun != m->run + 1)
         {
            g->sim->local.actions |= READY;
            g->readyRun = m->run + 1;
         }
      }
      else
      {
         const char *code = fw_net_room_name(g->net);
         if (*code && !g->testStart)
         {
            printf("Room %s\n", code);
            g->testStart = g->sim->now;
         }
         int n = 0;
         for (int i = 1; i < MAXP; i++)
            n += m->player[i].in && m->player[i].ready;
         if (n == g->opts.clients)
            g->sim->local.actions |= GO;
      }
      return;
   }
   CHECK(m->count == g->opts.clients + 1);
   if (m->phase == WIN || m->phase == LOSS)
   {
      CHECK(m->run == 1 ? m->phase == WIN && m->wave == 5 : m->phase == LOSS);
      if (!g->testStart)
      {
         g->testStart = g->sim->now;
         int kills = 0, shots = 0;
         for (int i = 0; i < MAXP; i++)
         {
            kills += m->player[i].kills;
            shots += m->player[i].shots;
         }
         printf(
             "Result run=%u wave=%d players=%d kills=%d shots=%d balance=%d\n",
             m->run,
             m->wave,
             m->count,
             kills,
             shots,
             m->balance);
         if (m->run == 1)
         {
            CHECK(shots && kills && m->balance == 2);
            if (g->guest)
               CHECK(g->mp.ackSamples && g->mp.prediction.feedbackCount);
         }
         else
         {
            CHECK(!kills && !shots && !m->balance);
            if (g->guest)
               fw_game_exit(g->game, 0);
         }
      }
      if (!g->guest && g->sim->now - g->testStart > 75)
      {
         if (m->run == 1)
            g->sim->local.actions |= STOP;
         else
            fw_game_exit(g->game, 0);
         g->testStart = 0;
      }
      return;
   }
   g->testStart = 0;
   if (m->run == 2)
   {
      CHECK(!p->shots && !m->balance);
      if (g->guest)
         g->sim->keys[FW_KEY_W] = t >= 10 && t < 32;
      if (!g->guest && t == 80)
      {
         CHECK(m->player[1].pos.z < 1.5f);
         printf("Second run guest movement confirmed\n");
      }
      if (!g->guest && t == 90)
         for (int i = 0; i < MAXP; i++)
            damage_player(g, i, 20, ZERO);
      return;
   }
   if (m->phase == PREP)
   {
      if (!g->guest)
      {
         if (t == 3)
         {
            m->balance = 4;
            fw_entity_teleport(g->reg, g->sim->pawn[0], v(2.25, .91, -1), &ZERO);
            fw_entity_teleport(g->reg, g->sim->pawn[1], v(3.45, .91, -1), &ZERO);
         }
         if (t == 65)
         {
            CHECK(m->balance == 2 && m->player[1].gear[2].type == FRAG);
            damage_player(g, 0, 20, ZERO);
         }
         if (t == 130)
         {
            CHECK(p->hp == 3);
            fw_entity_teleport(g->reg, g->sim->furn[1].id, v(3.45, .51, -2.34), &ZERO);
         }
         // Observe the actual impact, independent of friction or the chair settling.
         if (t > 140 && m->player[1].shots)
            for (int j = 0; j < COUNT(g->sim->fx); j++)
               if (g->sim->fx[j].kind == 2 && len(sub(g->sim->fx[j].a, m->prop[1].pos)) < .65f)
                  g->coopSteps |= 8;
         if (t == 215)
         {
            CHECK(m->player[1].shots == 1);
            CHECK(g->coopSteps & 8);
            fw_entity_teleport(g->reg, g->sim->furn[1].id, g->sim->furn[1].pos, &ZERO);
            fw_entity_teleport(g->reg, g->sim->pawn[0], v(-1.8, .91, 2), &ZERO);
            fw_entity_teleport(g->reg, g->sim->pawn[1], v(-.87, .91, 2), &ZERO);
            printf("Guest purchase, revive and chair shot passed\n");
            m->clock = 1;
         }
      }
      else if (g->sim->me == 1)
      {
         if (t >= 20 && t < 65 && !(g->coopSteps & 1))
         {
            face(g, control_position(g, DISPENSER));
            g->sim->local.buy = FRAG;
            g->coopSteps |= 1;
         }
         if (t >= 80 && t < 130 && !(g->coopSteps & 2))
         {
            face(g, add(m->player[0].pos, up(-.49)));
            g->sim->local.actions |= USE;
            g->coopSteps |= 2;
         }
         if (t >= 165 && !(g->coopSteps & 4))
         {
            CHECK(m->balance == 2 && m->player[0].hp == 3 && m->prop[1].pos.x > 3);
            face(g, add(m->prop[1].pos, up(-.04)));
            g->sim->local.actions |= DOWN;
            g->coopSteps |= 4;
         }
      }
      return;
   }
   if (m->phase == BREAK)
   {
      if (!g->guest && m->clock < 3570)
      {
         printf("Finished wave %d at tick %u\n", m->wave, t);
         for (int i = 0; i < MAXP; i++)
            if (m->player[i].in)
               refill(m->player + i, false);
         m->clock = 1;
      }
      return;
   }
   if (!p->hp)
      return;
   if (!held(p)->ammo)
   {
      if (!p->load && g->sim->now % 12 == 0)
         g->sim->local.actions |= RELOAD;
      return;
   }
   float best = g->guest ? 14 : 30;
   int pick = -1;
   for (int i = 0; i < ENEMIES; i++)
   {
      Robot *r = m->enemy + i;
      if (!r->hp)
         continue;
      V pos = add(r->pos, up(botHeight(r->kind) * .35f));
      float d = len(sub(pos, eye(p)));
      if (d < best && (g->guest || clear(g, eye(p), pos)))
      {
         pick = i;
         best = d;
         face(g, pos);
      }
   }
   if (pick >= 0 && g->sim->now % 16 == 0)
      g->sim->local.actions |= DOWN;
}

// Validate the staged libraries without opening a window or touching installed assets.
static bool validate_file(fw_game_t *game, int i, const char *path)
{
   FILE *file = fopen(path, "rb");
   if (!file)
   {
      perror(path);
      return false;
   }
   long size = fseek(file, 0, SEEK_END) ? -1 : ftell(file);
   rewind(file);
   void *data = size > 0 && size <= (32L << 20) ? fw_alloc_push_uninit(game->frame, size) : NULL;
   bool ok = data && fread(data, 1, size, file) == (size_t)size;
   fclose(file);
   if (!ok)
      return false;
   if (i < 0)
   {
      unsigned count;
      const fw_part_colliders_t *parts;
      const char *error = fw_part_decode_colliders(data, size, game->frame, &parts, &count);
      if (error)
         fprintf(stderr, "%s\n", error);
      return !error && count == (i == -2 ? 5 : 59);
   }
   fw_alloc_tmp_t rig = fw_alloc_tmp_begin(game->engine);
   ok = check_character(data, size, game->engine, game->frame, path, i == ACTORS);
   fw_alloc_tmp_end(&rig);
   return ok;
}

// One asset per tick lets each decoder use the full frame arena.
static void validate_asset(fw_game_t *game, bool paused)
{
   (void)paused;
   const char *directory = game->launch;
   int i = (int)fw_game_completed_ticks(game) - 2;
   char name[32] = "grenville.glb", path[4096];
   if (i == -2)
      strcpy(name, "sights.glb");
   else if (i == ACTORS)
      strcpy(name, "arms.glb");
   else if (i >= 0)
      snprintf(name, sizeof name, "actor%02d.glb", i);
   int n = snprintf(path, sizeof path, "%s/%s", directory, name);
   bool ok = n > 0 && n < (int)sizeof path && validate_file(game, i, path);
   if (!ok)
      fprintf(stderr, "Invalid Grenville asset %s\n", path);
   if (!ok || i == ACTORS)
      fw_game_exit(game, ok ? 0 : 1);
}

bool check_assets(const char *directory)
{
   fw_game_config_t config = {.frame_bytes = 128u << 20, .fixed_frame = true, .worker_threads = -1};
   fw_game_module_t module = {.state_size = 1, .fixed_update = validate_asset};
   return fw_game_run_headless(&config, &module, directory) == 0;
}
