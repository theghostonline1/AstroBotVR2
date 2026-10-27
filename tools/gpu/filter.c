/* The eye pictures' filter, run on the GPU for each frame the game hands over (agent/filter.c):
 * FXAA for jagged edges, then CAS for sharpness, both in one pass, each with a strength.
 *
 * mode 0 copies an eye picture to a picture of our own (so the filter reads pixels it hasn't
 * written yet); mode 1 filters that copy back into the eye picture.
 *
 * FXAA is Timothy Lottes' FXAA 3.11: its console form (four corner samples, two or four along
 * the edge), or with `quality` its PC quality preset 12 (the edge followed up to 12 pixels each
 * way, and the pixel moved by where along it it lies); CAS is AMD's FidelityFX Contrast Adaptive
 * Sharpening (MIT licence), without scaling:
 * a 3x3 neighbourhood sharpened by as much as its contrast leaves room for. CAS's weights are
 * taken from the unfiltered neighbourhood and applied around the FXAA'd centre. The pictures are
 * read and written as UNORM (their sRGB values as they are).
 *
 * Built for the PS4's GPU (gfx701) by tools/gcn_cc.py into agent/filter_gcn.h; on the host,
 * tools/gpu/test.c runs the same code on test pictures.
 * SPDX-License-Identifier: GPL-3.0-or-later */
typedef float float2 __attribute__((ext_vector_type(2)));
typedef float float4 __attribute__((ext_vector_type(4)));
typedef int int4 __attribute__((ext_vector_type(4)));
typedef int int8 __attribute__((ext_vector_type(8)));

/* The constants for one dispatch, written by agent/filter.c (struct consts there). */
struct filter_k {
  int8 src;   /* T#: read (mode 0: the eye picture; mode 1: the copy) */
  int4 samp;  /* S#: bilinear, clamped to the edge */
  int8 dst;   /* T#: written (mode 0: the copy; mode 1: the eye picture) */
  int mode;   /* 0 copy, 1 filter */
  int w, h;   /* the picture's size */
  float rw, rh; /* 1 / its size */
  float sharp;  /* CAS: 0 off ... 1 the most */
  float fxaa;   /* FXAA: 0 off ... 1 all of it */
  int quality;  /* 1: FXAA's PC quality form */
};

#ifdef __AMDGPU__
#define K __attribute__((address_space(4))) const struct filter_k
float4 img_load(int dmask, int x, int y, int8 t, int te, int cp)
    __asm("llvm.amdgcn.image.load.2d.v4f32.i32");
float4 img_sample(int dmask, float u, float v, int8 t, int4 s, _Bool unorm, int te, int cp)
    __asm("llvm.amdgcn.image.sample.lz.2d.v4f32.f32");
void img_store(float4 c, int dmask, int x, int y, int8 t, int te, int cp)
    __asm("llvm.amdgcn.image.store.2d.v4f32.i32");
#define LOAD(t, x, y) img_load(15, (x), (y), (t), 0, 0)
#define SAMPLE(t, s, u, v) img_sample(15, (u), (v), (t), (s), 0, 0, 0)
#define STORE(c, t, x, y) img_store((c), 15, (x), (y), (t), 0, 0)
#define SQRT(x) __builtin_sqrtf(x)
#else
#define K const struct filter_k
float4 LOAD_host(int8 t, int x, int y);
float4 SAMPLE_host(int8 t, int4 s, float u, float v);
void STORE_host(float4 c, int8 t, int x, int y);
#define LOAD(t, x, y) LOAD_host((t), (x), (y))
#define SAMPLE(t, s, u, v) SAMPLE_host((t), (s), (u), (v))
#define STORE(c, t, x, y) STORE_host((c), (t), (x), (y))
float sqrtf(float);
#define SQRT(x) sqrtf(x)
#endif

