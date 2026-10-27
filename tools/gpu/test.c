/* The filter (filter.c) on the host, on test pictures: cc -O2 -o test test.c filter.c -lm && ./test
 * A T# here is an index into the pictures below.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <math.h>
#include <stdio.h>
#include <string.h>
typedef float float4 __attribute__((ext_vector_type(4)));
typedef int int4 __attribute__((ext_vector_type(4)));
typedef int int8 __attribute__((ext_vector_type(8)));
struct filter_k {
  int8 src;
  int4 samp;
  int8 dst;
  int mode;
  int w, h;
  float rw, rh;
  float sharp;
  float fxaa;
  int quality;
};
void filter_host(const struct filter_k *k, int x, int y);

#define W 64
#define H 64
static float4 g_img[3][H][W];

float4 LOAD_host(int8 t, int x, int y) { return g_img[t[0]][y][x]; }
void STORE_host(float4 c, int8 t, int x, int y) { g_img[t[0]][y][x] = c; }
static float4 at(int i, int x, int y) {
  x = x < 0 ? 0 : x >= W ? W - 1 : x, y = y < 0 ? 0 : y >= H ? H - 1 : y;
  return g_img[i][y][x];
}
float4 SAMPLE_host(int8 t, int4 s, float u, float v) { /* bilinear, clamped */
  (void)s;
  float x = u * W - 0.5f, y = v * H - 0.5f;
  int x0 = (int)floorf(x), y0 = (int)floorf(y);
  float fx = x - x0, fy = y - y0;
  return (at(t[0], x0, y0) * (1 - fx) + at(t[0], x0 + 1, y0) * fx) * (1 - fy) +
         (at(t[0], x0, y0 + 1) * (1 - fx) + at(t[0], x0 + 1, y0 + 1) * fx) * fy;
}

static int g_w = W, g_h = H; /* the drawn part */
static int g_q; /* FXAA's quality form */

static void run(float sharp, float fxaa) {
  struct filter_k k = {.src = {0}, .dst = {1}, .mode = 0, .w = g_w, .h = g_h, .rw = 1.0f / W,
                       .rh = 1.0f / H, .sharp = sharp, .fxaa = fxaa, .quality = g_q};
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++)
      filter_host(&k, x, y); /* the eye picture -> the copy */
  k.src[0] = 1, k.dst[0] = 0, k.mode = 1;
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++)
      filter_host(&k, x, y); /* the copy, filtered -> the eye picture */
}

/* a hard-edged diagonal-ish line (a jagged staircase) on a soft gradient, and a blurred square */
static void picture(void) {
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      float g = 0.2f + 0.3f * x / W;
      float v = (x < 32 && y < 3 * x / 2 - 4 && y > 3 * x / 2 - 12) ? 0.9f : g;
      if (x >= 40 && x < 56 && y >= 40 && y < 56)
        v = 0.7f;
      g_img[0][y][x] = (float4){v, v * 0.9f, v * 0.8f, 1};
    }
  /* blur the square's edges, as a lower resolution would */
  for (int y = 38; y < 58; y++)
    for (int x = 38; x < 58; x++)
      g_img[2][y][x] = (at(0, x - 1, y) + at(0, x + 1, y) + at(0, x, y - 1) + at(0, x, y + 1) +
                        at(0, x, y) * 4) / 8;
  for (int y = 38; y < 58; y++)
    for (int x = 38; x < 58; x++)
      g_img[0][y][x] = g_img[2][y][x];
}

static float diff(float4 (*a)[W], float4 (*b)[W], int x0, int y0, int x1, int y1) {
  float m = 0;
  for (int y = y0; y < y1; y++)
    for (int x = x0; x < x1; x++)
      for (int c = 0; c < 4; c++)
        m = fmaxf(m, fabsf(a[y][x][c] - b[y][x][c]));
  return m;
}

