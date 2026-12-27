#include "grenville.h"

// Order is part of private replay input. Fieldwork stores both the resolved
// action and its held value, so changing a key never reinterprets a recording.
static const fw_binding_t controls[] = {
   [MOVE_AHEAD] = {"forward", "Move forward", .key = FW_KEY_W},
   [MOVE_BACK] = {"backward", "Move back", .key = FW_KEY_S},
   [MOVE_LEFT] = {"left", "Move left", .key = FW_KEY_A},
   [MOVE_RIGHT] = {"right", "Move right", .key = FW_KEY_D},
   [SPRINT] = {"sprint", "Sprint", .key = 225, .alternate = 229},
   [LEAP] = {"jump", "Jump", .key = FW_KEY_SPACE},
   [INTERACT] = {"use", "Use / grab", .key = FW_KEY_E},
   [TOSS] = {"throw", "Throw / push", .key = FW_KEY_Q},
   [DISCARD] = {"drop", "Drop weapon", .key = FW_KEY_G},
   [RELOAD_GUN] = {"reload", "Reload", .key = FW_KEY_R},
   [FIRE_GUN] = {"attack", "Attack", .key = FW_MOUSE_LEFT},
   [AIM_GUN] = {"aim", "Aim", .key = FW_MOUSE_RIGHT},
   [STRIKE] = {"melee", "Melee", .key = FW_MOUSE_MIDDLE},
   [SUPPLIES] = {"supplies", "Debug supplies", .key = FW_KEY_B},
   [SLOT_ONE] = {"slot1", "Slot 1", .key = FW_KEY_1},
   [SLOT_TWO] = {"slot2", "Slot 2", .key = FW_KEY_2},
   [SLOT_THREE] = {"slot3", "Slot 3", .key = FW_KEY_3},
   [SLOT_FOUR] = {"slot4", "Slot 4", .key = FW_KEY_4},
   [SLOT_FIVE] = {"slot5", "Slot 5", .key = FW_KEY_5},
   // A single settings file follows the player between rooms. Reserve the
   // same names when the SDK does not append the corresponding solo rows.
   [GAME_BUTTONS] = {"rewind", "Rewind (solo)", .key = FW_KEY_BACKSPACE},
   {"rewind_forward", "Forward (solo)", .key = FW_KEY_TAB},
   {"save", "Save (solo)", .key = FW_KEY_F5},
   {"load", "Load (solo)", .key = FW_KEY_F6}
};

fw_binding_config_t controls_config(bool local, bool rewind, bool persist)
{
   return (fw_binding_config_t){
       .actions = controls, .count = COUNT(controls) - (local ? 2 : 0) - (rewind ? 2 : 0),
       .organization = "Grenville", .preferences_app = "GazNotIncluded",
       .file = persist ? "grenville-controls.txt" : NULL, .rewind_forward_key = FW_KEY_TAB};
}

void cancel_edit(App *g)
{
   if (g->editing)
      fw_bindings_cancel(g->game->input);
   g->editing = false;
}

bool gameplay_input(const fw_game_t *game, const fw_game_event_t *e)
{
   const App *g = game->state;
   if (g->scrubbing || (g->editing && e->type != FW_GAME_FOCUS_LOST))
      return false;
   if (e->type != FW_GAME_KEY_DOWN && e->type != FW_GAME_KEY_UP)
      return true;
   return !e->repeat && ((unsigned)e->action < GAME_BUTTONS || e->key == FW_KEY_RETURN ||
          e->key == FW_KEY_ESCAPE || e->key == FW_KEY_UP || e->key == FW_KEY_DOWN);
}

