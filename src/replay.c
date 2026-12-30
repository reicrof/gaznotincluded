#include "grenville.h"

// A dedicated server keeps a control seat for admission. Omit it from
// both the public world and its camera index, including during playback.
void publish_roster(App *g)
{
   Simulation *s = g->sim;
   fw_player_roster_t previous = s->roster;
   fw_players_publish(&g->input.players, &s->roster, &s->lastPlayer);
   // Results are frozen by participant ID. A departure cannot transfer
   // their score to a successor or erase their name from the recording.
   if (s->m.phase >= WIN)
      for (unsigned i = 0; i < MAXP; ++i)
         if (s->m.player[i].joined && previous.slots[i].id &&
             previous.slots[i].id != s->roster.slots[i].id)
            s->roster.slots[i] = previous.slots[i];
   if (s->m.phase != LOBBY && !s->m.player[0].joined)
      s->roster.slots[0] = (fw_player_t){0};
}

void replay_capture(fw_game_t *game, void *root)
{
   App *g = game->state;
#ifdef FW_VERIFY_WORLD
   Simulation *s = root;
   Level *live = root;
   if (!fw_world_allocation_matches(game->level, live, "Level", sizeof *live, 1) ||
       !fw_world_link_registered(game->level, &live->world) ||
       !fw_world_link_registered(game->level, &live->routes) ||
       !fw_world_link_registered(game->level, &live->nav[0]) ||
       !fw_world_link_registered(game->level, &live->nav[1]) ||
       (live->routes && !fw_world_allocation_matches(game->level, live->routes, "Routes", sizeof(Routes), 1)))
   {
      fprintf(stderr, "Invalid world allocation or unregistered Level pointer at tick %u\n", s->now);
      fw_game_exit(game, 1);
      return;
   }
#endif
   if (!fw_game_rewind_info(game).active)
      publish_roster(g);
   // The first private checkpoint after F12 can precede the first live
   // input and update. Resolve pending releases before it copies the world.
   // Never change a reversible image while previewing the timeline.
   if ((g->lighting.releaseInput || g->scrubbing) && !g->net && !g->lighting.open && fw_game_record_checkpoint(game))
      resume_controls(g);
}

void replay_restored(fw_game_t *game, void *root)
{
   App *g = game->state;
   // Even the old root's address can be unmapped by this point.
   cancel_edit(g);
   g->scrubbing = fw_game_rewind_info(game).active;
   fw_audio_reset_reverb(g->audio);
   clear_falls(g);
   g->level = root;
   g->sim = &g->level->sim;
   if (!g->net && fw_game_replay_info(game).state != FW_REPLAY_PLAYING)
   {
      if (!fw_players_restore_offline(&g->input.players, &g->sim->roster, g->sim->lastPlayer))
      {
         fprintf(stderr, "Invalid offline player roster at tick %u\n", g->sim->now);
         fw_game_exit(game, 1);
         return;
      }
      g->input.host = (Authority){0};
      g->input.me = 0;
      g->input.menu = g->sim->m.phase >= WIN ? RESULTS : g->sim->m.phase ? GAME : HOME;
   }
   g->reg = game->entities;
   g->mp = (Multiplayer){0};
   g->ttl = 0;
   g->menuInput = false;
   g->startWhenReady = false;
   g->watching = fw_game_replay_info(game).state == FW_REPLAY_PLAYING;
   // A quickload or replay can bypass the ready room on the very first frame.
   if (game->renderer && g->charactersReady < CHARACTER_COUNT && !load_characters(g, true))
   {
      fw_game_exit(game, 1);
      return;
   }
   tick_falls(g);
   if (!g->watching && !g->scrubbing)
   {
      clear_controls(g, true);
      g->input.sens = g->liveSens;
      g->input.toggle = g->liveToggle;
   }
   if (g->audio)
   {
      stop_scene_sound(g);
      g->aimingSound = self(g)->aim;
      fw_audio_configure_occlusion(g->audio, g->level->world, NULL);
   }
   if (game->window && !g->lighting.open && !g->scrubbing)
      fw_window_capture(game->window, !g->watching && g->input.menu == GAME);
}

