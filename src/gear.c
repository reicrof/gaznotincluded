#include "grenville.h"
const char *const classes[] = {"Assault", "Support", "Engineer"};
const char *const faces[] =
    {"Scout", "Ranger", "Guide", "Outlaw", "Mechanic", "Attendant", "Clerk", "Musician", "Santa", "Shopper"};
const Spec item[ITEMS] = {
    [EMPTY] = {"Fists", 0},
    [PISTOL] = {"M1911", 2, 7, 4, 1, 3, 1, .24, 1.5, 105, 240, 0, 0, .28, false},
    [EAGLE] = {"Gold Desert Eagle", 0, 7, 3, 5, 10, 1, .46, 1.85, 145, 470, .8, 0, .285, false},
    [NINE] = {"9mm Pistol", 3, 17, 2, 1, 3, 1, .24, 1.8, 90, 240, 1.4, 0, .28, false},
    [SNUB] = {"Snub Revolver", 3, 6, 4, 2, 3, 1, .45, 2.6, 70, 240, 2.2, 0, .25, false},
    [UZI] = {"Uzi", 5, 25, 3, 1, 3, 1, .1, 1.65, 120, 300, 3, 0, .54, true},
    [AK] = {"AK74", 7, 30, 2, 2, 3, 1, .26, 2.4, 137.5, 550, 2.3, 0, .95, true},
    [M4] = {"M4", 6, 30, 2, 1, 3, 1, .14, 2, 150, 600, 1.8, 0, .89, true},
    [SAW] = {"M249", 12, 60, 1, 1, 3, 1, .13, 4, 137.5, 550, 3.6, 0, 1.06, true},
    [SNIPER] = {"M107", 10, 5, 2, 3, 6, 1, 1.1, 3, 200, 800, 5, 0, 1.39, false},
    [HUNT] = {"Hunting Rifle", 7, 4, 4, 3, 3, 1, 1.35, 2.2, 175, 600, 3, 0, 1.16, false},
    [BENELLI] = {"Benelli M4", 6, 5, 0, 1, 3, 9, .6, .65, 20, 0, 5, 5, 1.03, false},
    [DOUBLE] = {"Over / Under", 4, 2, 0, 1, 2, 9, .35, 1.1, 22, 0, 4, 4, 1.19, false},
    [FIELD] = {"Field Shotgun", 4, 5, 0, 1, 2, 8, .95, .75, 26, 0, 3.5, 3.5, 1.12, false},
    [AXE] = {"Wood Axe", 2},
    [FRAG] = {"Frag", 2},
    [SMOKE] = {"Smoke", 1},
    [FIRE] = {"Molotov", 2},
    [APPLE] = {"Apple", 1},
    [CORE] = {"Core", 0},
    [AMMO] = {"Ammunition", 2},
    [GAS] = {"Premium Gas", 8},
    [REFILL] = {"Field Refill", 10},
    [HEAL] = {"Wave Healing", 12}};
// Visual rise (radians), travel (metres), ADS response per tick and relative inertia.
// These never move the host's aim or affect a round already in flight.
const Handling handling[ITEMS] = {
    [PISTOL] = {.147, .035, .30, .18},
    [EAGLE] = {.274, .061, .23, .38},
    [NINE] = {.105, .025, .33, .09},
    [SNUB] = {.223, .039, .31, .13},
    [UZI] = {.073, .021, .28, .26},
    [AK] = {.126, .038, .21, .54},
    [M4] = {.078, .027, .23, .42},
    [SAW] = {.080, .035, .14, .94},
    [SNIPER] = {.188, .069, .13, 1.00},
    [HUNT] = {.145, .048, .18, .61},
    [BENELLI] = {.154, .049, .20, .56},
    [DOUBLE] = {.210, .066, .17, .73},
    [FIELD] = {.178, .056, .19, .65}};
