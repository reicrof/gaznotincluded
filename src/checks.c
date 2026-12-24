#include "grenville.h"
#define CHECK(x)                                                                          \
   do                                                                                     \
   {                                                                                      \
      if (!(x))                                                                           \
      {                                                                                   \
         fprintf(stderr, "Check failed on tick %u, line %d: %s\n", g->now, __LINE__, #x); \
         fw_game_exit(g->game, 1);                                                        \
         return;                                                                          \
      }                                                                                   \
      g->checks++;                                                                        \
   } while (0)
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
   CHECK(fw_audio_configure_occlusion(g->audio, g->world, NULL));
   g->m.bike = (Quad){.pos = {0, .5, 21}, .speed = 9, .grounded = true, .seats = {1, 0}};
   Cmd saved_driver = g->cmd[0];
   g->cmd[0] = (Cmd){.move = 1, .strafe = 1};
   sound(g);
   for (int i = 0; i < COUNT(g->motor); i++)
      CHECK(fw_audio_playing(g->audio, g->motor[i]));
   CHECK(fw_audio_playing(g->audio, g->wind) && fw_audio_playing(g->audio, g->hearth));
   CHECK(fw_audio_playing(g->audio, g->generator));
   fw_audio_playback_t generator = g->generator, skid = g->motor[4];
   int power = g->m.power;
   Field saved[FIELDS];
   memcpy(saved, g->m.area, sizeof(saved));
   for (int i = 0; i < FIELDS; i++)
      g->m.area[i] = (Field){.type = FIRE, .time = 8, .pos = v(i - 12, 0, 2)};
   g->m.power = 1;
   sound(g);
   for (int i = 0; i < FIELDS; i++)
   {
      CHECK(fw_audio_playing(g->audio, g->flames[i]));
      for (int j = 0; j < i; j++)
         CHECK(g->flames[i] != g->flames[j]);
   }
   fw_audio_playback_t fire = g->flames[1];
   g->m.area[0] = (Field){0};
   g->m.area[1].time = .5f;
   g->m.power = 3;
   g->cmd[0].move = 0;
   sound(g);
   CHECK(g->flames[1] == fire && fw_audio_playing(g->audio, fire));
   CHECK(g->generator == generator && fw_audio_playing(g->audio, generator));
   CHECK(g->motor[4] == skid && fw_audio_playing(g->audio, skid));
   CHECK(fw_audio_playing(g->audio, g->wind) && fw_audio_playing(g->audio, g->hearth));
   g->cmd[0] = saved_driver;
   g->m.power = power;
   memcpy(g->m.area, saved, sizeof(saved));
   CHECK(spatial_mode(g, false));
   g->m.bike = (Quad){.pos = {0, .56f, 21}};
   sound(g);
   puts("HRTF, ambience layers and occlusion passed");
}