// A button is resolved during presentation, after zero or more ticks. Replay
// the resulting action at that boundary, independent of the viewer's frame rate.
MenuInput menu_state(const InputAdapter *s)
{
   return (MenuInput){s->local, s->menu, s->back, s->tab, s->debugCmd, s->sens, s->toggle, s->leave, s->chosen};
}

static void apply_menu(InputAdapter *s, MenuInput input)
{
   s->menu = input.menu;
   s->local = input.local;
   s->back = input.back;
   s->tab = input.tab;
   s->debugCmd = input.debugCmd;
   s->sens = input.sens;
   s->toggle = input.toggle;
   s->leave = input.leave;
   s->chosen = input.chosen;
}

// The last local physics solve can still be in flight while drawing. Put
// the previous tick back before the SDK hashes it. Dispatch the new command
// through external_event after presentation, independently of frame rate.
void stage_menu(App *g, MenuInput before)
{
   g->pendingMenu = menu_state(&g->input);
   apply_menu(&g->input, before);
}

void replay_menu_event(fw_game_t *game, uint16_t type, const void *data, size_t size)
{
   if (type != 1 || size != sizeof(MenuInput))
      return;
   MenuInput input;
   memcpy(&input, data, sizeof input);
   App *g = game->state;
   InputAdapter *s = &g->input;
   if (input.chosen.utf8[0])
   {
      if (!fw_name_valid(&input.chosen))
         return;
      if (s->menu == JOIN && input.menu == ROOM && !g->net)
         fw_player_set_name(&s->players, 0, fw_name_text(&input.chosen));
   }
   if (s->menu != input.menu)
      go(g, input.menu);
   apply_menu(s, input);
   s->click = s->enter = false;
}

bool rewind_branch(fw_game_t *game, fw_track_range_t discarded)
{
   (void)discarded;
   // Applied by both live play and private replay. Never write to a tick
   // under preview, since its reversible deltas still refer to that image.
   clear_controls(game->state, true);
   return true;
}

void resume_controls(App *g)
{
   if (g->scrubbing)
   {
      if (fw_game_rewind_info(g->game).active || (g->lighting.open && fw_game_paused(g->game)))
         return;
      g->scrubbing = false;
      // Returning all the way to the newest tick has no branch callback.
      // A button released while scrubbing must not remain held there.
      if (!g->watching)
         for (int i = 0; i < GAME_BUTTONS; ++i)
            if (g->input.buttons[i] && !fw_game_action_down(g->game, i))
            {
               clear_controls(g, true);
               break;
            }
      if (g->game->window && !g->lighting.open)
         fw_window_capture(g->game->window, !g->watching && g->input.menu == GAME);
   }
   // F12 owns button releases while open. Cancel once before live play
   // ticks again or before the first new input after a paused edit.
   if (g->lighting.releaseInput && (g->net || !g->lighting.open || !fw_game_paused(g->game)))
   {
      if (g->level->world && playing(g) && !g->net)
         sync_props(g);
      if (g->game->window && !g->lighting.open)
         fw_window_capture(g->game->window, g->input.menu == GAME);
      g->lighting.releaseInput = false;
      clear_controls(g, true);
   }
   if (g->opts.hostViewer || !g->watching || fw_game_replay_info(g->game).state == FW_REPLAY_PLAYING)
      return;
   g->watching = false;
   g->input.sens = g->liveSens;
   g->input.toggle = g->liveToggle;
   if (g->game->window)
      fw_window_capture(g->game->window, g->input.menu == GAME);
   // The last recorded tick can have movement or a trigger held down.
   clear_controls(g, true);
}

void replay_presented(fw_game_t *game, fw_frame_info_t info)
{
   (void)info;
   App *g = game->state;
   resume_controls(g);
   if (!g->menuInput || g->watching)
      return;
   g->menuInput = false;
   g->liveSens = g->pendingMenu.sens;
   g->liveToggle = g->pendingMenu.toggle;
   if (!fw_game_external_event(game, 1, &g->pendingMenu, sizeof g->pendingMenu))
      replay_menu_event(game, 1, &g->pendingMenu, sizeof g->pendingMenu);
}

