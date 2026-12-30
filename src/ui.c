#include "grenville.h"
#include <stdarg.h>
typedef uint32_t Color;
#define INK 0x09151aff
#define CARD 0x0e1b21f7
#define TILE 0x25353bf2
#define PAPER 0xfff7e6ff
#define MUTE 0xafc3c6ff
#define SEA 0x99dfcaff
#define WARN 0xff7862ff
static const Color colors[] = {0xffb254ff, 0x8adea3ff, 0x67d9f7ff, 0xb5abffff, 0xff93a7ff};
static const char *const schemes[] = {"Orange", "Forest", "Ocean", "Midnight", "Rose"};
static Color accent(App *g)
{
   return colors[g->palette];
}
void set_palette(App *g, int palette)
{
   g->palette = clamp(palette, 0, COUNT(colors) - 1);
   fw_game_match_set_favorite_color(g->game, accent(g));
}
static void rect(App *g, float x, float y, float w, float h, float r, Color c)
{
   if (w <= 0 || h <= 0)
      return;
   fw_ui_rounded_rect(&g->ui, (fw_ui_rect_t){x, y, w, h}, r, c);
}
static void line(App *g, float x, float y, float a, float b, float t, Color c)
{
   fw_ui_line(&g->ui, x, y, a, b, t, c);
}
static void type(App *g, float x, float y, float size, Color c, int font, float gap, float align, const char *fmt, ...)
{
   char text[220];
   va_list args;
   va_start(args, fmt);
   vsnprintf(text, sizeof text, fmt, args);
   va_end(args);
   fw_ui_text(&g->ui, x - fw_ui_text_width(font, size, gap, text) * align, y, font, size, gap, c, text);
}
#define label(g, x, y, c, ...) type(g, x, y, 12, c, FW_UI_MONO, 1.45f, 0, __VA_ARGS__)
#define title(g, x, y, s, c, ...) type(g, x, y, s, c, FW_UI_HEADING, 0, 0, __VA_ARGS__)
#define bodytext(g, x, y, s, c, ...) type(g, x, y, s, c, FW_UI_BODY, 0, 0, __VA_ARGS__)
#define center(g, x, y, s, c, ...) type(g, x, y, s, c, FW_UI_HEADING, 0, .5, __VA_ARGS__)
#define endtext(g, x, y, s, c, ...) type(g, x, y, s, c, FW_UI_HEADING, 0, 1, __VA_ARGS__)
static bool over(App *g, float x, float y, float w, float h)
{
   float px = g->input.x / g->ui.scale, py = g->input.y / g->ui.scale;
   return px >= x && px < x + w && py >= y && py < y + h;
}
// The interactive items are drawn in the same order on each menu frame.
// Keep decorative hit tests and the default keyboard selection silent.
static bool highlight(App *g, bool hot)
{
   ++g->uiItem;
   if (hot)
      g->hotItem = g->uiItem;
   return hot;
}

