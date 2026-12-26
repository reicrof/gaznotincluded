#include "grenville.h"
void message(App *g, const char *msg)
{
   snprintf(g->notice, sizeof g->notice, "%s", msg);
   g->ttl = 220;
}
void clear_controls(App *g, bool cancel)
{
   g->sim->click = g->sim->enter = false;
   g->sim->aiming = false;
   g->sim->focus = 0;
   g->sim->hover = -1;
   memset(g->sim->keys, 0, sizeof g->sim->keys);
   memset(g->sim->mouse, 0, sizeof g->sim->mouse);
   if (cancel)
   {
      g->sim->local.actions = CANCEL;
      g->sim->local.buy = g->sim->local.slot = 0;
   }
}
void go(App *g, int menu)
{
   if (menu == HOME && (g->opts.host || g->opts.joinMenu || g->opts.code || g->opts.connect) && !g->opts.headless)
   {
      fw_game_exit(g->game, OPEN_HOME);
      return;
   }
   g->sim->menu = menu;
   // A recorded overlay resolves the action now and applies its side
   // effects once, after the previous physics result has been published.
   if (g->menuInput)
   {
      if (menu != GAME)
      {
         g->sim->local.actions = CANCEL;
         g->sim->local.buy = g->sim->local.slot = 0;
      }
      return;
   }
   g->startWhenReady = false;
   g->replayMenu = false;
   clear_controls(g, menu != GAME);
   if (g->audio && g->sounds[7])
      fw_audio_play(g->audio, 1, g->sounds[7], .23, false);
   if (g->game->window && !g->opts.style && !g->watching)
      fw_window_capture(g->game->window, menu == GAME);
}
void control(App *g)
{
   Cmd c = g->sim->local;
   c.yaw = g->sim->yaw;
   c.pitch = g->sim->pitch;
   if (g->sim->menu == GAME)
   {
      c.move = g->sim->keys[FW_KEY_W] - g->sim->keys[FW_KEY_S];
      c.strafe = g->sim->keys[FW_KEY_D] - g->sim->keys[FW_KEY_A];
      c.run = g->sim->keys[225] || g->sim->keys[229];
      c.fire = g->sim->mouse[1];
      c.ads = g->sim->toggle ? g->sim->aiming : g->sim->mouse[3];
      c.use = g->sim->keys[FW_KEY_E];
      c.toss = g->sim->keys[FW_KEY_Q];
   }
   send_cmd(g, c);
   g->sim->local.buy = g->sim->local.actions = g->sim->local.slot = 0;
}
void event(fw_game_t *game, const fw_game_event_t *e)
{
   App *g = game->state;
   if (g->opts.review && e->type != FW_GAME_CLOSE)
   {
      fw_match_viewer_t *viewer = review_viewer(g);
      fw_match_viewer_event(viewer, e, &g->ui);
      if (viewer->exit_requested)
         fw_game_exit(game, OPEN_HOME);
      return;
   }
   resume_controls(g);
   int k = e->key;
   bool down = e->type == FW_GAME_KEY_DOWN;
   if (e->type == FW_GAME_CLOSE)
   {
      fw_game_exit(game, 0);
      return;
   }
   if (g->library && down && k == FW_KEY_ESCAPE)
   {
      fw_game_exit(game, OPEN_HOME);
      return;
   }
   if (g->opts.characters)
   {
      if (down && !e->repeat && (k == FW_KEY_A || k == FW_KEY_D))
         g->inspected = (g->inspected + (k == FW_KEY_D ? 1 : ACTORS - 1)) % ACTORS;
      if (down && k == FW_KEY_ESCAPE)
         fw_game_exit(game, 0);
      return;
   }
   if (g->sim->menu != JOIN && !gameplay_input(game, e))
      return;
   if (e->type == FW_GAME_FOCUS_LOST)
   {
      clear_controls(g, true);
      if (g->sim->menu == GAME && !g->opts.style)
         go(g, PAUSE);
      return;
   }
   if (e->repeat)
      return;
   if ((down || e->type == FW_GAME_KEY_UP) && k >= 0 && k < 256)
      g->sim->keys[k] = down;
   if (e->type == FW_GAME_POINTER_DOWN || e->type == FW_GAME_POINTER_UP || e->type == FW_GAME_POINTER_MOVE)
   {
      g->sim->x = e->x;
      g->sim->y = e->y;
      if (e->button < 4 && e->type != FW_GAME_POINTER_MOVE)
         g->sim->mouse[e->button] = e->type == FW_GAME_POINTER_DOWN;
   }
   if (down && k == FW_KEY_ESCAPE)
   {
      switch (g->sim->menu)
      {
         case GAME:
            go(g, PAUSE);
            break;
         case PAUSE:
         case SHOP:
            go(g, GAME);
            break;
         case ROLES:
         case WARDROBE:
            go(g, ROOM);
            break;
         case OPTIONS:
            go(g, g->sim->back);
            break;
         case ROOM:
            g->sim->leave = true;
            break;
         case JOIN:
            go(g, HOME);
            break;
      }
      return;
   }
   if (g->sim->menu != GAME)
   {
      if (e->type == FW_GAME_POINTER_DOWN && e->button == 1)
         g->sim->click = true;
      if (down && k == FW_KEY_RETURN)
         g->sim->enter = true;
      if (down && g->sim->menu == HOME && (k == FW_KEY_UP || k == FW_KEY_DOWN))
      {
         g->sim->focus = (g->sim->focus + (k == FW_KEY_UP ? 4 : 1)) % 5;
         g->sim->hover = g->sim->focus;
      }
      if (e->type == FW_GAME_POINTER_MOVE)
         g->sim->hover = -1;
      if (down && g->sim->menu == RESULTS && k == FW_KEY_RETURN && !g->guest)
         g->sim->local.actions |= STOP;
      if (down && g->sim->menu == PAUSE && k == FW_KEY_RETURN)
         go(g, GAME);
      if (down && g->sim->menu == JOIN)
      {
         int n = strlen(g->code);
         if (n && k == FW_KEY_BACKSPACE)
            g->code[n - 1] = 0;
         else if (n < 24 && k >= FW_KEY_A && k <= FW_KEY_0)
         {
            g->code[n] = k <= FW_KEY_Z ? 'A' + k - 4 : '0' + (k - 29) % 10;
            g->code[n + 1] = 0;
         }
      }
      return;
   }
   Cmd *c = &g->sim->local;
   if (e->type == FW_GAME_POINTER_MOVE)
   {
      float s = g->sim->sens * (tanf(view_fov(g) * .5f) / tanf(37.5f * PI / 180));
      g->sim->yaw = remainderf(g->sim->yaw + s * e->dx, 2 * PI);
      g->sim->pitch = clamp(g->sim->pitch - s * e->dy, -1.51, 1.51);
   }
   if (e->type == FW_GAME_POINTER_DOWN)
   {
      if (e->button == 1)
         c->actions |= DOWN;
      if (e->button == 2)
         c->actions |= BASH;
      if (e->button == 3)
         g->sim->aiming = !g->sim->aiming;
   }
   if (e->type == FW_GAME_POINTER_UP && e->button == 1)
      c->actions |= UP;
   if (e->type == FW_GAME_POINTER_WHEEL)
   {
      int n = slots(self(g));
      c->slot = 1 + (self(g)->sel + n + (e->dy > 0 ? -1 : 1)) % n;
   }
   if (e->type == FW_GAME_KEY_UP && k == FW_KEY_Q)
      c->actions |= DROP;
   if (down)
   {
      if (k >= FW_KEY_1 && k <= FW_KEY_5)
         c->slot = k - FW_KEY_1 + 1;
      if (k == FW_KEY_Q)
         c->actions |= PUSH;
      if (k == FW_KEY_G)
      {
         c->actions |= DROP_WEAPON;
         g->sim->aiming = false;
      }
      if (k == FW_KEY_R)
      {
         c->actions |= RELOAD;
         g->sim->aiming = false;
      }
      if (k == FW_KEY_SPACE)
         c->actions |= JUMP;
      if (k == FW_KEY_E)
      {
         if (self(g)->action == ACT_SHOP)
            go(g, SHOP);
         else
            c->actions |= USE;
      }
      if (k == FW_KEY_B && g->sim->m.debug)
         go(g, SHOP);
   }
}