// Only initialized values go into the digest. Fieldwork contributes the
// world tick, entity/component state, particles and decals.
#define MIX(x) h = fw_replay_hash_value(h, x)
_Static_assert(sizeof(V) == 3 * sizeof(float) && sizeof(Gear) == 9, "Packed replay values");
static uint64_t command_hash(uint64_t h, const Cmd *c)
{
   MIX(c->yaw);
   MIX(c->pitch);
   MIX(c->move);
   MIX(c->strafe);
   MIX(c->run);
   MIX(c->fire);
   MIX(c->ads);
   MIX(c->use);
   MIX(c->toss);
   MIX(c->slot);
   MIX(c->role);
   MIX(c->avatar);
   MIX(c->waves);
   MIX(c->buy);
   MIX(c->actions);
   MIX(c->wallet);
   MIX(c->revision);
   MIX(c->purchases);
   return h;
}

// Only private continuation and crash checks need the state that resolves
// future commands. Keep it independent of the gameplay digest and exports.
static uint64_t adapter_digest(const InputAdapter *s, uint64_t h)
{
   const Authority *a = &s->host;
   h = fw_players_hash(&s->players, h);
   h = fw_match_flow_hash(&s->flow, h);
   MIX(a->lastRun);
   for (int i = 1; i < MAXP; i++)
   {
      MIX(a->input[i]);
      MIX(a->heard[i]);
      h = command_hash(h, &a->continuous[i]);
      const Requests *q = a->requests + i;
      MIX(q->last);
      MIX(q->count);
      for (unsigned j = 0; j < q->count; j++)
      {
         const Request *r = &q->items[(q->head + j) % REQUESTS];
         MIX(r->id);
         MIX(r->run);
         MIX(r->context);
         h = command_hash(h, &r->cmd);
      }
   }
   return command_hash(h, &s->local);
}

uint64_t private_replay_digest(const fw_game_t *game, uint64_t h)
{
   const App *g = game->state;
   uint64_t adapter = adapter_digest(&g->input, 0);
   h = replay_digest(game, h);
   return fw_replay_hash_value(h, adapter);
}

