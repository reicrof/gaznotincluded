#include "grenville.h"

typedef fw_ui_rect_t Rect;
typedef struct
{
   Lighting *lighting;
   fw_ui_canvas_t *ui;
   float x, width, mouseX, mouseY, wheel;
   int sliders;
   bool draw, press;
} Panel;

static bool dirty(const Lighting *l)
{
   return memcmp(&l->saved, &l->draft, sizeof l->saved) != 0;
}

static bool hit(Panel *p, Rect r)
{
   return fw_ui_hit(&r, 1, p->mouseX, p->mouseY) == 0;
}

static void label(Panel *p, float y, const char *text, uint32_t color)
{
   if (p->draw)
      fw_ui_label(p->ui, (Rect){p->x, y, p->width, 22}, FW_UI_HEADING, 12, color, text);
}

static bool button(Panel *p, Rect r, const char *text, bool primary)
{
   bool hot = hit(p, r);
   if (p->draw)
   {
      fw_ui_theme_t *t = &p->ui->theme;
      fw_ui_rounded_rect(p->ui, r, 3, primary ? t->accent : hot ? t->hover : t->control);
      r.x += (r.w - fw_ui_text_width(FW_UI_HEADING, 12, 0, text)) / 2;
      fw_ui_label(p->ui, r, FW_UI_HEADING, 12, primary ? t->on_accent : t->text, text);
   }
   return hot && p->press;
}

static int tabs(Panel *p, Rect r, const char *const names[], int count, int active)
{
   if (p->draw)
      fw_ui_segments(p->ui, r, names, count, active);
   if (p->press)
      for (int i = 0; i < count; i++)
         if (hit(p, fw_ui_segment(r, i, count)))
            return i;
   return active;
}

// One layout for pointer events and drawing. Capturing the row on press
// lets a drag reach both ends even when the pointer leaves the dock.
static bool slider(Panel *p, float y, const char *name, float *value, float low, float high, float step)
{
   int id = ++p->sliders;
   Lighting *l = p->lighting;
   Rect row = {p->x, y, p->width, 28};
   Rect track = {row.x + 78, y, row.w - 132, row.h};
   if (p->press && hit(p, track))
      l->drag = id;
   if (p->draw)
   {
      char text[24];
      snprintf(text, sizeof text, step == 1 ? "%.0f" : "%.2f", *value);
      fw_ui_label(p->ui, row, FW_UI_BODY, 13, p->ui->theme.text, name);
      fw_ui_slider(p->ui, track, (*value - low) / (high - low));
      fw_ui_label(p->ui, (Rect){track.x + track.w + 5, y, 49, row.h}, FW_UI_MONO, 12, p->ui->theme.text, text);
   }
   else if (l->drag == id || (p->wheel && hit(p, row)))
   {
      float raw = l->drag == id ? low + fw_ui_slider_fraction(track, p->mouseX) * (high - low)
                                : *value + copysignf(step, p->wheel);
      *value = clamp(roundf(raw / step) * step, low, high);
      l->status = NULL;
      return true;
   }
   return false;
}

static unsigned channel(float value)
{
   return (unsigned)roundf(255 * powf(value, 1 / 2.2f));
}

static unsigned swatch(V color)
{
   return (channel(color.x) << 24) | (channel(color.y) << 16) | (channel(color.z) << 8) | 255;
}

static void picker(Panel *p, float y, const char *name, V *color)
{
   // Gamma-encoded controls retain precision for very dark linear fog colors.
   float *channels[] = {&color->x, &color->y, &color->z};
   const char *names[] = {"Red", "Green", "Blue"};
   for (int i = 0; i < 3; i++)
   {
      float c = channel(*channels[i]);
      if (slider(p, y + 26 + 28 * i, names[i], &c, 0, 255, 1))
         *channels[i] = powf(c / 255, 2.2f);
   }
   if (p->draw)
   {
      unsigned rgb = swatch(*color);
      char code[12];
      snprintf(code, sizeof code, "#%06X", rgb >> 8);
      label(p, y, name, p->ui->theme.muted);
      fw_ui_label(p->ui, (Rect){p->x + p->width - 106, y, 64, 22}, FW_UI_MONO, 12, p->ui->theme.text, code);
      fw_ui_rounded_rect(p->ui, (Rect){p->x + p->width - 40, y + 2, 40, 18}, 3, rgb);
   }
}