Gear equip(int t)
{
   Gear w = {.type = t, .n = t != EMPTY, .ammo = item[t].cap};
   for (int i = 0; i < item[t].mags; i++)
      w.mag[i] = w.ammo;
   if (is_shotgun(t))
      w.shells = 20;
   return w;
}
int pockets(Player *p, Gear *w)
{
   return item[w->type].mags + (p->role == SUPPORT && item[w->type].mags);
}
int reserve(Player *p, Gear *w)
{
   int n = w->shells;
   for (int i = 0; i < pockets(p, w); i++)
      n += w->mag[i];
   return n;
}
int reload_pocket(Player *p, Gear *w)
{
   if (!is_gun(w->type) || w->ammo >= item[w->type].cap)
      return -1;
   if (is_shotgun(w->type))
      return w->shells ? 5 : -1;
   int best = -1, amt = w->ammo;
   for (int i = 0; i < pockets(p, w); i++)
      if (w->mag[i] > amt)
      {
         best = i;
         amt = w->mag[i];
      }
   return best;
}
void reload_done(Player *p, Gear *w)
{
   int j = reload_pocket(p, w);
   if (j < 0)
      return;
   if (j == 5)
   {
      w->shells--;
      w->ammo++;
      if (reload_pocket(p, w) >= 0)
         p->load = item[w->type].reload;
   }
   else
   {
      int n = w->ammo;
      w->ammo = w->mag[j];
      w->mag[j] = n;
   }
}
bool refill(Player *p, bool one)
{
   bool ok = false;
   for (int j = 0; j < slots(p); j++)
   {
      Gear *w = &p->gear[j];
      if (!is_gun(w->type))
         continue;
      int cap = item[w->type].cap, old = reserve(p, w), budget = one ? cap : 999;
      if (is_shotgun(w->type))
         w->shells = clamp(w->shells + budget, 0, 20);
      for (int i = 0; i < pockets(p, w); i++)
      {
         int a = fminf(budget, cap - w->mag[i]);
         w->mag[i] += a;
         budget -= a;
      }
      ok |= old < reserve(p, w);
   }
   return ok;
}
bool give(Player *p, Gear w)
{
   int free = -1;
   for (int i = 0; i < slots(p); i++)
   {
      Gear *a = &p->gear[i];
      if (!a->type && free < 0)
         free = i;
      if (w.type == a->type && w.type != CORE)
      {
         if (w.type < FRAG || w.type > FIRE || a->n + w.n > 3)
            return false;
         a->n += w.n;
         return true;
      }
   }
   if (free < 0)
      return false;
   p->gear[free] = w;
   return true;
}
// Evaluate on a copy so the counter can explain rejected offers using
// exactly the same rules as the host. Commit inventory and price together.
static const char *order(Match *m, Player *p, int t)
{
   if (!p->hp || (!m->debug && p->action != ACT_SHOP))
      return "Move closer";
   if (t <= EMPTY || t >= ITEMS || t == CORE || t == EAGLE)
      return "Unavailable";
   if (t >= GAS)
   {
      if (m->upgrades & (1 << (t - GAS)))
         return "Owned";
   }
   else if (t == AMMO)
   {
      if (!refill(p, false))
         return "No refill needed";
   }
   else if (!give(p, equip(t)))
   {
      for (int i = 0; i < slots(p); i++)
         if (p->gear[i].type == t)
            return t >= FRAG ? "Full stack" : "Carried";
      return "No free slot";
   }
   if (!m->debug && m->balance < item[t].price)
      return "Need more cores";
   return NULL;
}
const char *offer_error(Match *m, Player *p, int t)
{
   Player preview = *p;
   return order(m, &preview, t);
}
bool buy(App *g, Player *p, int t)
{
   Match *m = &g->sim->m;
   Player next = *p;
   if (!playing(g) || order(m, &next, t))
      return false;
   *p = next;
   if (t >= GAS)
      m->upgrades |= 1 << (t - GAS);
   if (!m->debug)
      m->balance -= item[t].price;
   m->purchases++;
   m->lastBuyer = p - m->player;
   m->lastItem = t;
   cue(g, p->pos, p->pos, 0, S_BUY);
   return true;
}