uint64_t replay_digest(const fw_game_t *game, uint64_t h)
{
   const App *g = game->state;
   const Level *level = fw_world_root(game->level);
   const Simulation *s = &level->sim;
   const Match *m = &s->m;
   h = fw_roster_hash(&s->roster, h);
   MIX(s->lastPlayer);
   MIX(s->now);
   MIX(s->effectTick);
   MIX(s->time);
   MIX(s->oldphase);
   MIX(s->yaw);
   MIX(s->pitch);
   MIX(s->cameras[g->input.me].ads);
   MIX(s->group);
   MIX(s->pool.drops);
   MIX(s->pool.shots);
   MIX(s->pool.fields);
   MIX(s->pool.live);
   MIX(s->lastSpawn);
   MIX(s->atv);
   MIX(s->control);
   MIX(s->pawn);
   MIX(s->botId);
   for (int i = 0; i < PROPS; i++)
      MIX(level->furn[i].id);
   MIX(m->run);
   MIX(m->loadFailure);
   MIX(m->failedSlot);
   MIX(m->ticks);
   MIX(m->phase);
   MIX(m->wave);
   MIX(m->waves);
   MIX(m->count);
   MIX(m->level);
   MIX(m->clock);
   MIX(m->power);
   MIX(m->powerTick);
   MIX(s->grid.powered);
   MIX(s->grid.lamps);
   MIX(s->grid.sky);
   MIX(s->grid.tag);
   MIX(m->balance);
   MIX(m->upgrades);
   MIX(m->debug);
   MIX(m->bots);
   MIX(m->invulnerable);
   MIX(m->freeze);
   MIX(m->deposits);
   MIX(m->purchases);
   MIX(m->lastBuyer);
   MIX(m->lastItem);
   MIX(m->shotPages);
   const Quad *q = &m->bike;
   MIX(q->pos);
   MIX(q->yaw);
   MIX(q->speed);
   MIX(q->vy);
   MIX(q->pitch);
   MIX(q->roll);
   MIX(q->slip);
   MIX(q->powering);
   MIX(q->grounded);
   MIX(q->seats);
   MIX(q->shove);
   MIX(q->parking);
   MIX(q->side);
   MIX(q->cooldown);
   MIX(q->contact);
   for (int i = 0; i < MAXP; ++i)
   {
      const Player *p = &m->player[i];
      h = command_hash(h, &s->cmd[i]);
      // Only gameplay bodies contribute to verification. Robot falls and
      // their presentation clock can be absent on a headless verifier.
      MIX(s->recovery[i]);
      MIX(level->downed[i].count);
      for (unsigned j = 0; j < level->downed[i].count; j++)
      {
         Id limb = level->downed[i].bodies[j];
         fw_body_pose_t pose = fw_entity_pose(game->entities, limb, 1);
         V velocity = fw_entity_velocity(game->entities, limb);
         MIX(pose.position);
         MIX(pose.rotation);
         MIX(velocity);
      }
      MIX(p->pos);
      MIX(p->hp);
      MIX(p->jump);
      MIX(p->rest);
      MIX(p->yaw);
      MIX(p->pitch);
      MIX(p->stamina);
      MIX(p->kick);
      MIX(p->load);
      MIX(p->charge);
      MIX(p->throwTime);
      MIX(p->cool);
      MIX(p->shield);
      MIX(p->flash);
      MIX(p->hitDir);
      MIX(p->swipe);
      MIX(p->gripTime);
      MIX(p->gripTarget);
      MIX(p->throwTarget);
      MIX(p->kills);
      MIX(p->shots);
      MIX(p->hits);
      MIX(p->revision);
      MIX(p->generation);
      MIX(p->refused);
      MIX(p->bot);
      MIX(p->in);
      MIX(p->joined);
      MIX(p->blocked);
      MIX(p->tired);
      MIX(p->ready);
      MIX(p->role);
      MIX(p->avatar);
      MIX(p->sel);
      MIX(p->hold);
      MIX(p->seat);
      MIX(p->aim);
      MIX(p->action);
      MIX(p->target);
      MIX(p->walk);
      MIX(p->gear);
   }
   for (int i = 0; i < ENEMIES; ++i)
   {
      const Robot *r = &m->enemy[i];
      MIX(r->pos);
      MIX(r->yaw);
      MIX(r->timer);
      MIX(r->rest);
      MIX(r->flash);
      MIX(r->kind);
      MIX(r->hp);
      MIX(r->target);
      MIX(r->waypoint);
      MIX(r->goal);
      MIX(r->recoil);
      MIX(r->anchor);
      MIX(r->repath);
      MIX(r->stalled);
      MIX(r->progress);
      MIX(r->retry);
      MIX(r->navigating);
   }
   for (int i = 0; i < PROPS; ++i)
   {
      MIX(m->prop[i].pos);
      MIX(m->prop[i].q);
   }
   for (int i = 0; i < DROPS; ++i)
   {
      const Drop *d = &m->loot[i];
      MIX(d->serial);
      MIX(d->gear);
      if (!d->gear.type)
         continue;
      MIX(d->pos);
      MIX(d->vel);
      MIX(d->born);
      MIX(d->timer);
      MIX(d->armed);
      MIX(d->owner);
      MIX(d->thrown);
   }
   for (int i = 0; i < FIELDS; ++i)
   {
      const Field *f = &m->area[i];
      MIX(f->serial);
      MIX(f->type);
      MIX(f->pos);
      MIX(f->time);
      MIX(f->owner);
   }
   for (int i = 0; i < BULLETS; ++i)
   {
      const Round *r = &s->round[i];
      MIX(r->serial);
      MIX(r->left);
      if (r->left <= 0)
         continue;
      MIX(r->pos);
      MIX(r->dir);
      MIX(r->gun);
      MIX(r->owner);
      MIX(r->centered);
   }
   return route_digest(level, h);
}