// Restore the separate Fieldwork marker tree when leaving lamp editing.
static bool lamp_list(App *g, fw_editor_panel_t *e, Panel *p)
{
   Lighting *l = &g->lighting;
   float w = e->left.w - 6;
   if (l->page == LIGHT_ROOM || l->inspector || w <= 0)
      return false;
   fw_ui_canvas_t *ui = e->ui;
   fw_ui_theme_t *t = &ui->theme;
   Rect dock = e->left;
   dock.w = w;
   if (!p->draw && !hit(p, dock))
      return false;
   if (p->draw)
      fw_ui_rect(ui, dock, t->panel);
   const char *const groups[LAMP_COUNT] = {
       [LAMP_HALL] = "MAIN HALL", [LAMP_WING] = "SIDE ROOMS", [LAMP_PORCH] = "PORCH", [LAMP_DISPENSER] = "EQUIPMENT"};
   float y = dock.y, row = fminf(29, floorf((dock.h - 4 * 29) / LAMP_COUNT));
   for (int i = 0; i < LAMP_COUNT; i++)
   {
      if (groups[i])
      {
         if (p->draw)
            fw_ui_label(ui, (Rect){14, y, w - 20, 29}, FW_UI_HEADING, 11, t->muted, groups[i]);
         y += 29;
      }
      Rect r = {6, y, w - 12, row - 1};
      const Lamp *lamp = &l->draft.lamps[i];
      if (p->press && hit(p, r))
         l->selected = i;
      if (p->draw)
      {
         bool selected = l->selected == i;
         if (selected || hit(p, r))
            fw_ui_rounded_rect(ui, r, 3, selected ? 0x503b29ff : t->hover);
         fw_ui_rounded_rect(
             ui, (Rect){15, y + (row - 11) / 2, 10, 10}, 5, lamp->intensity ? swatch(lamp->color) : t->field);
         fw_ui_label(ui, (Rect){35, y, w - 46, row}, FW_UI_BODY, 13, selected ? t->accent : t->text, lamp_names[i]);
      }
      y += row;
   }
   return true;
}

static void scene_controls(Panel *p, bool lit)
{
   Lighting *l = p->lighting;
   LightSettings *s = &l->draft;
   label(p, 177, "AMBIENT BRIGHTNESS", p->ui->theme.muted);
   if (slider(p, 201, "Powered", &s->ambient[1], 0, 4, .01f))
      l->preview = GRID_ON;
   if (slider(p, 233, "Blackout", &s->ambient[0], 0, 4, .01f))
      l->preview = GRID_OFF;
   label(p, 277, "NIGHT SKY", p->ui->theme.muted);
   slider(p, 301, "Moonlight", &s->moon, 0, 4, .01f);
   slider(p, 333, "Fog density", &s->density, 0, 2, .01f);
   picker(p, 378, lit ? "POWERED FOG" : "BLACKOUT FOG", &s->fog[lit]);
}

static void lamp_controls(Panel *p, fw_editor_panel_t *e)
{
   Lighting *l = p->lighting;
   float x = p->x, w = p->width;
   if (button(p, (Rect){x, 173, 28, 26}, "<", false))
      l->selected = (l->selected + LAMP_COUNT - 1) % LAMP_COUNT;
   if (button(p, (Rect){x + w - 28, 173, 28, 26}, ">", false))
      l->selected = (l->selected + 1) % LAMP_COUNT;
   Lamp *lamp = &l->draft.lamps[l->selected];
   char name[64];
   snprintf(name, sizeof name, "%02d   %s", l->selected + 1, lamp_names[l->selected]);
   if (button(p, (Rect){x + 32, 173, w - 64, 26}, name, false))
   {
      e->camera->pitch = .25f;
      e->camera->eye = sub(lamp->position, mul(fw_camera_forward(*e->camera), 3));
   }
   if (l->page == LIGHT_POWER)
   {
      const char *const circuits[] = {"Always on", "Grid"};
      bool grid = tabs(p, (Rect){x, 211, w, 26}, circuits, 2, lamp->grid);
      if (grid != lamp->grid)
      {
         lamp->grid = grid;
         l->status = NULL;
      }
      if (button(p, (Rect){x, 245, w / 2 - 2, 26}, "Shadows", lamp->shadows))
      {
         lamp->shadows = !lamp->shadows;
         l->status = NULL;
      }
      if (button(p, (Rect){x + w / 2 + 2, 245, w / 2 - 2, 26}, "Grid flicker", lamp->flicker))
      {
         lamp->flicker = !lamp->flicker;
         l->status = NULL;
      }
      slider(p, 282, "Pulse", &lamp->pulse, 0, 1, .01f);
      slider(p, 314, "Rate", &lamp->frequency, 0, 20, .1f);
      slider(p, 346, "Phase", &lamp->phase, -12, 12, .1f);
      slider(p, 378, "Sway", &lamp->sway, 0, 2, .01f);
      slider(p, 410, "Sway rate", &lamp->swayFrequency, 0, 20, .1f);
      return;
   }
   slider(p, 210, "Intensity", &lamp->intensity, 0, 8, .01f);
   slider(p, 240, "Radius", &lamp->radius, .1f, 32, .1f);
   slider(p, 270, "X", &lamp->position.x, -45, 45, .05f);
   slider(p, 300, "Y", &lamp->position.y, 0, 15, .05f);
   slider(p, 330, "Z", &lamp->position.z, -45, 45, .05f);
   picker(p, 378, "LAMP COLOR", &lamp->color);
}