static void inventory_checks(App *g)
{
   Match *m = &g->m;
   Player *p = m->player, *mate = p + 1;
   Cmd *c = g->cmd;
   CHECK(m->count == 2 && mate->hp == 5 && held(mate)->type == AXE);
   p->pos = v(2, .9, -12.9);
   aim(p, BREAKER);
   c->actions = USE;
   m->power = 1;
   interact(g, 0);
   CHECK(m->power == 2);
   p->pos = v(3, .9, -21.5);
   aim(p, GENERATOR);
   interact(g, 0);
   CHECK(m->power == 3 && m->balance == 2);
   interact(g, 0);
   CHECK(m->balance == 2);
   p->pos = v(3.45, .9, -1);
   aim(p, STORE);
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
   c->toss = 0;
   c->actions = DROP;
   interact(g, 0);
   CHECK(!held(p)->type);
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
   g->cmd[1].actions = USE;
   interact(g, 0);
   interact(g, 1);
   CHECK(held(p)->type == M4 && held(mate)->type == AXE && !m->loot[0].gear.type);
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
   c->actions = DOWN;
   weapons(g, 0);
   CHECK(p->load == 2);
   c->actions = 0;
   for (int t = 0; t < 122; t++)
      weapons(g, 0);
   CHECK(p->hp == 4.5 && !p->gear[0].type);
   V location = m->prop[1].pos;
   fw_body_t *b = body(g, g->furn[1].id);
   CHECK(fw_body_mass(b) > 0 && fw_body_push(b, v(.18, .12, .3), add(location, up(.22))));
   CHECK(!fw_body_push(b, v(NAN, 0, 0), location));
   for (int gun = PISTOL; gun <= FIELD; gun++)
   {
      p->gear[0] = equip(gun);
      p->cool = p->kick = p->charge = p->load = 0;
      *c = (Cmd){.actions = DOWN, .ads = 1};
      m->enemy[0] = (Robot){.pos = add(p->pos, v(0, 0, -2.8)), .hp = 12};
      int before = p->hits;
      aim(p, add(m->enemy[0].pos, up(.22)));
      weapons(g, 0);
      projectiles(g);
      projectiles(g);
      CHECK(held(p)->ammo == item[gun].cap - 1 && p->hits == before + 1 && m->enemy[0].hp < 12);
   }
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
   CHECK(drop_item(g, equip(FRAG), v(-1, .7, 0), ZERO, 0, true));
   for (int t = 0; t < 152; t++)
      projectiles(g);
   CHECK(!m->enemy[0].hp && p->hp == 4.5);
   for (int t = SMOKE; t <= FIRE; t++)
   {
      CHECK(drop_item(g, equip(t), v(-1, .3, 0), up(-3), 0, true));
      for (int j = 0; j < 122; j++)
         projectiles(g);
      CHECK(m->area[t - SMOKE].type == t);
   }
   printf("Host rules, all twelve weapons, axe, grenade fields and recovery passed\n");
}