static inline float mn(float a, float b) { return a < b ? a : b; }
static inline float mx(float a, float b) { return a > b ? a : b; }
static inline float4 mn4(float4 a, float4 b) {
  return (float4){mn(a.x, b.x), mn(a.y, b.y), mn(a.z, b.z), mn(a.w, b.w)};
}
static inline float4 mx4(float4 a, float4 b) {
  return (float4){mx(a.x, b.x), mx(a.y, b.y), mx(a.z, b.z), mx(a.w, b.w)};
}
static inline float sat(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static inline float luma(float4 c) { return c.x * 0.299f + c.y * 0.587f + c.z * 0.114f; }

/* a sample within the drawn part (w x h of the picture: the copy has nothing past it) */
static inline float4 sample_in(K *k, float u, float v) {
  float u1 = ((float)k->w - 0.5f) * k->rw, v1 = ((float)k->h - 0.5f) * k->rh;
  u = u < 0.5f * k->rw ? 0.5f * k->rw : u > u1 ? u1 : u;
  v = v < 0.5f * k->rh ? 0.5f * k->rh : v > v1 ? v1 : v;
  return SAMPLE(k->src, k->samp, u, v);
}

/* FXAA 3.11, console: the centre's colour, smoothed where it is on an edge */
static float4 fxaa(K *k, float u, float v, float4 m) {
  const float edge_threshold = 0.125f, edge_threshold_min = 0.05f, edge_sharpness = 8.0f;
  float hx = 0.5f * k->rw, hy = 0.5f * k->rh;
  float l_nw = luma(sample_in(k, u - hx, v - hy));
  float l_sw = luma(sample_in(k, u - hx, v + hy));
  float l_ne = luma(sample_in(k, u + hx, v - hy)) + 1.0f / 384.0f;
  float l_se = luma(sample_in(k, u + hx, v + hy));
  float l_m = luma(m);
  float l_max = mx(mx(l_ne, l_se), mx(l_nw, l_sw)), l_min = mn(mn(l_ne, l_se), mn(l_nw, l_sw));
  float range = mx(l_max, l_m) - mn(l_min, l_m);
  if (range < mx(edge_threshold_min, l_max * edge_threshold))
    return m; /* no edge */
  float sw_ne = l_sw - l_ne, se_nw = l_se - l_nw;
  float dx = sw_ne + se_nw, dy = sw_ne - se_nw, len = SQRT(dx * dx + dy * dy);
  if (len < 1e-6f)
    return m;
  dx /= len, dy /= len;
  float4 n1 = sample_in(k, u - dx * hx, v - dy * hy);
  float4 p1 = sample_in(k, u + dx * hx, v + dy * hy);
  float c = mn(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy) * edge_sharpness;
  float dx2 = c > 0 ? dx / c : 0, dy2 = c > 0 ? dy / c : 0;
  dx2 = dx2 < -2 ? -2 : dx2 > 2 ? 2 : dx2, dy2 = dy2 < -2 ? -2 : dy2 > 2 ? 2 : dy2;
  float4 n2 = sample_in(k, u - dx2 * 4 * hx, v - dy2 * 4 * hy);
  float4 p2 = sample_in(k, u + dx2 * 4 * hx, v + dy2 * 4 * hy);
  float4 a = n1 + p1, b = (n2 + p2) * 0.25f + a * 0.25f;
  float l_b = luma(b);
  if (l_b < l_min || l_b > l_max)
    b = a * 0.5f; /* the far samples crossed another edge: the near ones only */
  return b;
}

/* FXAA 3.11, PC quality preset 12 */
static float4 fxaa_q(K *k, float u, float v, float4 m) {
  const float edge_threshold = 0.166f, edge_threshold_min = 0.0833f, subpix = 0.75f;
  const float rx = k->rw, ry = k->rh;
  float l_m = luma(m);
  float l_s = luma(sample_in(k, u, v + ry)), l_e = luma(sample_in(k, u + rx, v));
  float l_n = luma(sample_in(k, u, v - ry)), l_w = luma(sample_in(k, u - rx, v));
  float range_max = mx(mx(mx(l_s, l_m), l_e), mx(l_n, l_w));
  float range_min = mn(mn(mn(l_s, l_m), l_e), mn(l_n, l_w));
  float range = range_max - range_min;
  if (range < mx(edge_threshold_min, range_max * edge_threshold))
    return m; /* no edge */
  float l_nw = luma(sample_in(k, u - rx, v - ry)), l_se = luma(sample_in(k, u + rx, v + ry));
  float l_ne = luma(sample_in(k, u + rx, v - ry)), l_sw = luma(sample_in(k, u - rx, v + ry));
  float l_ns = l_n + l_s, l_we = l_w + l_e;
  float edge_h = (l_nw + l_sw - 2 * l_w < 0 ? -(l_nw + l_sw - 2 * l_w) : l_nw + l_sw - 2 * l_w) +
                 2 * (l_ns - 2 * l_m < 0 ? -(l_ns - 2 * l_m) : l_ns - 2 * l_m) +
                 (l_ne + l_se - 2 * l_e < 0 ? -(l_ne + l_se - 2 * l_e) : l_ne + l_se - 2 * l_e);
  float edge_v = (l_sw + l_se - 2 * l_s < 0 ? -(l_sw + l_se - 2 * l_s) : l_sw + l_se - 2 * l_s) +
                 2 * (l_we - 2 * l_m < 0 ? -(l_we - 2 * l_m) : l_we - 2 * l_m) +
                 (l_nw + l_ne - 2 * l_n < 0 ? -(l_nw + l_ne - 2 * l_n) : l_nw + l_ne - 2 * l_n);
  int horz = edge_h >= edge_v;
  /* the subpixel blend, from how far the pixel stands from its neighbourhood */
  float subpix_b = ((l_ns + l_we) * 2 + (l_nw + l_sw + l_ne + l_se)) / 12 - l_m;
  float subpix_c = sat((subpix_b < 0 ? -subpix_b : subpix_b) / range);
  float subpix_f = (-2 * subpix_c + 3) * subpix_c * subpix_c;
  /* across the edge: the side with the steeper step */
  float l_1 = horz ? l_n : l_w, l_2 = horz ? l_s : l_e;
  float g_1 = l_1 - l_m, g_2 = l_2 - l_m;
  float ag_1 = g_1 < 0 ? -g_1 : g_1, ag_2 = g_2 < 0 ? -g_2 : g_2;
  int pair_1 = ag_1 >= ag_2;
  float gradient = mx(ag_1, ag_2);
  float step = horz ? ry : rx;
  if (pair_1)
    step = -step;
  float l_local = (pair_1 ? l_1 : l_2) + l_m; /* the luma at the edge's middle, twice */
  /* along the edge, both ways, from half a pixel across it */
  float bu = u, bv = v;
  if (horz)
    bv += step * 0.5f;
  else
    bu += step * 0.5f;
  float ou = horz ? rx : 0, ov = horz ? 0 : ry;
  static const float k_steps[5] = {1.0f, 1.5f, 2.0f, 4.0f, 12.0f};
  float nu = bu - ou * k_steps[0], nv = bv - ov * k_steps[0];
  float pu = bu + ou * k_steps[0], pv = bv + ov * k_steps[0];
  float gscaled = gradient * 0.25f, l_mm = l_m - l_local * 0.5f;
  float end_n = luma(sample_in(k, nu, nv)) - l_local * 0.5f;
  float end_p = luma(sample_in(k, pu, pv)) - l_local * 0.5f;
  int done_n = (end_n < 0 ? -end_n : end_n) >= gscaled;
  int done_p = (end_p < 0 ? -end_p : end_p) >= gscaled;
  for (int s = 1; s < 5 && !(done_n && done_p); s++) {
    if (!done_n) {
      nu -= ou * k_steps[s], nv -= ov * k_steps[s];
      end_n = luma(sample_in(k, nu, nv)) - l_local * 0.5f;
      done_n = (end_n < 0 ? -end_n : end_n) >= gscaled;
    }
    if (!done_p) {
      pu += ou * k_steps[s], pv += ov * k_steps[s];
      end_p = luma(sample_in(k, pu, pv)) - l_local * 0.5f;
      done_p = (end_p < 0 ? -end_p : end_p) >= gscaled;
    }
  }
  float dst_n = horz ? u - nu : v - nv, dst_p = horz ? pu - u : pv - v;
  int good_n = (end_n < 0) != (l_mm < 0), good_p = (end_p < 0) != (l_mm < 0);
  float span = dst_n + dst_p;
  int dir_n = dst_n < dst_p;
  float dst = dir_n ? dst_n : dst_p;
  float offset = span > 0 ? 0.5f - dst / span : 0;
  float good = (dir_n ? good_n : good_p) ? offset : 0;
  float px = mx(good, subpix_f * subpix_f * subpix);
  if (horz)
    v += px * step;
  else
    u += px * step;
  return sample_in(k, u, v);
}

/* one pixel of one dispatch */
static inline void filter_pixel(K *k, int x, int y) {
  if (x >= k->w || y >= k->h)
    return;
  if (k->mode == 0) {
    STORE(LOAD(k->src, x, y), k->dst, x, y);
    return;
  }
  float4 e = LOAD(k->src, x, y);
  float4 out = e;
  if (k->fxaa > 0) {
    float cu = ((float)x + 0.5f) * k->rw, cv = ((float)y + 0.5f) * k->rh;
    float4 f = k->quality ? fxaa_q(k, cu, cv, e) : fxaa(k, cu, cv, e);
    out = e + (f - e) * k->fxaa;
  }
  if (k->sharp > 0) {
    /* CAS: a b c / d e f / g h i, the edges of the picture repeated */
    int xl = x > 0 ? x - 1 : x, xr = x + 1 < k->w ? x + 1 : x;
    int yu = y > 0 ? y - 1 : y, yd = y + 1 < k->h ? y + 1 : y;
    float4 a = LOAD(k->src, xl, yu), b = LOAD(k->src, x, yu), c = LOAD(k->src, xr, yu);
    float4 d = LOAD(k->src, xl, y), f = LOAD(k->src, xr, y);
    float4 g = LOAD(k->src, xl, yd), h = LOAD(k->src, x, yd), i = LOAD(k->src, xr, yd);
    /* soft minimum and maximum: the cross, plus the cross and corners */
    float4 lo = mn4(mn4(mn4(d, e), mn4(f, b)), h), hi = mx4(mx4(mx4(d, e), mx4(f, b)), h);
    lo += mn4(lo, mn4(mn4(a, c), mn4(g, i)));
    hi += mx4(hi, mx4(mx4(a, c), mx4(g, i)));
    float peak = -1.0f / (8.0f - 3.0f * k->sharp); /* lerp(8, 5, sharp) */
    float4 w;
    float lo_c[3] = {lo.x, lo.y, lo.z}, hi_c[3] = {hi.x, hi.y, hi.z}, w_c[3];
    for (int ch = 0; ch < 3; ch++) {
      float amp = hi_c[ch] > 0 ? sat(mn(lo_c[ch], 2.0f - hi_c[ch]) / hi_c[ch]) : 0;
      w_c[ch] = SQRT(amp) * peak;
    }
    w = (float4){w_c[0], w_c[1], w_c[2], 0};
    float4 cross = b + d + f + h;
    float4 r = (cross * w + out) / (w * 4.0f + 1.0f);
    out = (float4){sat(r.x), sat(r.y), sat(r.z), e.w};
  }
  STORE(out, k->dst, x, y);
}

#ifdef __AMDGPU__
/* the entry point (tools/gcn_cc.py makes it an amdgpu_cs function; 8x8 groups) */
__attribute__((always_inline)) void filter_main(K *k, int gx, int gy, int tx, int ty) {
  filter_pixel(k, gx * 8 + tx, gy * 8 + ty);
}
#else
void filter_host(K *k, int x, int y) { filter_pixel(k, x, y); }
#endif