static void panel(App *g, fw_editor_panel_t *e, Panel *p)
{
   Lighting *l = &g->lighting;
   fw_ui_canvas_t *ui = e->ui;
   float width = e->right.w, start = e->right.x;
   float x = start + 15, w = width - 27, bottom = e->right.y + e->right.h;
   p->x = x;
   p->width = w;
   p->ui = ui;
   p->lighting = l;
   Rect header = {start + 6, e->right.y, width - 6, 26};
   if (l->inspector && e->selected)
      header.w -= 35;  // Keep Fieldwork's frame-selection button.
   const char *docks[] = {dirty(l) ? "Lighting *" : "Lighting", "Inspector"};
   l->inspector = tabs(p, header, docks, 2, l->inspector);
   if (l->inspector)
      return;

   if (p->draw)
      fw_ui_rect(ui, (Rect){header.x, header.y + header.h, header.w, bottom - header.y - header.h}, ui->theme.panel);
   bool lit = lighting_powered(g);
   label(p, 70, lit ? "GRID PREVIEW    /    POWERED" : "GRID PREVIEW    /    BLACKOUT", ui->theme.muted);
   const char *modes[] = {"Game", "On", "Off"};
   l->preview = tabs(p, (Rect){x, 94, w, 26}, modes, 3, l->preview);
   const char *pages[] = {"Room", "Lamps", "Power"};
   int page = tabs(p, (Rect){x, 133, w, 28}, pages, COUNT(pages), l->page);
   if (page != LIGHT_ROOM && l->page == LIGHT_ROOM && !lit)
      l->preview = GRID_ON;
   l->page = page;
   if (page != LIGHT_ROOM)
      lamp_controls(p, e);
   else
      scene_controls(p, lit);
   if (bottom >= 638)
   {
      if (page != LIGHT_ROOM && !lit && l->draft.lamps[l->selected].grid)
         label(p, 496, "Preview On to see the lamps", ui->theme.accent);
      else
         label(
             p,
             496,
             page != LIGHT_ROOM ? "Click name to focus. Scroll to fine-tune." : "Scroll a slider to fine-tune.",
             ui->theme.muted);
   }

   if (p->draw)
      fw_ui_rect(ui, (Rect){x, bottom - 112, w, 1}, ui->theme.border);
   bool personal = memcmp(&l->saved, &l->map, sizeof l->map) != 0;
   const char *status = l->status  ? l->status
                        : dirty(l) ? "Preview    /    Ctrl+S saves locally"
                        : personal ? "Using personal lighting"
                                   : "Using map defaults";
   label(p, bottom - 108, status, dirty(l) ? ui->theme.accent : ui->theme.muted);
   float row = bottom - 77;
   if (button(p, (Rect){x, row, 98, 27}, "Map defaults", false))
   {
      l->draft = l->map;
      l->status = NULL;
   }
   if (button(p, (Rect){x + 102, row, l->hasLocal ? 56 : w - 102, 27}, "Revert", false))
   {
      l->draft = l->saved;
      l->status = NULL;
   }
   if (l->hasLocal && button(p, (Rect){x + 162, row, w - 162, 27}, "Load local", false))
   {
      l->draft = l->local;
      l->status = NULL;
   }
   bool author = l->source[0] != 0;
   if (button(p, (Rect){x, bottom - 42, author ? 98 : w, 29}, "Save locally", !author))
      lighting_save(l);
   if (author && button(p, (Rect){x + 102, bottom - 42, w - 102, 29}, "Save map defaults", true))
      lighting_save_map(l);
}