static bool button(App *g, float x, float y, float w, float h, const char *msg, bool primary)
{
   bool hover = highlight(g, over(g, x, y, w, h));
   Color bg = primary ? (hover ? PAPER : accent(g)) : (hover ? 0x36505aff : TILE);
   rect(g, x, y, w, h, 3, bg);
   if (!primary)
      rect(g, x + 1, y, w - 2, 1, 0, 0xffffff1e);
   center(g, x + w * .5, y + h * .5 - 12, 18, primary ? INK : PAPER, "%s", msg);
   if (!hover || !g->input.click)
      return false;
   ui_sound(g, primary ? S_OK : S_CLICK);
   return true;
}
static void pine(App *g, float x, float y, float s, Color c)
{
   line(g, x, y, x, y - s, 1.7, c);
   for (int j = 0; j < 3; j++)
   {
      float t = y - s + j * s * .2f;
      for (int a = -1; a <= 1; a += 2)
         line(g, x, t, x + a * (s * .17 + j * s * .058), t + s * .32, 1.9, c);
   }
}
static void mark(App *g, int id, float x, float y, float size, Color c)
{
   float s = size / 24.f;
#define L(a, b, d, e) line(g, x + (a) * s, y + (b) * s, x + (d) * s, y + (e) * s, 1.85 * s, c)
#define O(a, b, r) rect(g, x + ((a) - (r)) * s, y + ((b) - (r)) * s, (r) * 2 * s, (r) * 2 * s, (r) * s, c)
   switch (id)
   {
      case 0:
         pine(g, x + 12 * s, y + 22 * s, 20 * s, c);
         break;
      case 1:
         L(2, 12, 12, 3);
         L(12, 3, 22, 12);
         L(5, 10, 5, 21);
         L(19, 10, 19, 21);
         L(5, 21, 19, 21);
         L(9, 21, 9, 14);
         L(9, 14, 14, 14);
         L(14, 14, 14, 21);
         break;
      case 2:
         L(12, 3, 21, 3);
         L(21, 3, 21, 21);
         L(21, 21, 12, 21);
         L(2, 12, 15, 12);
         L(10, 7, 15, 12);
         L(10, 17, 15, 12);
         break;
      case 3:
         for (int j = 0; j < 3; j++)
         {
            L(2, 5 + 7 * j, 22, 5 + 7 * j);
            O(j == 1 ? 16 : 7, 5 + 7 * j, 2.6);
         }
         break;
      case 4:
         L(4, 3, 4, 21);
         L(4, 3, 12, 3);
         L(4, 21, 12, 21);
         L(10, 12, 22, 12);
         L(17, 7, 22, 12);
         L(17, 17, 22, 12);
         break;
      case 5:
         L(9, 2, 5, 13);
         L(5, 13, 13, 13);
         L(13, 13, 10, 22);
         L(10, 22, 20, 10);
         L(20, 10, 12, 10);
         L(12, 10, 16, 2);
         L(16, 2, 9, 2);
         break;
      case 6:
         L(3, 8, 12, 3);
         L(12, 3, 21, 8);
         L(21, 8, 21, 17);
         L(21, 17, 12, 22);
         L(12, 22, 3, 17);
         L(3, 17, 3, 8);
         L(3, 8, 12, 13);
         L(12, 13, 21, 8);
         L(12, 13, 12, 22);
         break;
      case 7:
         rect(g, x + 2 * s, y + 9 * s, 20 * s, 6 * s, 1, c);
         rect(g, x + 9 * s, y + 2 * s, 6 * s, 20 * s, 1, c);
         break;
      case 8:
         for (int j = 0; j < 3; j++)
         {
            float dx = x + s * (3 + j * 7);
            rect(g, dx, y + 8 * s, 4 * s, 11 * s, 1, c);
            L(5 + j * 7, 4, 5 + j * 7, 8);
         }
         break;
      case 9:
         for (int j = 0; j < 3; j++)
         {
            L(4 + 6 * j, 18, 9 + 6 * j, 6);
         }
         break;
   }
#undef O
#undef L
}
static void glyph(App *g, int id, float x, float y, float w, float h, Color c)
{
   if (id == EAGLE)
   {
      id = PISTOL;
      c = 0xffcc55ff;
   }
   if (id > 0 && id <= APPLE)
   {
      fw_ui_stamp(&g->ui, (fw_ui_rect_t){x, y, w, h}, (fw_ui_rect_t){192 * (id % 5), 454 + 96 * (id / 5), 192, 96}, c);
   }
   else if (id)
      mark(g, id == CORE ? 6 : 8, x + w * .5 - 10, y + h * .5 - 10, 20, c);
   else
      line(g, x + w * .5 - 5, y + h * .5, x + w * .5 + 5, y + h * .5, 1.4, c);
}
static void menu_button(App *g, int i, const char *msg, int target)
{
   float y = 320 + i * 54;
   bool h = highlight(g, g->input.hover >= 0 ? g->input.hover == i : over(g, 77, y, 313, 49));
   bool selected = h || (i == g->input.focus && g->input.hover < 0 && !over(g, 77, 320, 313, 265));
   Color c = selected ? INK : PAPER;
   if (selected)
   {
      rect(g, 76, y, 312, 48, 2, accent(g));
      for (int z = 0; z < 3; z++)
         line(g, 367 + 5 * z, y + 18, 362 + 5 * z, y + 30, 1.7, 0x21342dff);
   }
   else
      rect(g, 77, y + 49, 311, 1, 0, 0xefdfbf27);
   mark(g, i, 94, y + 13, 22, selected ? INK : accent(g));
   title(g, 134, y + 10, 20, c, "%s", msg);
   if ((h && g->input.click) || (i == g->input.focus && g->input.enter))
   {
      if (!g->input.enter)
         ui_sound(g, S_OK);
      if (g->opts.offline && (i == 1 || target == JOIN))
      {
         fw_game_exit(g->game, target == JOIN ? OPEN_JOIN : OPEN_HOST);
         return;
      }
      if (target == ROOM || target == JOIN)
      {
         g->opts.host = i == 1;
         g->opts.joinMenu = target == JOIN;
         name_entry(g, false);
         return;
      }
      if (target == OPTIONS)
         g->input.back = HOME;
      if (target < 0)
         fw_game_exit(g->game, 0);
      else
         go(g, target);
   }
}
static void home(App *g)
{
   float w = g->ui.width, h = g->ui.height;
   for (int j = 0; j < 145; j++)
   {
      float u = j / 144.f;
      rect(g, j * 5, 0, 5, h, 0, 0x06131b00 | (int)(248 * (1 - u * u * (3 - 2 * u))));
   }
   for (int j = 0; j < 56; j++)
      rect(g, 0, h - 3 * (j + 1), w, 3, 0, 0x06131b00 | (int)(214 * powf(1 - j / 56.f, 1.4)));
   float y = 66;
   fw_ui_stamp(&g->ui, (fw_ui_rect_t){75, y, 316, 128}, (fw_ui_rect_t){9, 8, 716, 290}, PAPER);
   fw_ui_stamp(&g->ui, (fw_ui_rect_t){75, y + 134, 316, 51}, (fw_ui_rect_t){9, 315, 716, 117}, accent(g));
   type(g, 76, 266, 13, MUTE, FW_UI_MONO, 2.5, 0, "COOPERATIVE SURVIVAL");
   menu_button(g, 0, "Play solo", ROOM);
   menu_button(g, 1, "Host a room", ROOM);
   menu_button(g, 2, "Join with code", JOIN);
   menu_button(g, 3, "Settings", OPTIONS);
   menu_button(g, 4, "Quit", -1);
   label(g, 77, h - 56, MUTE, "UP / DOWN   Navigate     ENTER   Select");
   if (w > 810)
   {
      pine(g, w - 259, h - 42, 26, accent(g));
      pine(g, w - 270, h - 42, 17, accent(g));
      label(g, w - 231, h - 68, accent(g), "GRENVILLE");
      bodytext(g, w - 231, h - 48, 16, PAPER, "Hold out until dawn");
   }
}
static void backdrop(App *g, float w, float h, const char *name)
{
   float x = (g->ui.width - w) * .5, y = (g->ui.height - h) * .5;
   rect(g, 0, 0, g->ui.width, g->ui.height, 0, 0x031016b9);
   rect(g, x, y, w, h, 5, CARD);
   rect(g, x + 30, y + 73, w - 60, 1, 0, 0xe7ebde32);
   rect(g, x + 30, y + 30, 4, 31, 2, accent(g));
   title(g, x + 50, y + 23, 30, PAPER, "%s", name);
}
static void join(App *g)
{
   bool remote = g->opts.joinMenu || g->opts.code || g->opts.connect;
   bool code = remote && !g->opts.connect;
   bool solo = !remote && !g->opts.host;
   float h = code ? 412 : 312, x = g->ui.width / 2 - 215, y = (g->ui.height - h) / 2;
   backdrop(g, 490, h, remote ? "Join a room" : solo ? "Play solo" : "Host a room");
   fw_text_edit_t *draft = &g->nameDraft;
   fw_player_name_t check = fw_player_name_validate(draft->text, draft->bytes);
   fw_name_t value = {0};
   bool skip = solo && check.error == FW_NAME_EMPTY;
   if (!check.error)
      fw_name_set(&value, check.text, strlen(check.text));
   bool taken = g->nameRefused && fw_name_equal(&value, &g->rejectedName);
   bool valid = (!check.error || skip) && !draft->failed && !draft->composition && !taken;
   label(g, x, y + 95, MUTE, solo ? "PLAYER NAME / OPTIONAL" : "PLAYER NAME");
   endtext(g, x + 430, y + 90, 16, check.error == FW_NAME_TOO_LONG ? WARN : SEA, "%zu/32", check.count);
   if (g->input.click && over(g, x, y + 122, 430, 52))
      name_focus(g, false);
   rect(g, x, y + 122, 430, 52, 6, g->codeFocus ? TILE : accent(g));
   rect(g, x + 2, y + 124, 426, 48, 5, TILE);
   char preview[512];
   fw_text_edit_preview(draft, preview, sizeof preview);
   if (*preview)
      fw_ui_name(&g->ui, (fw_ui_rect_t){x + 14, y + 124, 402, 48}, 21, 0, draft->composition ? SEA : PAPER, preview);
   else if (!g->codeFocus)
      bodytext(g, x + 14, y + 134, 21, MUTE, "Type your name");
   const char *error = draft->failed ? "Edit failed. Correct the name and try again." :
                       taken ? "That name is already in use in this room." :
                       skip ? "Leave blank to use your survivor label." :
                       draft->composition ? "Finish composing your name." : fw_player_name_error(check.error);
   bodytext(g, x, y + 181, 15, valid ? MUTE : WARN, "%s", error);
   if (code)
   {
      label(g, x, y + 218, MUTE, "ROOM CODE");
      if (g->input.click && over(g, x, y + 243, 430, 52))
         name_focus(g, true);
      rect(g, x, y + 243, 430, 52, 6, g->codeFocus ? accent(g) : TILE);
      rect(g, x + 2, y + 245, 426, 48, 5, TILE);
      type(g, x + 14, y + 254, 21, PAPER, FW_UI_MONO, 1, 0, "%s%s", g->code, g->codeFocus ? "_" : "");
   }
   if (button(g, x, y + h - 78, 135, 48, "Back", false))
   {
      go(g, HOME);
      return;
   }
   if (!button(g, x + 145, y + h - 78, 285, 48, remote ? "Connect" : solo ? "Continue" : "Host", valid)
       && !g->input.enter)
      return;
   if (!valid)
   {
      name_focus(g, false);
      return;
   }
   if (code && strlen(g->code) < FW_NET_ROOM_MIN)
   {
      name_focus(g, true);
      message(g, "Enter the code from your host");
      return;
   }
   fw_game_text_input(g->game, NULL);
   if (g->opts.host || (g->opts.solo && g->opts.promptName))
   {
      *g->opts.pendingName = value;
      fw_game_exit(g->game, OPEN_NAMED);
      return;
   }
   g->input.chosen = value;
   if (remote)
   {
      if (code)
         g->opts.code = g->code;
      if (!network(g))
      {
         name_focus(g, false);
         return;
      }
      lobby(g);
   }
   else
   {
      save_player_name(g);
      if (!g->menuInput && !skip)
         fw_player_set_name(&g->input.players, 0, check.text);
   }
   go(g, ROOM);
}
static void room(App *g)
{
   Match *m = &g->sim->m;
   float w = g->ui.width, h = g->ui.height;
   float x = w > 965 ? w - 445 : w - 409;
   rect(g, x - 23, 23, 412, 658, 6, CARD);
   rect(g, x - 23, 23, 412, 3, 0, accent(g));
   label(g, x + 3, 46, accent(g), "GRENVILLE");
   title(g, x, 69, 33, PAPER, "Ready room");
   fw_lobby_status_t lobby = crew_lobby(g, false);
   int n = (int)lobby.players;
   bool ready = lobby.can_start;
   const fw_player_t *host = fw_player_host(&g->input.players.roster);
   const char *code = g->net ? fw_net_room_name(g->net) : NULL;
   bool automatic = g->connected && lobby.policy == FW_LOBBY_ALL_READY;
   const char *mode = automatic       ? "Starts when all ready"
                      : !g->net         ? "Solo session"
                      : g->guest      ? (g->connected ? "Connected" : "Connecting...")
                      : g->opts.cert  ? "Direct host"
                      : code && *code ? code
                                      : "Requesting code...";
   bodytext(g, x, 127, 17, SEA, "%s", mode);
   endtext(g, x + 363, 127, 17, PAPER, "%d / %d", n, MAXP - automatic);
   const fw_player_t *hovered = NULL;
   for (int j = automatic; j < MAXP; j++)
   {
      Player *p = m->player + j;
      const fw_player_t *player = fw_player_at(&g->input.players.roster, j);
      int cell = j - automatic;
      float px = x + (cell % 2) * 183, py = 154 + cell / 2 * 20;
      if (!player || !p->in)
      {
         rect(g, px, py, 177, 18, 3, 0x1c343d80);
         continue;
      }
      bool local = player->id == g->input.players.local;
      rect(g, px, py, 177, 18, 3, local ? 0x385058ff : TILE);
      fw_name_t name = fw_ui_player_label(&g->ui, player->id, &player->name);
      fw_ui_name(&g->ui, (fw_ui_rect_t){px + 5, py, 121, 18}, 13, 0, local ? accent(g) : PAPER,
                 fw_name_text(&name));
      endtext(g, px + 171, py + 1, 12, player == host || p->ready ? SEA : MUTE,
              "%s", player == host ? "HOST" : p->ready ? "RDY" : "...");
      if (over(g, px, py, 177, 18))
         hovered = player;
   }
   if (hovered)
   {
      rect(g, x - 5, 118, 374, 33, 4, INK);
      fw_name_t name = fw_ui_player_label(&g->ui, hovered->id, &hovered->name);
      fw_ui_name(&g->ui, (fw_ui_rect_t){x, 118, 364, 33}, 16, .5, PAPER, fw_name_text(&name));
   }
   label(g, x, 257, MUTE, "YOUR SURVIVOR");
   label(g, x + 186, 257, MUTE, "CLASS");
   if (button(g, x, 282, 175, 45, faces[g->input.local.avatar], false))
      go(g, WARDROBE);
   if (button(g, x + 185, 282, 175, 45, classes[g->input.local.role], false))
      go(g, ROLES);
   bodytext(
       g,
       x,
       338,
       15,
       MUTE,
       "%s",
       ((const char *[]){
           "Axe, frag and double grab strength",
           "M1911, Molotov, 6 HP and an extra slot",
           "Shotgun, two grenades and a headlamp"})[g->input.local.role]);
   label(g, x, 389, MUTE, "WAVES");
   title(g, x + 5, 417, 27, PAPER, "%02d", m->waves);
   if (!g->guest)
   {
      if (button(g, x + 70, 416, 48, 42, "-", false) && g->input.local.waves > 1)
         g->input.local.waves--;
      if (button(g, x + 125, 416, 48, 42, "+", false) && g->input.local.waves < 20)
         g->input.local.waves++;
   }
   label(g, x + 190, 389, MUTE, "DEBUG GEAR");
   if (button(g, x + 190, 416, 170, 42, m->debug ? "Enabled" : "Off", false) && !g->guest)
      g->input.local.actions |= FREE;
   n += m->bots;
   bodytext(g, x, 488, 16, MUTE, "%d doors   /   %d windows", n > 6 ? 4 : n > 3 ? 3 : 2, n > 6 ? 6 : n > 3 ? 4 : 2);
   if (m->debug)
   {
      char bots[32];
      snprintf(bots, sizeof bots, "AI crew   %d", m->bots);
      if (button(g, x + 190, 478, 170, 41, bots, false) && !g->guest)
         g->input.local.actions |= TOOL;
   }
   char loading[48];
   if (g->startWhenReady)
      snprintf(loading, sizeof loading, "Preparing characters  %d / %d", g->charactersReady, CHARACTER_COUNT);
   const char *action = g->guest ? (self(g)->ready ? "Cancel ready" : "Ready")
                        : g->startWhenReady ? loading
                        : ready ? "Start run" : "Waiting for crew";
   if (button(g, x, 536, 360, 57, action, true) || g->input.enter || g->startWhenReady)
   {
      if (g->guest)
      {
         if (g->connected)
            g->input.local.actions |= READY;
      }
      else if (ready && g->input.menu == ROOM && !g->input.leave &&
               (!g->net || fw_net_session_telemetry(g->net).state == FW_NET_ONLINE))
      {
         g->startWhenReady = g->charactersReady < CHARACTER_COUNT;
         if (!g->startWhenReady)
         {
            g->input.local.actions |= GO;
            // Record the command when it takes effect, even if Enter was several frames ago.
            g->menuInput = g->opts.managed;
         }
      }
   }
   if (button(g, x, 603, 360, 49, "Leave", false))
   {
      g->input.leave = true;
   }
   if (w > 965)
   {
      rect(g, 37, h - 119, 268, 78, 8, CARD);
      label(g, 58, h - 104, accent(g), "SURVIVOR   /   %02d", g->input.local.avatar + 1);
      const char *name = g->input.local.avatar < g->charactersReady ? faces[g->input.local.avatar] : "Loading...";
      title(g, 57, h - 83, 25, PAPER, "%s", name);
   }
}
static void wardrobe(App *g)
{
   float w = g->ui.width, h = g->ui.height, dy = h / fmaxf(5.4, 8.85 * h / w), dx = dy * 1.76;
   rect(g, 0, 0, w, 59, 0, 0x051218dd);
   rect(g, 0, 58, w, 1, 0, 0xccf9ff38);
   center(g, w / 2, 12, 23, PAPER, "Choose your survivor");
   if (w > 866)
   {
      mark(g, 0, 38, 16, 24, accent(g));
      label(g, 73, 20, accent(g), "GRENVILLE");
      type(g, w - 39, 20, 12, MUTE, FW_UI_MONO, 1.3, 1, "SURVIVOR   /   %02d", g->input.local.avatar + 1);
   }
   for (int i = 0; i < 10; i++)
   {
      float x = w * .5 + (i % 5 - 2) * dx, y = h * .5 + (i < 5 ? -.23 : 2.07) * dy;
      bool selected = i == g->input.local.avatar;
      bool hover = highlight(g, over(g, x - dx * .45, y - 1.69 * dy, dx * .9, 1.98 * dy));
      if (i >= g->charactersReady)
         center(g, x, y - dy, 15, MUTE, "Loading...");
      if (i % 5 != 4)
         rect(g, x + dx * .5, y - 1.58 * dy, 1, 1.56 * dy, 0, 0xd3e5f31a);
      if (selected || hover)
      {
         Color c = selected ? accent(g) : SEA;
         float l = x - dx * .39, r = x + dx * .39, top = y - 1.8 * dy;
         for (int side = 0; side < 2; side++)
         {
            float a = side ? r : l;
            line(g, a, top, a, top + 14, 2, c);
            line(g, a, top, a + (side ? -14 : 14), top, 2, c);
         }
      }
      rect(g, x - dx * .39, y, dx * .78, 39, 3, selected ? accent(g) : hover ? TILE : CARD);
      center(g, x, y + 8, 17, selected ? INK : PAPER, "%s", faces[i]);
      if (hover && g->input.click)
      {
         ui_sound(g, S_OK);
         g->input.local.avatar = i;
         go(g, ROOM);
      }
   }
   if (button(g, w * .5 - 88, h - 40, 176, 35, "Back", false))
      go(g, ROOM);
}
static void roles(App *g)
{
   float x = g->ui.width * .5 - 282, y = g->ui.height * .5 - 246;
   backdrop(g, 626, 492, "Choose your class");
   for (int i = 0; i < 3; i++)
   {
      float top = y + 89 + 106 * i;
      bool selected = i == g->input.local.role;
      bool hover = highlight(g, over(g, x, top, 566, 96));
      rect(g, x, top, 566, 96, 4, hover ? 0x304955ff : TILE);
      if (selected)
         rect(g, x, top + 1, 3, 94, 1, accent(g));
      glyph(g, ((int[]){AXE, PISTOL, FIELD})[i], x + 460, top + 45, 83, 41, selected ? accent(g) : MUTE);
      title(g, x + 20, top + 12, 22, selected ? accent(g) : PAPER, "%s", classes[i]);
      endtext(g, x + 545, top + 17, 16, SEA, "%s", i == SUPPORT ? "6 HP   /   5 slots" : "5 HP   /   4 slots");
      bodytext(
          g,
          x + 20,
          top + 48,
          15,
          PAPER,
          "%s",
          ((const char *[]){
              "Wood axe and frag grenade", "M1911 and Molotov", "Field shotgun, frag grenade and Molotov"})[i]);
      bodytext(
          g,
          x + 20,
          top + 69,
          15,
          MUTE,
          "%s",
          ((const char *[]){
              "Twice the force when moving furniture.",
              "An extra magazine pocket for each firearm.",
              "Carry a flashlight and light up nearby teammates."})[i]);
      if (hover && g->input.click)
      {
         ui_sound(g, S_OK);
         g->input.local.role = i;
         go(g, ROOM);
      }
   }
   if (button(g, x, y + 420, 566, 44, "Back", false))
      go(g, ROOM);
}
static void bindings_panel(App *g)
{
   fw_action_map_t *map = g->game->input;
   float x = g->ui.width * .5f - 312, y = g->ui.height * .5f - 335;
   backdrop(g, 684, 670, "Controls");
   if (button(g, x + 278, y + 21, 165, 40, "Movement", !g->bindingPage))
      g->bindingPage = 0;
   if (button(g, x + 452, y + 21, 172, 40, "Gear / solo", g->bindingPage))
      g->bindingPage = 1;
   label(g, x, y + 86, MUTE, "ACTION");
   label(g, x + 241, y + 86, MUTE, "PRIMARY");
   label(g, x + 437, y + 86, MUTE, "ALTERNATE");
   int first = 12 * g->bindingPage;
   for (int i = first; i < first + 12 && i < fw_bindings_count(map); ++i)
   {
      const fw_binding_t *b = fw_bindings_get(map, i, true);
      float py = y + 110 + (i - first) * 37;
      bodytext(g, x, py + 5, 17, i < GAME_BUTTONS ? PAPER : accent(g), "%s", b->label);
      for (int j = 0; j < 2; ++j)
      {
         bool listening = fw_bindings_listening(map) && g->bindingRow == i && g->bindingSlot == j;
         const char *key = fw_binding_key_name(j ? b->alternate : b->key);
         if (button(g, x + 241 + 196 * j, py, 187, 33, listening ? "Press input" : key, listening) &&
             fw_bindings_capture(map, i, j))
         {
            g->bindingRow = i;
            g->bindingSlot = j;
         }
      }
   }
   const char *msg = fw_bindings_message(map);
   bodytext(g, x, y + 562, 16, *msg ? WARN : MUTE, "%s", *msg ? msg :
            "Select a key or mouse button. Delete clears a slot. Esc cancels.");
   if (button(g, x, y + 598, 186, 44, "Defaults", false))
      fw_bindings_defaults(map);
   if (button(g, x + 196, y + 598, 186, 44, "Cancel", false))
      cancel_edit(g);
   if (button(g, x + 392, y + 598, 232, 44, "Apply", true))
   {
      // Solo shortcuts consume the event before it reaches the game menus.
      for (int i = GAME_BUTTONS; i < fw_bindings_count(map); ++i)
      {
         const fw_binding_t *b = fw_bindings_get(map, i, true);
         if (b->key == FW_MOUSE_LEFT || b->alternate == FW_MOUSE_LEFT ||
             b->key == FW_KEY_RETURN || b->alternate == FW_KEY_RETURN)
         {
            message(g, "Keep left click and Return available for menus");
            return;
         }
      }
      if (fw_bindings_apply(map))
         g->editing = false;
   }
}