void test_tick(App *g)
{
   Match *m = &g->m;
   Player *p = m->player;
   if (g->testStart)
   {
      switch (g->now - g->testStart)
      {
         case 1:
            m->player[1] = (Player){.in = 1, .joined = 1, .ready = 1};
            g->local.role = SUPPORT;
            g->local.actions = GO;
            break;
         case 3:
            inventory_checks(g);
            break;
         case 4:
            CHECK(len(fw_body_velocity_at(body(g, g->furn[1].id), m->prop[1].pos)) > .01f);
            m->phase = LOSS;
            g->local.actions = STOP;
            break;
         case 5:
            CHECK(m->phase == LOBBY && !g->world);
            m->player[1] = (Player){0};
            g->local.actions = FREE | TOOL;
            break;
         case 6:
            CHECK(m->debug && m->bots == 1);
            m->bots = 9;
            g->local.actions = GO;
            break;
         case 7:
            CHECK(m->count == 10 && m->bots == 9 && g->lodge.doors == 4 && g->lodge.windows == 6);
            g->debugCmd = 1;
            break;
         case 8:
            damage_player(g, 0, 99, ZERO);
            CHECK(p->hp == 6);
            g->debugCmd = 3;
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
            printf("Nine computer teammates fired %d shots. PASS %d checks\n", shots, g->checks);
            fw_game_exit(g->game, 0);
            break;
         }
      }
      return;
   }
   switch (g->now)
   {
      case 1:
      {
         CHECK(network_checks());
         for (int library = 0; library < 2; library++)
         {
            FILE *f = fopen(library ? "assets/motion.glb" : "assets/grenville.glb", "rb");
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
            CHECK(!err && count == (library ? 142 : 72));
            free(data);
            printf("Decoded %u parts\n", count);
         }
         for (int i = 1; i <= 10; i++)
         {
            build_lodge(g, i);
            CHECK(g->lodge.doors == (i <= 3 ? 2 : i <= 6 ? 3 : 4));
         }
         for (int i = 1; i <= FIELD; i++)
         {
            Gear w = equip(i);
            CHECK(reserve(p, &w) > 0);
            w.ammo--;
            reload_done(p, &w);
            CHECK(w.ammo == item[i].cap);
         }
         g->local.actions = GO;
         g->local.waves = 2;
         break;
      }
      case 2:
         CHECK(g->world && m->phase == PREP && p->hp == 6 && held(p)->type == PISTOL);
         const char *driver = getenv("SDL_AUDIODRIVER");
         if (driver && !strcmp(driver, "dummy"))
            audio_checks(g);
         printf("Lodge %d walls, %d boxes, %d meshes\n", g->lodge.ns, g->lodge.n, g->lodge.nm);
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
         unsigned flakes = fw_particles_count(g->dust, g->now);
         burst_fx(g, (Effect){.kind = 4});
         g->opts.headless = true;
         CHECK(flakes > 0);
         CHECK(fw_particles_count(g->dust, g->now) >= flakes + 109);

         break;
      case 20:
         CHECK(p->pos.y > .84 && p->pos.y < 1);
         g->local.actions = JUMP;
         break;
      case 40:
         printf("Jump y %.3f\n", p->pos.y);
         CHECK(p->pos.y > 1.55);
         break;
      case 64:
         fw_entity_teleport(g->reg, g->pawn[0], v(2.05, .92, 18.6), &ZERO);
         g->keys[FW_KEY_W] = true;
         break;
      case 90:
         printf("Porch collision z %.3f\n", p->pos.z);
         CHECK(p->pos.z > 17.09 && p->pos.z < 17.45);
         CHECK(g->gait[0].stride > 0);
         g->keys[FW_KEY_W] = false;
         fw_entity_teleport(g->reg, g->pawn[0], v(-1.8, .92, 2), &ZERO);
         break;
      case 100:
      {
         begin_wave(g);
         CHECK(left(g) == 2);
         m->enemy[0].pos = add(p->pos, v(0, 0, -4));
         Hit h = cast(g, eye(p), look(p), 12, BOT, -1);
         CHECK(h.what == BOT && h.part);
         g->local.actions = DOWN;
         break;
      }
      case 104:
         CHECK(p->shots == 1 && p->hits == 1 && p->kills == 1);
         g->local.actions = RELOAD;
         break;
      case 205:
         CHECK(held(p)->ammo == 7 && reserve(p, held(p)) == 27);
         damage_bot(g, 1, 12, 0);
         break;
      case 206:
         CHECK(m->phase == BREAK);
         m->clock = 1;
         break;
      case 207:
         CHECK(m->wave == 2 && left(g) == 4);
         break;
      case 310:
         CHECK(m->power == 1);
         for (int i = 0; i < 4; i++)
            damage_bot(g, i, 12, 0);
         break;
      case 311:
         CHECK(m->phase == WIN);
         g->local.actions = STOP;
         break;
      case 312:
         CHECK(!g->world && m->phase == LOBBY);
         g->local.role = ENGINEER;
         g->local.actions = GO;
         break;
      case 315:
         CHECK(held(p)->type == FIELD && m->run == 2);
         damage_player(g, 0, 6, ZERO);
         break;
      case 316:
         CHECK(m->phase == LOSS);
         g->local.actions = STOP;
         break;
      case 317:
         g->local.actions = GO;
         break;
      case 318:
         begin_wave(g);
         break;
      default:
         if (g->now > 318 && m->phase == LOSS)
         {
            printf("Contact robots reached the spawn and knocked out the player in %.1fs\n", m->ticks * DT);
            CHECK(m->ticks > 420);
            g->local.actions = STOP;
            g->testStart = g->now;
         }
         else if (g->now > 318 && !(g->now % 600))
         {
            printf(
                "tick %d HP %.1f bot positions %.1f, %.1f and %.1f, %.1f\n",
                g->now,
                p->hp,
                m->enemy[0].pos.x,
                m->enemy[0].pos.z,
                m->enemy[1].pos.x,
                m->enemy[1].pos.z);
            CHECK(g->now < 3600);
         }
         break;
   }
}

// A stationary marksman uses the same trigger and reload commands as a human.
// The test accelerates breaks and replenishes supplies between waves.
void defense_check(App *g)
{
   Match *m = &g->m;
   Player *p = &m->player[0];
   if (m->phase == LOBBY)
   {
      g->local.actions = GO;
      return;
   }
   if (m->phase == WIN)
   {
      printf("Five waves complete with %d kills from %d shots.\n", p->kills, p->shots);
      fw_game_exit(g->game, 0);
      return;
   }
   if (m->phase == LOSS || g->now - g->testStart > 5000)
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
                fw_nav_status(g->agent[i]));
         }
      fw_game_exit(g->game, 1);
      return;
   }
   if (m->phase == PREP || m->phase == BREAK)
   {
      g->testStart = g->now;
      printf("Starting wave %d with %d kills at tick %u\n", m->wave + 1, p->kills, m->ticks);
      refill(p, false);
      m->clock = 1;
      return;
   }
   if (!held(p)->ammo)
   {
      g->local.actions = RELOAD;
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
      g->yaw = atan2f(dir.x, -dir.z);
      g->pitch = asinf(dir.y / dist);
   }
   if (best < 28)
      g->local.actions = DOWN;
}

