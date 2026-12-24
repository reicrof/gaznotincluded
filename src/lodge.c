#include "grenville.h"

static V wood(float k)
{
   return mul(v(.56, .269, .116), k);
}
static void box(Lodge *l, V p, V s, V color, int tile, float a, float yaw)
{
   assert(l->n < COUNT(l->art));
   l->art[l->n++] = (fw_instance_t){p, a, s, yaw, color, tile};
}
static void solid(Lodge *l, V p, V s, float tilt)
{
   assert(l->ns < COUNT(l->solid));
   l->solid[l->ns++] = (Wall){p, s, tilt};
}
static void part(Lodge *l, int n, V p, float size, float yaw)
{
   int k = l->nm++;
   assert(k < COUNT(l->mesh));
   l->mesh[k] = n;
   l->xyz[k] = p;
   l->scale[k] = size;
   l->angle[k] = yaw;
}
static V along(bool side, float t, float y, float z)
{
   return side ? v(z, y, t) : v(t, y, z);
}
static void panel(Lodge *l, bool side, float z, float t, float w, float y, float h, int shutter)
{
   if (w <= 0 || h <= 0)
      return;
   solid(l, along(side, t, y + h / 2, z), along(side, w, h, .31f), 0);
   // A recessed backing keeps bright mist from leaking through plank joints.
   box(l, along(side, t, y + h * .5f, z), along(side, w, h, .27f), wood(.21f), FW_CONCRETE, 0, 0);
   int rows = (int)ceilf(h / .32f);
   for (int i = 0; i < rows; i++)
      box(l,
          along(side, t, y + (i + .5f) * h / rows, z),
          along(side, w, h / rows - .012f, .32f),
          shutter ? v(.16, .27, .28) : wood(.62f + .24f * noise(l->n)),
          FW_CONCRETE,
          0,
          0);
}
static void wall(Lodge *l, bool side, float z, float end, const float *gap, int n, const int *kind)
{
   float prev = -end;
   for (int i = 0; i <= n; i++)
   {
      float c = i < n ? gap[i] : end, w = i == n ? 0 : (kind[i] == 1 ? 1.55f : 1.34f);
      panel(l, side, z, (prev + c - w) * .5f, c - w - prev, 0, 4.7, 0);
      if (i == n)
         break;
      int k = kind[i];
      float bottom = k == 2 ? 1.12f : 0;
      if (k == 0)
         panel(l, side, z, c, w * 2, 0, 3.22f, 1);
      if (k == 2)
         panel(l, side, z, c, w * 2, 0, bottom, 0);
      panel(l, side, z, c, w * 2, 3.22f, 1.48f, 0);
      for (int d = -1; d <= 1; d += 2)
         box(l, along(side, c + d * w, 1.68, z), along(side, .19, 3.36, .54), wood(.32), FW_PANEL, 0, 0);
      box(l, along(side, c, 3.32, z), along(side, w * 2 + .4, .22, .58), wood(1.14), FW_CONCRETE, 0, 0);
      if (k == 2)
         box(l, along(side, c, 1.1, z), along(side, w * 2, .14, .6), wood(1.18), FW_CONCRETE, 0, 0);
      prev = c + w;
   }
}
static void place(App *g, int i, int kind, float x, float z, float angle)
{
   V size[] = {
       {.56, 1, .57},
       {1.92, .83, 1.05},
       {.78, 1.1, .78},
       {.79, .77, .8},
       {1.4, 1.95, .48},
       {2.17, 1, 1.01},
       {1.16, .68, 4.1},
       {2, 1, 1},
       {.98, .16, .22}};
   V s = size[kind];
   Furniture *f = &g->furn[i];
   *f = (Furniture){.pos = v(x, s.y * .5 + .01, z), .size = s, .kind = kind, .yaw = angle};
   g->m.prop[i] = (Pose){f->pos, {0, sinf(angle / 2), 0, cosf(angle / 2)}};
}
void build_lodge(App *g, int count)
{
   Lodge *l = &g->lodge;
   *l = (Lodge){0};
   int d = count <= 3 ? 2 : count <= 6 ? 3 : 4;
   l->doors = d;
   l->windows = 2 * (d - 1);
   V stone = v(.39, .39, .42), iron = v(.13, .17, .2), snow = v(.71, .82, .92), gold = v(3.6, 1.48, .39);
#define B(p, s, c) box(l, p, s, c, FW_CONCRETE, 0, 0)
#define S(p, s, c)       \
   do                    \
   {                     \
      solid(l, p, s, 0); \
      B(p, s, c);        \
   } while (0)
#define L(id, p, s)                        \
   do                                      \
   {                                       \
      assert(l->nl < COUNT(l->lights));    \
      l->lights[l->nl].box = l->n;         \
      l->lights[l->nl++].source = (id);    \
      box(l, p, s, gold, FW_SIGNAL, 0, 0); \
   } while (0)
   S(v(0, -.35, 0), v(122, .5, 122), snow);
   solid(l, v(0, -.105, 0), v(40, .21, 34), 0);
   for (int i = 0; i < 80; i++)
      B(v(i * .5 - 19.75, -.094, 0), v(.493, .19, 34), wood(.72 + .36 * noise(i)));
   wall(l, false, 15, 18, (float[]){-12, 0, 12}, 3, (int[]){2, 1, 2});
   wall(l, false, -15, 18, (float[]){-12, 0, 12}, 3, (int[]){d >= 3 ? 2 : 0, 1, d >= 3 ? 2 : 0});
   for (int sign = -1; sign <= 1; sign += 2)
   {
      wall(l, true, 18 * sign, 15, (float[]){-9, 0, 9}, 3, (int[]){d == 4 ? 2 : 0, d >= 3 + (sign > 0) ? 1 : 0, 0});
      wall(l, true, 7.4f * sign, 15, (float[]){-7, 7}, 2, (int[]){1, 1});
      // Door into each outer room via the side gallery.
      for (int z = -1; z <= 1; z += 2)
         panel(l, false, 0, sign * (12.7 + z * 3.33), 3.94, 0, 4.65, 0);
      // One layout drives the masonry plinths, timber, lamps and navigation.
      // Leave the centerline of each entrance and both sightlines through the windows open.
      float z = sign * 16.68f;
      B(v(0, 4.39, z), v(36.55, .36, .41), wood(.39));
      B(v(0, 4.61, z), v(36.7, .11, .49), wood(.83));
      for (int side = -1; side <= 1; side += 2)
         for (int j = 0; j < 5; j++)
         {
            float x = side * ((float[]){2.05, 6.41, 9.92, 14.12, 17.62})[j];
            S(v(x, 2.33, z), v(.34, 3.92, .34), wood(.76));
            S(v(x, .235, z), v(.56, .47, .56), stone);
            B(v(x, .485, z), v(.605, .086, .605), mul(stone, 1.22));
            B(v(x, .64, z), v(.383, .2, .383), iron);
            B(v(x, 4.08, z), v(.48, .25, .47), wood(.51));
            B(v(x, 3.9, z), v(.405, .105, .405), iron);
            B(v(x, 2.26, z + sign * .171), v(.065, 2.97, .011), wood(.62));
            for (int brace = -1; brace <= 1; brace += 2)
            {
               if (j == 4 && side == brace)
                  continue;
               box(l, v(x + .53 * brace, 3.79, z), v(.19, .19, 1.4), wood(.58), FW_CONCRETE, -brace * .74, PI * .5);
            }
            for (int band = 0; band < 2; band++)
               for (int b = -1; b <= 1; b += 2)
                  B(v(x + b * .107, band ? 3.895 : .64, z + sign * .204), v(.045, .045, .04), mul(stone, .93));
            if (j == 0 || j == 3)
            {
               B(v(x, 3.12, z + sign * .285), v(.084, .19, .36), iron);
               B(v(x, 2.89, z + sign * .46), v(.338, .064, .315), iron);
               // Columns run west to east, with the north lamp first in each pair.
               int column = j == 0 ? 1 : 0;
               if (side > 0)
                  column = 3 - column;
               L(LAMP_PORCH + 2 * column + (sign > 0), v(x, 2.646, z + sign * .46), v(.25, .426, .213));
               B(v(x, 2.4, z + sign * .46), v(.325, .065, .297), iron);
               for (int b = -1; b <= 1; b += 2)
                  B(v(x + .125 * b, 2.65, z + sign * .574), v(.029, .49, .035), iron);
            }
            B(v(x, 2.35, sign * 15.08), v(.265, 4.7, .56), wood(.38));
         }
      for (int j = -1; j <= 1; j += 2)
      {
         B(v(12 * j, 3.65, 15.29 * sign), v(3.52, .21, .6), wood(.44));
         B(v(12 * j, 3.78, 15.29 * sign), v(3.57, .08, .62), snow);
         B(v(12 * j, 1.145, 15.25 * sign), v(2.8, .045, .49), snow);
      }
      B(v(0, 3.87, 15.25 * sign), v(3.71, .86, .25), wood(.34));
      B(v(0, 3.87, 15.39 * sign), v(3.53, .69, .06), v(.025, .091, .087));
      for (int i = 0; i < 3; i++)
         for (int dir = -1; dir <= 1; dir += 2)
         {
            float size = i == 1 ? .535 : .365;
            box(l,
                v(.54 * (i - 1) + dir * size * .29, 3.86, 15.433 * sign),
                v(.047, .074, size),
                v(1.9, .87, .24),
                FW_CONCRETE,
                dir * .92,
                PI * .5);
         }
      for (int j = 0; j < 10; j++)
      {
         float x = sign * (j + .5f) * 1.8f, h = 4.65 * (1 - (j + .5f) * .1f);
         // Close both gables and approximate the pitched underside in
         // overlapping strips. The roof must stop steep drone recoil too.
         float roof = 6.91f + (9.65f - fabsf(x)) * tanf(.254f);
         solid(l, v(x, roof, 0), v(1.8f, .58f, 35.6f), 0);
         for (int end = -1; end <= 1; end += 2)
            solid(l, v(x, 4.7f + h * .5f, 15 * end), v(1.8f, h, .28f), 0);
         B(v(x, 4.7f + h * .5f, 15 * sign), v(1.8, h, .28), wood(.65));
         B(v(x, 4.7f + h * .5f, -15 * sign), v(1.8, h, .28), wood(.6));
      }
      box(l, v(sign * 9.65f, 6.91, 0), v(35.6, .36, 20.7), iron, FW_PANEL, sign * .254f, PI * .5f);
      box(l, v(sign * 9.65f, 7.18, 0), v(35.5, .23, 20.7), snow, FW_CONCRETE, sign * .254f, PI * .5f);
      for (int i = -4; i <= 4; i++)
      {
         box(l, v(sign * 9.2, 6.53, i * 4), v(.32, .34, 20.25), wood(.48), FW_CONCRETE, sign * .254f, PI * .5f);
         B(v(sign * 7.34, 2.37, i * 3.5), v(.45, 4.74, .42), wood(.4));
      }
      if (sign > 0)
         for (int i = -3; i <= 3; i++)
         {
            B(v(0, 4.64, i * 4.4), v(36.2, .32, .28), wood(.43));
            B(v(0, 6.83, i * 4.4), v(.23, 4.3, .21), wood(.6));
            if (i % 2 == 0)
            {
               B(v(0, 4.12, i * 4.4), v(.08, .9, .08), iron);
               L(LAMP_HALL + 1 + i / 2, v(0, 3.7, i * 4.4), v(.54, .27, .54));
            }
         }
      solid(l, v(45 * sign, 4, 0), v(2, 12, 92), 0);
      solid(l, v(0, 4, 45 * sign), v(92, 12, 2), 0);
      V ramp = v(sign * 26, .7, 6);
      solid(l, ramp, v(4, .32, 7), -.24f);
      box(l, ramp, v(4, .32, 7), wood(.9), FW_PANEL, -.24f, 0);
   }
   // Central fieldstone hearth, chimney and brass surround.
   S(v(-6.5, .21, 0), v(1.8, .42, 4.3), stone);
   S(v(-7, 4.5, 0), v(.68, 9, 3.8), stone);
   for (int i = 0; i < 17; i++)
      for (int j = -2; j <= 2; j++)
      {
         if (abs(j) < 2 && i < 4)
            continue;
         B(v(-6.6 + noise(i + j * 32) * .1, i * .46 + .64, j * .79),
           v(1.04, .435, .76),
           mul(stone, .65 + noise(i * 5 + j) * .52));
      }
   B(v(-6.34, 2.32, 0), v(1.45, .22, 4.31), wood(.4));
   for (int row = 0; row < 6; row++)
      for (int col = -2; col <= 2; col++)
         B(v(-6.59, .569 + row * .298, col * .472), v(.148, .279, .454), mul(stone, .16 + .15 * noise(5 * row + col)));
   for (int k = 0; k < 26; k++)
      box(l,
          v(-6.21 + .47 * noise(k), .44, .998 * (2 * noise(123 + k) - 1)),
          v(.081, .041, .046),
          v(2.6, .23, .013),
          FW_SIGNAL,
          0,
          k * .31);

   S(v(5.56, 1.12, -1), v(.97, 2.24, 1.52), iron);
   box(l, STORE, v(.31, .93, 1.21), v(1.21, .29, 3.2), FW_SIGNAL, 0, 0);
   B(v(4.97, 1.31, -1), v(.24, .61, .93), v(.05, .02, .09));
   S(v(4.8, .53, 1), v(1.05, 1.06, 1.1), wood(.45));
   box(l, BUTTON, v(.48, .18, .51), v(4, .04, .025), FW_SIGNAL, 0, 0);
   S(BREAKER, v(.85, .98, .42), iron);
   L(-1, add(BREAKER, v(0, .22, .22)), v(.53, .12, .08));
   S(GENERATOR, v(2.1, 1.95, 1.22), v(.85, .34, .05));
   for (int i = -1; i <= 1; i += 2)
      S(v(3 + i * 2, 1.7, -23.4), v(.25, 3.6, 3.1), wood(.56));
   S(v(3, 1.7, -25), v(4, 3.5, .2), wood(.5));
   S(v(3, 3.56, -23.3), v(4.9, .28, 4.6), iron);
   L(LAMP_SHED, v(3, 2.62, -22.2), v(.24, .25, .23));
   B(v(2.4, .05, -19), v(.11, .1, 8), iron);
   // Ten beds in five wooden double bunks.
   for (int i = 0; i < 5; i++)
   {
      float x = -16.5 + i * 1.88f;
      S(v(x, 1.03, -13.1), v(1.18, 2.06, 2.48), wood(.61));
      for (int j = 0; j < 2; j++)
      {
         B(v(x, .56 + 1.2 * j, -13.1), v(1.28, .23, 2.47), v(.14, .37, .43));
         B(v(x, .74 + 1.2 * j, -13.92), v(.91, .15, .55), snow);
         for (int k = -1; k <= 1; k += 2)
            B(v(x + k * .63, 1.18, -12.02 - j * 2.18), v(.105, 2.4, .105), wood(.37));
      }
   }
   for (int i = 0; i < 5; i++)
   {
      float x = 8.7f + i * 1.93;
      solid(l, v(x, .54, -13.96), v(1.85, 1.08, 1.33), 0);
      part(l, i % 2 ? 27 : 26, v(x, .55, -13.96), 1.3, 0);
      B(v(x, 2.45, -14.44), v(1.84, .96, .68), wood(1.04));
   }
   int n = 0;
   for (int i = 0; i < 6; i++)
   {
      float x = ((float[]){-3, 2.6, -12.4, 12.3, 12, -12.2})[i], z = ((float[]){6, -7, 7, -7, 7, -6})[i];
      place(g, n++, TABLE, x, z, 0);
      for (int j = 0; j < 4; j++)
         place(g, n++, CHAIR, x + (j & 1 ? .58 : -.58), z + (j < 2 ? 1.18 : -1.18), j < 2 ? PI : 0);
   }
   for (int i = 0; i < 2; i++)
      place(g, n++, COUCH, i % 2 ? -16 : 16, 4.1, i ? PI / 2 : -PI / 2);
   for (int i = 0; i < 2; i++)
      place(g, n++, SHELF, i % 2 ? 9 : -9, 3, 0);
   for (int i = 0; i < 4; i++)
      place(g, n++, i % 2 ? CRATE : BARREL, -5 + i * 3.36, 12, 0);
   place(g, n++, CANOE, 10, 21, .35);
   place(g, n++, WOODPILE, -11, 19, 0);
   for (int i = 0; i < 4; i++)
   {
      place(g, n, LOG, -6.23, -.61 + i * .4, .13 * (i % 2 ? 1 : -1));
      g->furn[n].pos.y = g->m.prop[n].pos.y = .514;
      n++;
   }
   assert(n == PROPS);
   for (int i = 0; i < 175; i++)
   {
      float a = i * 2.39996f, r = 26 + noise(4 * i) * 22;
      if (fabsf(r - 36) < 2)
         r += 4;
      float x = r * cosf(a), z = r * sinf(a), h = 5.3 + noise(i * 7) * 7.6;
      if ((fabsf(x) < 22 && fabsf(z) < 20) || (fabsf(x - 3) < 5 && z < -19 && z > -30) ||
          (fabsf(x) < 7 && z > 15 && z < 32) || (fabsf(fabsf(x) - 26) < 3 && fabsf(z - 6) < 6))
         continue;
      part(l, 14 + i % 3, v(x, h * .48, z), h, a);
      if (r < 44)
         solid(l, v(x, 1.8, z), v(.5, 4, .5), 0);
   }
   for (int i = 0; i < 80; i++)
   {
      float a = i * 2 * PI / 80, h = 7 + noise(i * 3) * 14;
      part(l, 17, v(48 * cosf(a), h * .21f, 48 * sinf(a)), h, a);
      float r = 24 + noise(750 + i) * 8;
      if (fabsf(r * cosf(a)) > 5)
         part(l, 28, v(r * cosf(a), .24, r * sinf(a)), .35 + noise(i + 99) * .7, a);
   }
   // Woven hearth rug, brass edging, wall panels and trestle details.
   V red = v(.45, .051, .028), ochre = v(.92, .57, .226), teal = v(.033, .145, .146);
   B(v(-3.37, .008, 0), v(4.25, .011, 6.2), red);
   for (int i = -1; i <= 1; i += 2)
   {
      B(v(-3.37, .018, 2.89 * i), v(4.2, .009, .085), ochre);
      B(v(-3.37 + 1.95 * i, .018, 0), v(.089, .009, 5.86), ochre);
      for (int j = -2; j <= 2; j++)
      {
         box(l, v(-3.37 + i * 1.43, .019, j * 1.09), v(.42, .01, .42), ochre, FW_CONCRETE, 0, PI * .25);
         box(l, v(-3.37 + i * 1.43, .026, j * 1.09), v(.25, .01, .25), teal, FW_CONCRETE, 0, PI * .25);
      }
      for (int j = 0; j < 3; j++)
      {
         float x = (3.22 + j * .85) * i;
         B(v(x, 2.23, -14.78), v(.74, 1.54, .102), wood(.28));
         B(v(x, 2.24, -14.712), v(.63, 1.38, .04), j == 1 ? red : teal);
         B(v(x, 2.24, -14.68), v(.47, .073, .035), ochre);
         B(v(x, 2.24, -14.68), v(.068, .55, .035), ochre);
      }
      for (int j = -1; j <= 1; j++)
      {
         B(v(i * 7.18, 1.1, j * 11.7), v(.11, .157, 4.5), wood(.33));
         B(v(i * 7.18, .13, j * 11.7), v(.14, .21, 4.5), wood(.37));
      }
      for (int j = 0; j < 6; j++)
      {
         float x = 2.95 + j * 2.64;
         B(v(i * x, 3.99, 15.26), v(.15, .73, .15), wood(.38));
         part(l, 31, v(i * x, 3.53, 15.52), .48, 0);
      }
   }
   for (int i = -1; i <= 1; i++)
   {
      float z = i * 8.8;
      for (int j = 0; j < 8; j++)
      {
         float a = j * PI * .25;
         V p = add(v(0, 3.82, z), mul(forward(a), .74));
         box(l, p, v(.63, .108, .1), iron, FW_PANEL, 0, -a);
         if (!(j % 2))
            L(LAMP_HALL + 1 + i, add(p, up(.153)), v(.09, .23, .09));
      }
   }

   if (g->m.debug)
      for (int j = 0; j < 3; j++)
      {
         float z = -4 - j * 1.45;
         S(v(-.86, .89, z), v(7.82, .18, 1.02), wood(.74));
         for (int k = -1; k <= 1; k += 2)
            S(v(-.86 + k * 3, .41, z), v(.24, .82, .8), iron);
      }
   for (int i = 0; i < 8; i++)
      B(v(13 + cosf(i * .785f), 0, 25 + sinf(i * .785f)), v(.45, .45, .45), stone);
   for (int i = 0; i < 3; i++)
      part(l, 21, v(13 + i * 1.19, .45, 27), 1, i * .23);
#undef B
#undef S
#undef L
}