static void settings(App *g)
{
   float x = g->ui.width * .5 - 262, y = g->ui.height * .5 - 335;
   backdrop(g, 588, 670, "Settings");
   label(g, x, y + 92, MUTE, "INTERFACE   /   %s", schemes[g->palette]);
   for (int i = 0; i < COUNT(colors); i++)
   {
      float px = x + 106 * i;
      rect(g, px, y + 122, 98, 35, 6, colors[i]);
      if (g->palette == i)
         center(g, px + 49, y + 126, 17, INK, "ON");
      if (highlight(g, over(g, px, y + 122, 98, 35)) && g->input.click)
      {
         ui_sound(g, S_CLICK);
         set_palette(g, i);
      }
   }
   for (int i = 0; i < 6; i++)
   {
      float py = y + 164 + i * 41;
      float *val = ((float *[]){&g->input.sens, &g->vol, &g->sfx, &g->ambience, &g->uiVol, &g->nameSize})[i];
      float unit = i ? .1f : .0003f;
      title(
          g,
          x,
          py + 6,
          18,
          PAPER,
          "%s",
          ((const char *[]){"Look sensitivity", "Master volume", "Effects", "Ambience", "Interface", "Teammate labels"})[i]);
      if (button(g, x + 260, py, 50, 37, "-", false))
         *val = clamp(*val - unit, i == 5 ? .5 : i ? 0 : unit, unit * (i && i != 5 ? 10 : 20));
      if (button(g, x + 470, py, 50, 37, "+", false))
         *val = fminf(*val + unit, unit * (i && i != 5 ? 10 : 20));
      center(g, x + 390, py + 6, 20, accent(g), "%d", (int)roundf(*val / unit) * (i ? 10 : 1));
   }
   title(g, x, y + 424, 18, PAPER, "Aim down sights");
   if (button(g, x + 260, y + 415, 260, 42, g->input.toggle ? "Toggle" : "Hold", false))
      g->input.toggle = !g->input.toggle;
   title(g, x, y + 470, 18, PAPER, "Spatial sound");
   if (button(g, x + 260, y + 461, 260, 42, g->headphones ? "Headphones" : "Speakers", false) &&
       !spatial_mode(g, !g->headphones))
      message(g, "Spatial audio unavailable");
   if (button(g, x, y + 527, 520, 48, "Controls and key bindings", false))
   {
      fw_bindings_begin_edit(g->game->input);
      g->bindingPage = 0;
      g->editing = true;
   }
   if (button(g, x, y + 591, 520, 48, "Done", true))
      go(g, g->input.back);
}
static void market(App *g)
{
   Match *m = &g->sim->m;
   float x = g->ui.width / 2 - 286, y = g->ui.height / 2 - 295;
   backdrop(g, 632, 590, "Supply counter");
   endtext(g, x + 565, y + 32, 19, SEA, "%d cores", m->balance);
   const char *tabs[] = {"Weapons", "Gear", "Upgrades"};
   for (int i = 0; i < 3; i++)
      if (button(g, x + 193 * i, y + 85, 185, 43, tabs[i], g->input.tab == i))
         g->input.tab = i;
   const int list[][12] = {
       {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12}, {AXE, FRAG, SMOKE, FIRE, APPLE, AMMO}, {GAS, REFILL, HEAL}};
   const char *reason = NULL;
   for (int i = 0; i < 12; i++)
   {
      int t = list[g->input.tab][i];
      if (!t)
         break;
      float px = x + 290 * (i % 2), py = y + 149 + 56 * (i / 2);
      int cost = m->debug ? 0 : item[t].price;
      bool owned = t >= GAS && (m->upgrades & (1 << (t - GAS))), can = !offer_error(m, self(g), t);
      bool hover = highlight(g, over(g, px, py, 279, 49));
      rect(g, px, py, 279, 49, 5, hover ? 0x38545dff : TILE);
      if (t <= AMMO)
         glyph(g, t, px + 9, py + 11, 54, 27, can ? PAPER : MUTE);
      else
         mark(g, t == GAS ? 5 : t == HEAL ? 7 : 8, px + 20, py + 13, 22, accent(g));
      title(g, px + 75, py + 13, 15, can ? PAPER : MUTE, "%s", item[t].name);
      if (owned)
         endtext(g, px + 264, py + 14, 14, SEA, "OWNED");
      else
         endtext(g, px + 264, py + 12, 18, can ? accent(g) : MUTE, "%d", cost);
      if (hover && !can)
         reason = offer_error(m, self(g), t);
      if (hover && g->input.click)
      {
         ui_sound(g, can ? S_CLICK : S_DENIED);
         if (can)
            g->input.local.buy = t;
      }
   }
   if (g->input.tab == 2)
   {
      bodytext(g, x, y + 305, 17, MUTE, "Premium Gas adds 30% speed, torque and jump height.");
      bodytext(g, x, y + 339, 17, MUTE, "Field Refill adds one spare magazine per gun each wave.");
      bodytext(g, x, y + 373, 17, MUTE, "Wave Healing restores 20% HP after each wave.");
   }
   bodytext(
       g,
       x,
       y + 515,
       15,
       reason ? WARN : SEA,
       "%s",
       reason               ? reason
       : g->sim->receiptTime > 0 ? g->sim->receipt
                            : "Shared balance   /   Throw cores into the intake");
   if (button(g, x + 443, y + 504, 126, 47, "Close", true))
      go(g, GAME);
}
// Show just the most imminent threat. The chevron marks its bearing even
// behind the camera, while the bar fills over the host's charge interval.
static void threat(App *g, float x, float y)
{
   Robot shown;
   const Robot *urgent = NULL;
   for (int i = 0; i < ENEMIES; i++)
   {
      const Robot *r = g->sim->m.enemy + i;
      if (!r->hp || r->timer <= 0 || (urgent && urgent->timer <= r->timer))
         continue;
      V d = sub(self(g)->pos, r->pos);
      if (r->kind == BOMB)
      {
         if (len(d) > 3)
            continue;
      }
      else if (r->kind == HEAVY)
      {
         if (len(d) > 2.2f || dot(unit(flat(d)), forward(r->yaw)) < .5f)
            continue;
      }
      else if (r->target != g->input.me)
         continue;
      urgent = r;
   }
   if (!urgent)
      return;
   // Select threats from confirmed gameplay and draw the same windup as the rig.
   float alpha = fw_game_alpha(g->game);
   shown = display_robot(g, (int)(urgent - g->sim->m.enemy), alpha);
   urgent = &shown;
   const char *name[] = {"", "LASER", "BLAST", "SLAM", "SHOTGUN"};
   Color color = urgent->kind == LASER ? 0x61dfffff : urgent->kind == DRONE ? SEA : 0xffaf5aff;
   V d = sub(urgent->pos, display_player(g, g->input.me, alpha).pos);
   float a = atan2f(d.x, -d.z) - g->sim->yaw;
   float dx = sinf(a), dy = -cosf(a);
   for (int j = -1; j <= 1; j += 2)
   {
      float u = x + dx * 64, v0 = y + dy * 64;
      line(g, u, v0, u - dx * 9 + j * dy * 8, v0 - dy * 9 - j * dx * 8, 5, INK);
      line(g, u, v0, u - dx * 9 + j * dy * 8, v0 - dy * 9 - j * dx * 8, 2.5f, color);
   }
   rect(g, x - 52, y - 162, 104, 31, 4, CARD);
   type(g, x, y - 158, 13, color, FW_UI_MONO, 1, .5f, "%s", name[urgent->kind]);
   rect(g, x - 43, y - 138, 86, 3, 1, TILE);
   rect(g, x - 43, y - 138, 86 * windup(urgent), 3, 1, color);
}
static void damage_feedback(App *g, float ratio, const Player *p)
{
   float w = g->ui.width, h = g->ui.height, x = w * .5f, y = h * .5f;
   if (ratio < .75)
   {
      for (int j = 0; j < 15; j++)
      {
         Color red = 0x8c101000 | (int)((.75 - ratio) * (15 - j) * 7);
         rect(g, j * 6, 0, 6, h, 0, red);
         rect(g, w - j * 6 - 6, 0, 6, h, 0, red);
         rect(g, 0, j * 6, w, 6, 0, red);
         rect(g, 0, h - j * 6 - 6, w, 6, 0, red);
      }
   }
   if (p->flash > 0)
   {
      float angle = p->hitDir - g->sim->yaw;
      for (int j = -10; j <= 10; j++)
      {
         float t = angle + j * .041;
         line(
             g,
             x + 109 * sinf(t),
             y - 109 * cosf(t),
             x + 109 * sinf(t + .041),
             y - 109 * cosf(t + .041),
             4,
             0xff443300 | (int)(p->flash * 370));
      }
   }
}