// Two real networked runs. The fixture positions the party, shortens breaks
// and stocks magazines. Every robot in the first run dies from normal gameplay.
static void face(App *g, V target)
{
   Player p = *self(g);
   aim(&p, target);
   g->yaw = p.yaw;
   g->pitch = p.pitch;
}

void coop_check(App *g)
{
   Match *m = &g->m;
   Player *p = self(g);
   unsigned t = m->ticks;
   if (g->now > 24000)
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
            g->local.actions |= READY;
            g->readyRun = m->run + 1;
         }
      }
      else
      {
         const char *code = fw_net_room_name(g->net);
         if (*code && !g->testStart)
         {
            printf("Room %s\n", code);
            g->testStart = g->now;
         }
         int n = 0;
         for (int i = 1; i < MAXP; i++)
            n += m->player[i].in && m->player[i].ready;
         if (n == g->opts.clients)
            g->local.actions |= GO;
      }
      return;
   }
   CHECK(m->count == g->opts.clients + 1);
   if (m->phase == WIN || m->phase == LOSS)
   {
      CHECK(m->run == 1 ? m->phase == WIN && m->wave == 5 : m->phase == LOSS);
      if (!g->testStart)
      {
         g->testStart = g->now;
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
      if (!g->guest && g->now - g->testStart > 75)
      {
         if (m->run == 1)
            g->local.actions |= STOP;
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
         g->keys[FW_KEY_W] = t >= 10 && t < 32;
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
            fw_entity_teleport(g->reg, g->pawn[0], v(2.25, .91, -1), &ZERO);
            fw_entity_teleport(g->reg, g->pawn[1], v(3.45, .91, -1), &ZERO);
         }
         if (t == 65)
         {
            CHECK(m->balance == 2 && m->player[1].gear[2].type == FRAG);
            damage_player(g, 0, 20, ZERO);
         }
         if (t == 130)
         {
            CHECK(p->hp == 3);
            fw_entity_teleport(g->reg, g->furn[1].id, v(3.45, .51, -2.34), &ZERO);
         }
         // Observe the actual impact, independent of friction or the chair settling.
         if (t > 140 && m->player[1].shots)
            for (int j = 0; j < COUNT(g->fx); j++)
               if (g->fx[j].kind == 2 && len(sub(g->fx[j].a, m->prop[1].pos)) < .65f)
                  g->coopSteps |= 8;
         if (t == 215)
         {
            CHECK(m->player[1].shots == 1);
            CHECK(g->coopSteps & 8);
            fw_entity_teleport(g->reg, g->furn[1].id, g->furn[1].pos, &ZERO);
            fw_entity_teleport(g->reg, g->pawn[0], v(-1.8, .91, 2), &ZERO);
            fw_entity_teleport(g->reg, g->pawn[1], v(-.87, .91, 2), &ZERO);
            printf("Guest purchase, revive and chair shot passed\n");
            m->clock = 1;
         }
      }
      else if (g->me == 1)
      {
         if (t >= 20 && t < 65 && !(g->coopSteps & 1))
         {
            face(g, STORE);
            g->local.buy = FRAG;
            g->coopSteps |= 1;
         }
         if (t >= 80 && t < 130 && !(g->coopSteps & 2))
         {
            face(g, add(m->player[0].pos, up(-.49)));
            g->local.actions |= USE;
            g->coopSteps |= 2;
         }
         if (t >= 165 && !(g->coopSteps & 4))
         {
            CHECK(m->balance == 2 && m->player[0].hp == 3 && m->prop[1].pos.x > 3);
            face(g, add(m->prop[1].pos, up(-.04)));
            g->local.actions |= DOWN;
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
      if (!p->load && g->now % 12 == 0)
         g->local.actions |= RELOAD;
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
   if (pick >= 0 && g->now % 16 == 0)
      g->local.actions |= DOWN;
}
