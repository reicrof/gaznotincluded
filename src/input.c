#include "grenville.h"
void message(App *g, const char *msg)
{
   snprintf(g->notice, sizeof g->notice, "%s", msg);
   g->ttl = 220;
}
void clear_controls(App *g, bool cancel)
{
   g->click = g->enter = false;
   g->aiming = false;
   g->focus = 0;
   g->hover = -1;
   memset(g->keys, 0, sizeof g->keys);
   memset(g->mouse, 0, sizeof g->mouse);
   if (cancel)
   {
      g->local.actions = CANCEL;
      g->local.buy = g->local.slot = 0;
   }
}
void go(App *g, int menu)
{
   g->menu = menu;
   clear_controls(g, menu != GAME);
   if (g->audio && g->sounds[7])
      fw_audio_play(g->audio, 1, g->sounds[7], .23, false);
   if (g->game->window && !g->opts.style)
      fw_window_capture(g->game->window, menu == GAME);
}
void control(App *g)
{
   Cmd c = g->local;
   c.yaw = g->yaw;
   c.pitch = g->pitch;
   if (g->menu == GAME)
   {
      c.move = g->keys[FW_KEY_W] - g->keys[FW_KEY_S];
      c.strafe = g->keys[FW_KEY_D] - g->keys[FW_KEY_A];
      c.run = g->keys[225] || g->keys[229];
      c.fire = g->mouse[1];
      c.ads = g->toggle ? g->aiming : g->mouse[3];
      c.use = g->keys[FW_KEY_E];
      c.toss = g->keys[FW_KEY_Q];
   }
   send_cmd(g, c);
   g->local.buy = g->local.actions = g->local.slot = 0;
}
void event(fw_game_t *game, const fw_game_event_t *e)
{
   App *g = game->state;
   int k = e->key;
   bool down = e->type == FW_GAME_KEY_DOWN;
   if (e->type == FW_GAME_CLOSE)
   {
      fw_game_exit(game, 0);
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
   if (e->type == FW_GAME_FOCUS_LOST)
   {
      if (g->menu == GAME && !g->opts.style)
         go(g, PAUSE);
      return;
   }
   if (e->repeat)
      return;
   if ((down || e->type == FW_GAME_KEY_UP) && k >= 0 && k < 256)
      g->keys[k] = down;
   if (e->type == FW_GAME_POINTER_DOWN || e->type == FW_GAME_POINTER_UP || e->type == FW_GAME_POINTER_MOVE)
   {
      g->x = e->x;
      g->y = e->y;
      if (e->button < 4 && e->type != FW_GAME_POINTER_MOVE)
         g->mouse[e->button] = e->type == FW_GAME_POINTER_DOWN;
   }
   if (down && k == FW_KEY_ESCAPE)
   {
      switch (g->menu)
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
            go(g, g->back);
            break;
         case ROOM:
            g->leave = true;
            break;
         case JOIN:
            go(g, HOME);
            break;
      }
      return;
   }
   if (g->menu != GAME)
   {
      if (e->type == FW_GAME_POINTER_DOWN && e->button == 1)
         g->click = true;
      if (down && k == FW_KEY_RETURN)
         g->enter = true;
      if (down && g->menu == HOME && (k == FW_KEY_UP || k == FW_KEY_DOWN))
      {
         g->focus = (g->focus + (k == FW_KEY_UP ? 4 : 1)) % 5;
         g->hover = g->focus;
      }
      if (e->type == FW_GAME_POINTER_MOVE)
         g->hover = -1;
      if (down && g->menu == RESULTS && k == FW_KEY_RETURN && !g->guest)
         g->local.actions |= STOP;
      if (down && g->menu == PAUSE && k == FW_KEY_RETURN)
         go(g, GAME);
      if (down && g->menu == JOIN)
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
   Cmd *c = &g->local;
   if (e->type == FW_GAME_POINTER_MOVE)
   {
      float s = g->sens * (tanf(view_fov(g) * .5f) / tanf(37.5f * PI / 180));
      g->yaw = remainderf(g->yaw + s * e->dx, 2 * PI);
      g->pitch = clamp(g->pitch - s * e->dy, -1.51, 1.51);
   }
   if (e->type == FW_GAME_POINTER_DOWN)
   {
      if (e->button == 1)
         c->actions |= DOWN;
      if (e->button == 2)
         c->actions |= BASH;
      if (e->button == 3)
         g->aiming = !g->aiming;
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
         g->aiming = false;
      }
      if (k == FW_KEY_R)
      {
         c->actions |= RELOAD;
         g->aiming = false;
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
      if (k == FW_KEY_B && g->m.debug)
         go(g, SHOP);
   }
}