static void aim_feedback(App *g)
{
   const Player *p = self(g);
   const Match *m = &g->sim->m;
   float x = g->ui.width * .5f, y = g->ui.height * .5f;
   if (m->phase == WAVE)
      threat(g, x, y);
   if (camera_motion(g)->ads < ADS_ALIGNED)
   {
      for (int i = 0; i < 4; i++)
      {
         float u = cosf(i * PI / 2), b = sinf(i * PI / 2), dist = 4 + p->kick * 42;
         line(g, x + u * dist, y + b * dist, x + u * (dist + 6), y + b * (dist + 6), 2, PAPER);
      }
   }
   if (camera_motion(g)->hitTime > 0 || camera_motion(g)->killTime > 0)
      for (int i = 0; i < 4; i++)
      {
         int dx = i & 1 ? 1 : -1, dy = i & 2 ? 1 : -1;
         float r = camera_motion(g)->killTime > 0 ? 11 : 8;
         line(g, x + 4 * dx, y + 4 * dy, x + r * dx, y + r * dy, 2, camera_motion(g)->killTime > 0 ? WARN : PAPER);
      }
}

static void teammate_names(App *g, const fw_view_t *view)
{
   for (int i = 0; i < MAXP; ++i)
   {
      const Player *mate = g->sim->m.player + i;
      if (!mate->in || i == g->input.me)
         continue;
      V screen;
      if (!fw_view_project(view, add(mate->pos, up(mate->hp ? 1.1 : .4)), &screen))
         continue;
      float x = screen.x / g->ui.scale, y = screen.y / g->ui.scale;
      float size = 15 * (g->nameSize > 0 ? g->nameSize : 1);
      if (!mate->hp)
      {
         center(g, x, y, size, WARN, "%02d   REVIVE", i + 1);
         continue;
      }
      const fw_player_t *player = fw_player_at(&g->sim->roster, i);
      fw_name_t shown = player ? fw_ui_player_label(&g->ui, player->id, &player->name) : (fw_name_t){0};
      const char *name = player && !mate->bot ? fw_name_text(&shown) : faces[mate->avatar];
      char labelText[FW_PLAYER_NAME + 16];
      snprintf(labelText, sizeof labelText, "%02d   %s", i + 1, name);
      float width = fminf(18 * size, g->ui.width - 24);
      fw_ui_name(&g->ui, (fw_ui_rect_t){x - width * .5f, y, width, size * 1.4f}, size, .5f, SEA, labelText);
   }
}