int main(void) {
  static float4 orig[H][W];
  int bad = 0;
  picture();
  memcpy(orig, g_img[0], sizeof orig);
  run(0, 0);
  float d = diff(g_img[0], orig, 0, 0, W, H);
  printf("off: the picture changed by at most %g (want 0)\n", d);
  bad |= d != 0;

  /* FXAA: the staircase's steps soften; the gradient (no edges) stays as it was */
  memcpy(g_img[0], orig, sizeof orig);
  run(0, 1);
  float flat = diff(g_img[0], orig, 34, 0, 38, 30);
  float edge = diff(g_img[0], orig, 0, 0, 32, 48);
  printf("fxaa: gradient changed by %g (want ~0), the staircase by %g (want > 0.1)\n", flat, edge);
  bad |= flat > 0.01f || edge < 0.1f;

  /* CAS: the blurred square's edge gets steeper; nothing leaves [0, 1]; flat areas stay */
  for (float s = 0.25f; s <= 1.0f; s += 0.75f) {
    memcpy(g_img[0], orig, sizeof orig);
    run(s, 0);
    float before = orig[48][40].x - orig[48][39].x, after = g_img[0][48][40].x - g_img[0][48][39].x;
    float lo = 1, hi = 0;
    for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++)
        for (int c = 0; c < 3; c++)
          lo = fminf(lo, g_img[0][y][x][c]), hi = fmaxf(hi, g_img[0][y][x][c]);
    float inside = diff(g_img[0], orig, 44, 44, 52, 52);
    printf("cas %.2f: the square's edge step %.3f -> %.3f, values %.3f..%.3f, its middle changed "
           "by %g\n", s, before, after, lo, hi, inside);
    bad |= after <= before || lo < 0 || hi > 1 || inside > 0.001f;
  }
  memcpy(g_img[0], orig, sizeof orig);
  run(0.5f, 1);
  printf("both: the staircase changed by %g\n", diff(g_img[0], orig, 0, 0, 32, 48));

  /* drawn 40 x 40 of it: what lies past that (the copy has old pixels there) changes nothing
   * inside */
  static float4 a[H][W];
  g_w = g_h = 40;
  for (int pass = 0; pass < 2; pass++) {
    memcpy(g_img[0], orig, sizeof orig);
    for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++)
        if (x >= 40 || y >= 40)
          g_img[0][y][x] = pass ? (float4){1, 0, 1, 1} : (float4){0, 0, 0, 1};
    for (int y = 0; y < H; y++) /* and the copy as an older frame left it */
      for (int x = 0; x < W; x++)
        g_img[1][y][x] = pass ? (float4){1, 1, 0, 1} : (float4){0, 0, 0, 1};
    run(0.5f, 1);
    if (!pass)
      memcpy(a, g_img[0], sizeof a);
  }
  d = diff(g_img[0], a, 0, 0, 40, 40);
  printf("drawn part only: changed by what lies past it by %g (want 0)\n", d);
  bad |= d != 0;
  g_w = W, g_h = H;

  /* a long shallow edge (a slope of 1 in 8, stepped as a renderer draws it): each form against
   * the edge drawn smooth (each pixel as much as it is covered); and the quality form on the rest */
  for (int q = 0; q < 2; q++) {
    g_q = q;
    static float4 ideal[H][W];
    for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++) {
        float yl = 20.0f + (float)x / 8.0f; /* the edge's height at the pixel's middle */
        float stepped = (float)y + 0.5f >= yl ? 0.8f : 0.2f; /* below it: bright */
        g_img[0][y][x] = (float4){stepped, stepped, stepped, 1};
        ideal[y][x] = (float4){0, 0, 0, 1};
        float cov = (float)y + 1.0f - yl; /* how much of the pixel lies below the edge */
        cov = cov < 0 ? 0 : cov > 1 ? 1 : cov;
        ideal[y][x].x = 0.2f + 0.6f * cov;
      }
    static float4 before[H][W];
    memcpy(before, g_img[0], sizeof before);
    float e0 = 0, e1 = 0;
    for (int y = 10; y < 40; y++)
      for (int x = 8; x < 56; x++)
        e0 += fabsf(before[y][x].x - ideal[y][x].x);
    run(0, 1);
    for (int y = 10; y < 40; y++)
      for (int x = 8; x < 56; x++)
        e1 += fabsf(g_img[0][y][x].x - ideal[y][x].x);
    printf("shallow edge, %s FXAA: off the smooth edge by %.1f as drawn, %.1f after\n",
           q ? "quality" : "console", e0, e1);
    bad |= e1 >= e0;
  }
  g_q = 1;
  memcpy(g_img[0], orig, sizeof orig);
  run(0, 1);
  float flat_q = diff(g_img[0], orig, 34, 0, 38, 30);
  printf("quality fxaa: gradient changed by %g (want ~0), the staircase by %g\n", flat_q,
         diff(g_img[0], orig, 0, 0, 32, 48));
  bad |= flat_q > 0.01f;
  g_q = 0;
  printf(bad ? "FAILED\n" : "ok\n");
  return bad;
}