void message(App *g, const char *msg)
{
   snprintf(g->notice, sizeof g->notice, "%s", msg);
   g->ttl = 220;
}
void clear_controls(App *g, bool cancel)
{
   g->input.click = g->input.enter = false;
   g->input.aiming = false;
   g->input.focus = 0;
   g->input.hover = -1;
   memset(g->input.buttons, 0, sizeof g->input.buttons);
   if (cancel)
   {
      g->input.local.actions = CANCEL;
      g->input.local.buy = g->input.local.slot = 0;
   }
}
void go(App *g, int menu)
{
   if (menu == HOME && (g->opts.host || g->opts.joinMenu || g->opts.code || g->opts.connect) && !g->opts.headless)
   {
      fw_game_exit(g->game, OPEN_HOME);
      return;
   }
   cancel_edit(g);
   g->input.menu = menu;
   // A recorded overlay resolves the action now and applies its side
   // effects once, after the previous physics result has been published.
   if (g->menuInput)
   {
      if (menu != GAME)
      {
         g->input.local.actions = CANCEL;
         g->input.local.buy = g->input.local.slot = 0;
      }
      return;
   }
   g->startWhenReady = false;
   clear_controls(g, menu != GAME);
   if (g->game->window && !g->opts.style && !g->watching)
      fw_window_capture(g->game->window, menu == GAME);
}
void control(App *g)
{
   Cmd c = g->input.local;
   c.yaw = g->sim->yaw;
   c.pitch = g->sim->pitch;
   if (g->input.menu == GAME)
   {
      c.move = g->input.buttons[MOVE_AHEAD] - g->input.buttons[MOVE_BACK];
      c.strafe = g->input.buttons[MOVE_RIGHT] - g->input.buttons[MOVE_LEFT];
      c.run = g->input.buttons[SPRINT];
      c.fire = g->input.buttons[FIRE_GUN];
      c.ads = g->input.toggle ? g->input.aiming : g->input.buttons[AIM_GUN];
      c.use = g->input.buttons[INTERACT];
      c.toss = g->input.buttons[TOSS];
   }
   send_cmd(g, c);
   g->input.local.buy = g->input.local.actions = g->input.local.slot = 0;
}
void event(fw_game_t *game, const fw_game_event_t *e)
{
   App *g = game->state;
   resume_controls(g);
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
   if (e->type == FW_GAME_POINTER_MOVE && g->input.menu != GAME)
      g->pointerMoved = true;
   if (g->editing && e->type != FW_GAME_FOCUS_LOST)
   {
      if (down && k == FW_KEY_ESCAPE)
         cancel_edit(g);
      else if (e->type == FW_GAME_POINTER_MOVE || e->type == FW_GAME_POINTER_DOWN)
      {
         g->input.x = e->x;
         g->input.y = e->y;
         if (e->type == FW_GAME_POINTER_DOWN && e->button == 1)
            g->input.click = true;
      }
      return;
   }
   if (g->input.menu != JOIN && !gameplay_input(game, e))
      return;
   if (e->type == FW_GAME_FOCUS_LOST)
   {
      clear_controls(g, true);
      if (g->input.menu == GAME && !g->opts.style)
         go(g, PAUSE);
      return;
   }
   if (e->repeat)
      return;
   if (e->type == FW_GAME_POINTER_DOWN || e->type == FW_GAME_POINTER_UP || e->type == FW_GAME_POINTER_MOVE)
   {
      g->input.x = e->x;
      g->input.y = e->y;
   }
   if (down && k == FW_KEY_ESCAPE)
   {
      ui_sound(g, S_BACK);
      switch (g->input.menu)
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
            go(g, g->input.back);
            break;
         case ROOM:
            g->input.leave = true;
            break;
         case JOIN:
            go(g, HOME);
            break;
      }
      return;
   }
   if (g->input.menu != GAME)
   {
      if (e->type == FW_GAME_POINTER_DOWN && e->button == 1)
         g->input.click = true;
      if (down && k == FW_KEY_RETURN)
      {
         ui_sound(g, S_OK);
         g->input.enter = true;
      }
      if (down && g->input.menu == HOME && (k == FW_KEY_UP || k == FW_KEY_DOWN))
      {
         g->input.focus = (g->input.focus + (k == FW_KEY_UP ? 4 : 1)) % 5;
         g->input.hover = g->input.focus;
         ui_sound(g, S_TICK);
      }
      if (e->type == FW_GAME_POINTER_MOVE)
         g->input.hover = -1;
      if (down && g->input.menu == RESULTS && k == FW_KEY_RETURN && !g->guest)
         g->input.local.actions |= STOP;
      if (down && g->input.menu == PAUSE && k == FW_KEY_RETURN)
         go(g, GAME);
      if (down && g->input.menu == JOIN)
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
   Cmd *c = &g->input.local;
   if (e->type == FW_GAME_POINTER_MOVE)
   {
      float s = g->input.sens * (tanf(view_fov(g) * .5f) / tanf(37.5f * PI / 180));
      g->sim->yaw = remainderf(g->sim->yaw + s * e->dx, 2 * PI);
      g->sim->pitch = clamp(g->sim->pitch - s * e->dy, -1.51, 1.51);
   }
   if (e->type == FW_GAME_POINTER_WHEEL)
   {
      int n = slots(self(g));
      c->slot = 1 + (self(g)->sel + n + (e->dy > 0 ? -1 : 1)) % n;
   }
   int action = e->action;
   if ((unsigned)action >= GAME_BUTTONS)
      return;
   // A second binding may keep the same action held after the first
   // button comes up. Emit only the first press and last release.
   bool *held = &g->input.buttons[action];
   bool pressed = fw_game_event_pressed(e);
   if (*held == pressed || (!pressed && fw_game_action_down(game, action)))
      return;
   *held = pressed;
   if (action == FIRE_GUN)
      c->actions |= pressed ? DOWN : UP;
   if (action == TOSS)
   {
      // Send the displayed action on the ordered edge, independently of held samples.
      bool shove = !self(g)->hold && self(g)->action == ACT_RIDE;
      c->actions |= pressed ? (shove ? SHOVE : THROW) : DROP;
   }
   if (!pressed)
      return;
   if (action >= SLOT_ONE && action <= SLOT_FIVE)
      c->slot = action - SLOT_ONE + 1;
   switch (action)
   {
      case STRIKE: c->actions |= BASH; break;
      case AIM_GUN: g->input.aiming = !g->input.aiming; break;
      case DISCARD:
      case RELOAD_GUN:
         c->actions |= action == DISCARD ? DROP_WEAPON : RELOAD;
         g->input.aiming = false;
         break;
      case LEAP: c->actions |= JUMP; break;
      case INTERACT: c->actions |= USE; break;
      case SUPPLIES:
         if (g->sim->m.debug)
            go(g, SHOP);
         break;
   }
}