// Only the first-person camera uses combat feedback. Inventory, prompts
// and menus belong to the live player and stay out of public reviews.
void combat_overlay(App *g, const fw_view_t *view, fw_frame_overlay_t *out)
{
   Player *p = self(g);
   fw_game_ui_begin(g->game, &g->ui);
   teammate_names(g, view);
   damage_feedback(g, p->hp / maxhp(p), p);
   if (p->hp)
      aim_feedback(g);
   out->ui = &g->ui;
}

static void hud(App *g, const fw_view_t *view)
{
   Match *m = &g->sim->m;
   Player shown = display_player(g, g->input.me, fw_game_alpha(g->game));
   Player *p = &shown;
   Gear *a = held(p);
   int gun = a->type;
   float w = g->ui.width, h = g->ui.height, x = w * .5, y = h * .5;
   float ratio = p->hp / maxhp(p);
   Color c = accent(g);
   teammate_names(g, view);
   if (m->power == POWER_BREAKER && m->ticks - m->powerTick < 120)
   {
      rect(g, x - 175, y - 135, 350, 74, 8, CARD);
      center(g, x, y - 127, 21, c, "Restore power");
      center(g, x, y - 96, 15, PAPER, "Reset the breaker at the north door");
   }
   damage_feedback(g, ratio, p);
   // A light edge and a dim backing keep the HUD readable against snow.
   rect(g, 24, 22, 242, 61, 3, 0x08151cd9);
   rect(g, 24, 22, 3, 61, 1, c);
   label(g, 42, 30, c, "%s", m->phase == WAVE ? "DEFEND" : m->phase == PREP ? "PREPARE" : "INTERMISSION");
   title(g, 41, 48, 20, PAPER, "Wave %02d", m->wave + (m->phase != WAVE));
   bodytext(g, 136, 52, 15, MUTE, "/ %02d", m->waves);
   rect(g, 171, 36, 1, 32, 0, 0xffffff35);
   if (m->phase == WAVE)
      endtext(g, 249, 40, 17, SEA, "%d left", left(g));
   else
   {
      int time = (m->clock + 59) / 60;
      type(g, 250, 36, 23, time <= 10 ? WARN : PAPER, FW_UI_MONO, 0, 1, "%d:%02d", time / 60, time % 60);
   }
   bool trouble = m->power == POWER_BREAKER || m->power == POWER_GENERATOR;
   rect(g, w - 272, 22, 248, 61, 3, 0x08151cd9);
   mark(g, 6, w - 258, 32, 15, SEA);
   label(g, w - 234, 31, SEA, "%d %s", m->balance, m->balance == 1 ? "CORE" : "CORES");
   mark(g, 5, w - 258, 54, 15, trouble ? c : MUTE);
   title(
       g,
       w - 234,
       50,
       16,
       trouble ? c : PAPER,
       "%s",
       ((const char *[]){"Power online", "Reset north breaker", "Start generator", "Generator running"})[m->power]);
   if (trouble)
   {
      V delta = sub(g->map->controls[m->power == POWER_BREAKER ? CONTROL_BREAKER : CONTROL_GENERATOR], p->pos);
      float bearing = remainderf(atan2f(delta.x, -delta.z) - g->sim->yaw, 2 * PI);
      center(
          g, x, 44, 16, PAPER, "%s   %dm   %s", bearing < -.16 ? "<" : "", (int)len(delta), bearing > .16 ? ">" : "");
   }
   if (!p->hp)
   {
      rect(g, x - 202, y - 54, 404, 108, 11, CARD);
      center(g, x, y - 42, 28, WARN, "Downed");
      center(g, x, y + 5, 16, PAPER, "A teammate can revive you");
      return;
   }
   if (g->sim->receiptTime > 0 && g->input.menu == GAME)
      center(g, x, 96, 16, SEA, "%s", g->sim->receipt);
   aim_feedback(g);
   if (p->action || p->hold)
   {
      const char *label = p->action == ACT_PROP ? "Grab" : p->action == ACT_EXIT ? "Dismount" : actions[p->action].name;
      const char *gesture = p->action == ACT_PROP ? "Hold " : "";
      if (is_control_action(p->action) && (unsigned)p->target < CONTROL_CAPACITY * FW_INTERACTION_SLOTS)
      {
         const fw_interaction_t *r = &g->map->actions[p->target / FW_INTERACTION_SLOTS][p->target % FW_INTERACTION_SLOTS];
         if (r->action == (unsigned)p->action)
         {
            if (*r->label)
               label = r->label;
            gesture = r->trigger == FW_INTERACT_HOLD ? "Hold " : r->trigger == FW_INTERACT_RELEASE ? "Release " : "";
         }
      }
      const char *key = fw_bindings_hint(g->game->input, INTERACT);
      rect(g, x - 198, y + 72, 396, 40, 6, CARD);
      if (p->hold)
         center(g, x, y + 80, 17, PAPER, "Release %s to let go", key);
      else if (p->action == ACT_RIDE)
         center(g, x, y + 80, 17, PAPER, "%s   Ride ATV     %s   Push", key, fw_bindings_hint(g->game->input, TOSS));
      else
         center(g, x, y + 80, 17, PAPER, "%s%s    %s", gesture, key, label);
   }
   if (p->load > 0 || p->charge > 0 || p->throwTime > 0)
   {
      float f = p->load > 0     ? 1 - p->load / (gun == APPLE ? 2 : item[gun].reload)
                : p->charge > 0 ? p->charge / .7
                                : p->throwTime / .4;
      center(
          g,
          x,
          y + 130,
          16,
          PAPER,
          "%s",
          p->load > 0 ? (gun == APPLE ? "Eating" : "Reloading")
          : f >= 1    ? "Release"
                      : "Charging");
      rect(g, x - 69, y + 161, 138, 4, 2, INK);
      rect(g, x - 69, y + 161, 138 * clamp(f, 0, 1), 4, 2, c);
   }
   float by = h - 86;
   rect(g, 24, by, 189, 63, 3, 0x08151cdb);
   mark(g, 7, 37, by + 11, 14, ratio < .4 ? WARN : SEA);
   title(g, 59, by + 5, 16, PAPER, "%s", classes[p->role]);
   endtext(g, 199, by + 6, 14, MUTE, "%g / %d", roundf(p->hp * 10) / 10, maxhp(p));
   for (int i = 0; i < maxhp(p); i++)
   {
      float step = 165.f / maxhp(p);
      rect(g, 37 + step * i, by + 32, step - 3, 8, 1, TILE);
      rect(g, 37 + step * i, by + 32, (step - 3) * clamp(p->hp - i, 0, 1), 8, 1, ratio < .4 ? WARN : SEA);
   }
   rect(g, 37, by + 48, 162, 3, 1, TILE);
   rect(g, 37, by + 48, 162 * p->stamina, 3, 1, PAPER);
   int n = slots(p);
   float size = fminf(76, (w - 447) / n);
   if (size < 55)
   {
      size = 69;
      by -= 73;
   }
   for (int i = 0; i < n; i++)
   {
      float px = x + (i - n * .5f) * size;
      bool sel = i == p->sel;
      Gear b = p->gear[i];
      float top = by + (sel ? 0 : 6);
      rect(g, px, top, size - 4, by + 63 - top, 2, sel ? 0x15222dfa : b.type ? 0x08151cdd : 0x08151c91);
      if (sel)
         rect(g, px, top, size - 4, 3, 0, c);
      rect(g, px + 5, top + 6, 14, 15, 2, sel ? c : 0x31434abb);
      center(g, px + 12, top + 5, 12, sel ? INK : PAPER, "%d", i + 1);
      if (b.n > 1)
         endtext(g, px + size - 11, top + 4, 13, PAPER, "x%d", b.n);
      glyph(g, b.type, px + 4, by + 26, size - 12, 32, sel ? c : b.type ? PAPER : 0xbac7c897);
   }
   rect(g, w - 207, h - 86, 183, 63, 3, 0x08151cdb);
   if (is_gun(gun))
   {
      title(g, w - 194, h - 84, 30, a->ammo ? PAPER : WARN, "%02d", a->ammo);
      title(g, w - 138, h - 72, 17, MUTE, "/ %d", reserve(p, a));
      mark(g, 8, w - 61, h - 71, 19, c);
      int n = pockets(p, a);
      int spare = reserve(p, a);
      for (int j = 0; j < (n ? n : 1); j++)
      {
         float size = 154.f / (n ? n : 1) - 2;
         float f = n ? (float)a->mag[j] / item[gun].cap : (float)spare / 20;
         rect(g, w - 193 + j * (size + 2), h - 29, size, 3, 0, TILE);
         if (f > 0)
            rect(g, w - 193 + j * (size + 2), h - 29, f * size, 3, 0, c);
      }
      bodytext(
          g,
          w - 193,
          h - 51,
          14,
          spare && a->ammo ? PAPER : WARN,
          !a->ammo && spare ? "%s   Reload" : "%s",
          !spare && !a->ammo ? "Restock   /   2 cores"
          : !a->ammo         ? fw_bindings_hint(g->game->input, RELOAD_GUN)
          : !spare           ? "Last magazine"
                             : item[gun].name);
   }
   else
   {
      title(g, w - 193, h - 76, 17, PAPER, "%s", item[gun].name);
      label(
          g,
          w - 193,
          h - 49,
          c,
          gun == CORE ? "%s   THROW" : "%s",
          gun == AXE     ? "HOLD TO CHARGE"
          : gun == CORE  ? fw_bindings_hint(g->game->input, TOSS)
          : gun == APPLE ? "EAT"
          : gun          ? "THROW"
                         : "MELEE");
   }
}
static void escape_menu(App *g)
{
   bool tools = g->sim->m.debug && !g->guest;
   float x = g->ui.width * .5 - 175, y = g->ui.height * .5 - (tools ? 280 : 170);
   backdrop(g, 410, tools ? 560 : 340, "Field menu");
   bodytext(g, x, y + 82, 16, MUTE, "The match continues while this is open.");
   if (button(g, x, y + 132, 350, 52, "Resume", true))
      go(g, GAME);
   if (button(g, x, y + 195, 350, 52, "Settings", false))
   {
      g->input.back = PAUSE;
      go(g, OPTIONS);
   }
   if (button(g, x, y + 258, 350, 52, g->guest ? "Leave run" : "End run", false))
   {
      if (!g->guest)
         g->input.local.actions |= STOP;
      else
         g->input.leave = true;
   }
   if (tools)
   {
      label(g, x, y + 337, accent(g), "DEBUG HOST   /   %s   FREE GEAR", fw_bindings_hint(g->game->input, SUPPLIES));
      if (button(g, x, y + 369, 169, 42, "Invincible", g->sim->m.invulnerable))
         g->input.debugCmd = 1;
      if (button(g, x + 179, y + 369, 171, 42, "Hold timer", g->sim->m.freeze))
         g->input.debugCmd = 2;
      if (button(g, x, y + 422, 169, 42, "+20 cores", false))
         g->input.debugCmd = 4;
      if (button(g, x + 179, y + 422, 171, 42, "Heal team", false))
         g->input.debugCmd = 5;
      if (button(g, x, y + 476, 350, 46, "Start next wave", true))
      {
         g->input.debugCmd = 3;
         go(g, GAME);
      }
   }
}
static void results(App *g)
{
   Match *m = &g->sim->m;
   int rows = 0;
   for (int i = 0; i < MAXP; i++)
      rows += m->player[i].joined;
   float h = 224 + rows * 38, x = g->ui.width * .5f - 306, y = (g->ui.height - h) * .5f;
   backdrop(g, 672, h, m->phase == WIN ? "Victory" : m->phase == LOSS ? "Defeat" : "Run ended");
   endtext(g, x + 612, y + 30, 20, accent(g), "Wave %d / %d", m->wave, m->waves);

   // Keep each column's heading and values on the same right edge.
   const float kills = x + 320, hits = x + 464, accuracy = x + 600;
   label(g, x + 12, y + 93, MUTE, "SURVIVOR");
   type(g, kills, y + 93, 12, MUTE, FW_UI_MONO, 1.45f, 1, "KILLS");
   type(g, hits, y + 93, 12, MUTE, FW_UI_MONO, 1.45f, 1, "HITS / SHOTS");
   type(g, accuracy, y + 93, 12, MUTE, FW_UI_MONO, 1.45f, 1, "ACCURACY");
   float py = y + 118;
   for (int i = 0; i < MAXP; i++)
   {
      const Player *p = m->player + i;
      if (!p->joined)
         continue;
      const fw_player_t *player = fw_player_at(&g->sim->roster, i);
      bool mine = player && player->id == g->input.players.local;
      rect(g, x, py, 612, 36, 3, mine ? TILE : 0xffffff08);
      const char *suffix = p->bot ? "AI" : p->in ? "" : "LEFT";
      fw_name_t name = player ? fw_ui_player_label(&g->ui, player->id, &player->name) : (fw_name_t){0};
      fw_ui_name(&g->ui, (fw_ui_rect_t){x + 12, py, *suffix ? 188 : 235, 36}, 17, 0,
                 mine ? accent(g) : PAPER, player ? fw_name_text(&name) : faces[p->avatar]);
      if (*suffix)
         endtext(g, x + 246, py + 9, 13, MUTE, "%s", suffix);
      endtext(g, kills, py + 7, 17, SEA, "%d", p->kills);
      endtext(g, hits, py + 7, 17, PAPER, "%d / %d", p->hits, p->shots);
      if (p->shots)
         endtext(g, accuracy, py + 7, 17, PAPER, "%.1f%%", 100.f * p->hits / p->shots);
      else
         endtext(g, accuracy, py + 7, 17, MUTE, "-");
      py += 38;
   }
   fw_match_view_t replay = fw_game_match_view(g->game);
   bool vote = g->guest && ready_votes(g) && self(g)->in;
   float w = g->guest && !vote ? 466 : 202, bottom = y + h - 78;
   if (replay.can_open)
   {
      if (button(g, x, bottom, w, 48, "View replay", true))
         fw_game_match_show(g->game);
   }
   else
      center(g, x + w / 2, bottom + 13, 16, MUTE,
             replay.available && !replay.failed_id ? "Preparing replay..." : "Replay unavailable");
   if (vote && (button(g, x + 214, bottom, 252, 48,
                       self(g)->ready ? "Waiting / cancel" : "Return to lobby", false) || g->input.enter))
      g->input.local.actions |= READY;
   if (!g->guest && button(g, x + 214, bottom, 252, 48, "Return to lobby", false))
      g->input.local.actions |= STOP;
   if (button(g, x + 478, bottom, 134, 48, "Leave", false))
      g->input.leave = true;
}
void overlay(fw_game_t *game, const fw_view_t *view, const fw_scene_draw_t *scene, fw_frame_overlay_t *out)
{
   (void)scene;
   App *g = game->state;
   atmosphere_resolution(game, view);
   fw_game_ui_begin_workspace(game, &g->ui);
   out->ui = &g->ui;
   if (g->opts.characters)
   {
      label(
          g,
          22,
          22,
          PAPER,
          "CHARACTER %02d / %02d     A D   Change model     F12   Animation     ESC   Exit",
          g->inspected + 1,
          ACTORS);
      return;
   }
   if (playing(g))
      viewmodel(g, view, fw_game_alpha(game), out);
   if (g->scrubbing)
      return;
   if (g->watching)
      g->input.click = g->input.enter = false;
   else if (g->opts.managed && (g->input.click || g->input.enter))
      g->menuInput = true;
   unsigned previous = g->hotItem;
   g->uiItem = g->hotItem = 0;
   MenuInput before = menu_state(&g->input);
   if (loading(g))
   {
      const fw_match_load_t *load = &g->input.flow.load;
      unsigned pending = load->required & ~load->loaded;
      float height = 106 + 23 * __builtin_popcount(pending);
      float x = g->ui.width / 2, y = (g->ui.height - height) / 2;
      rect(g, x - 210, y, 420, height, 6, CARD);
      center(g, x, y + 17, 24, PAPER, "Loading the lodge");
      center(g, x, y + 56, 17, SEA, "%d of %d loaded   /   %u s remaining",
             __builtin_popcount(load->loaded), __builtin_popcount(load->required),
             (load->remaining_ticks + FW_TICK_RATE - 1) / FW_TICK_RATE);
      for (; pending; pending &= pending - 1)
      {
         unsigned slot = __builtin_ctz(pending);
         const fw_player_t *p = fw_player_at(&g->input.players.roster, slot);
         bodytext(g, x - 185, y + 85, 16, MUTE, "Waiting for");
         fw_name_t name = p ? fw_ui_player_label(&g->ui, p->id, &p->name) : (fw_name_t){0};
         fw_ui_name(&g->ui, (fw_ui_rect_t){x - 88, y + 85, 274, 22}, 16, 0, PAPER,
                    p ? fw_name_text(&name) : "guest");
         y += 23;
      }
   }
   else if (g->editing)
      bindings_panel(g);
   else switch (g->input.menu)
   {
      case HOME:
         home(g);
         break;
      case ROOM:
         room(g);
         break;
      case JOIN:
         join(g);
         break;
      case WARDROBE:
         wardrobe(g);
         break;
      case OPTIONS:
         settings(g);
         break;
      case ROLES:
         roles(g);
         break;
      case GAME:
         hud(g, view);
         break;
      case PAUSE:
         escape_menu(g);
         break;
      case SHOP:
         market(g);
         break;
      case RESULTS:
         results(g);
         break;
   }
   if (g->pointerMoved && g->hotItem && g->hotItem != previous && !g->watching &&
       !g->input.click && !g->input.enter && before.menu == g->input.menu)
      ui_sound(g, S_TICK);
   g->pointerMoved = false;
   if (g->menuInput)
      stage_menu(g, before);
   if (g->guest && !g->connected && g->input.me > 0)
      center(g, g->ui.width / 2, 148, 19, WARN, "Waiting for host to reconnect...");
   else if (g->ttl > 0)
   {
      float x = g->ui.width / 2, y = g->ui.height - 63;
      rect(g, x - 270, y, 540, 40, 5, INK);
      center(g, x, y + 9, 16, WARN, "%s", g->notice);
   }
   g->input.click = g->input.enter = false;
}