// Project the actual light origins into the free camera view. A click on a
// lamp selects it without adding a marker to the native local layer.
static bool handles(App *g, fw_editor_panel_t *e, Panel *p)
{
   Lighting *l = &g->lighting;
   if (l->inspector || l->page == LIGHT_ROOM || !e->can_pick)
      return false;
   fw_view_t view = fw_game_view(g->game, *e->camera);
   int nearest = -1;
   float best = 11 * 11;
   for (int i = 0; i < LAMP_COUNT; i++)
   {
      V point;
      if (!fw_view_project(&view, l->draft.lamps[i].position, &point))
         continue;
      float x = point.x / e->ui->scale, y = point.y / e->ui->scale;
      if (x - 10 < e->view.x || y - 10 < e->view.y ||
          x + 10 >= e->view.x + e->view.w || y + 10 >= e->view.y + e->view.h)
         continue;
      float d = (x - p->mouseX) * (x - p->mouseX) + (y - p->mouseY) * (y - p->mouseY);
      if (d < best)
      {
         best = d;
         nearest = i;
      }
      if (p->draw)
      {
         bool active = l->selected == i;
         float r = active ? 8 : 5;
         fw_ui_rounded_rect(e->ui, (Rect){x - r, y - r, 2 * r, 2 * r}, r, 0x17191dd0);
         fw_ui_rounded_rect(
             e->ui,
             (Rect){x - r + 2, y - r + 2, 2 * r - 4, 2 * r - 4},
             r - 2,
             active ? e->ui->theme.accent : 0xf8f1dbce);
      }
   }
   if (nearest >= 0 && p->press)
      l->selected = nearest;
   return nearest >= 0;
}

static bool pointer_event(App *g, fw_editor_panel_t *e)
{
   Lighting *l = &g->lighting;
   const fw_game_event_t *input = &e->input;
   if (input->type == FW_GAME_FOCUS_LOST || input->type == FW_GAME_POINTER_UP)
   {
      l->drag = 0;
      return false;
   }
   if (!e->right.w)
      return false;
   Panel p = {.mouseX = input->x, .mouseY = input->y,
              .press = input->type == FW_GAME_POINTER_DOWN && input->button == 1,
              .wheel = input->type == FW_GAME_POINTER_WHEEL ? input->dy : 0};
   if (!l->drag)
   {
      if (input->type == FW_GAME_POINTER_MOVE)
         return false;
      if (lamp_list(g, e, &p) || (p.press && handles(g, e, &p)))
         return true;
      Rect dock = e->right;
      dock.x += 6;
      dock.w -= 6;
      if (l->inspector)
      {
         dock.h = 26;
         if (e->selected)
            dock.w -= 35;
      }
      if (!hit(&p, dock))
         return false;
   }
   panel(g, e, &p);
   return true;
}

bool lighting_panel(fw_game_t *game, fw_editor_panel_t *e)
{
   App *g = game->state;
   if (g->opts.shared)
      return false;
   Lighting *l = &g->lighting;
   switch (e->phase)
   {
      case FW_EDITOR_PANEL_OPEN:
      case FW_EDITOR_PANEL_CLOSE:
         l->open = e->phase == FW_EDITOR_PANEL_OPEN;
         l->preview = GRID_AUTO;
         l->previewTime = 0;
         l->previewStart = e->time.tick;
         l->drag = 0;
         if (l->open)
         {
            cancel_edit(g);
            // Leave the simulation untouched until the next game callback.
            l->releaseInput = true;
            if (g->input.menu == WARDROBE)
               *e->camera = camera(game, 1);
         }
         else
            l->releaseInput = true;
         break;
      case FW_EDITOR_PANEL_SELECTION:
         l->inspector = true;
         break;
      case FW_EDITOR_PANEL_INPUT:
         return pointer_event(g, e);
      case FW_EDITOR_PANEL_SAVE:
         // Fieldwork continues with its own write if the marker layer is dirty.
         if (!dirty(l) && (l->inspector || !e->right.w || e->dirty))
            return false;
         lighting_save(l);
         snprintf(e->message, sizeof e->message, "%s", l->status);
         return true;
      case FW_EDITOR_PANEL_DRAW:
         if (!g->net && l->page == LIGHT_POWER && !l->inspector)
            l->previewTime = fw_game_time_ms_since(e->time, l->previewStart) * .001;
         if (e->right.w)
         {
            if (!l->inspector)
               snprintf(e->message, sizeof e->message,
                        "%s    /    Right mouse to look    /    WASD to fly    /    F12 to return",
                        g->net ? "Multiplayer live" : "Solo paused");
            Panel p = {.draw = true, .mouseX = e->input.x, .mouseY = e->input.y};
            panel(g, e, &p);
            lamp_list(g, e, &p);
            handles(g, e, &p);
         }
         break;
   }
   return false;
}
