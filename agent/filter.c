/* The eye pictures' filter: sharpening (CAS, sharpen.txt) and smoothing of jagged edges (FXAA,
 * fxaa.txt), both off unless their file is there; the injector writes the values into
 * g_filter_cfg (with aniso.txt's, for aniso.c).
 *
 * Each frame the game hands over gets, before it goes to the headset, one compute buffer on Hmd2's
 * GPU queue: for each eye, a copy of the eye picture into a picture of our own, then the filter
 * (tools/gpu/filter.c) from that copy back into the eye picture. The queue runs in order, so
 * Hmd2's work for the refreshes that show the frame (submitted after the frame's flip) comes after
 * it. Between the steps, a label written once the step's stores are in memory, a wait for it on
 * the queue and the caches invalidated, as Linux's gfx7 compute rings sync.
 *
 * The game's GPU has to be done drawing first: the agent waits for the frame's label up to 2 ms,
 * and otherwise leaves the frame as it is. Each 10 s report gives the GPU time the filter took,
 * from two GPU timestamps, how long the frames waited and how many were left alone.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "vr2.h"
#include "filter_gcn.h"

#define WAIT_GAME_US 2000
#define NSLOT 2 /* command buffers in flight */
#define SHADER_SPACE 0x2000 /* before the slots */
_Static_assert(sizeof k_filter_gcn <= SHADER_SPACE, "the filter's shader outgrew its space");

/* struct filter_k in tools/gpu/filter.c */
struct consts {
  u32 src[8];
  u32 samp[4];
  u32 pad[4];
  u32 dst[8];
  s32 mode, w, h;
  float rw, rh, sharp, fxaa;
  s32 quality; /* FXAA's PC quality form (fxaa.txt 2) */
};
_Static_assert(sizeof(struct consts) == 128, "filter constants");
_Static_assert(__builtin_offsetof(struct consts, dst) == 64, "filter constants");
_Static_assert(__builtin_offsetof(struct consts, mode) == 96, "filter constants");

/* written by the injector (payload/main.c, by this symbol's name) into the agent before it
 * starts */
__attribute__((used)) struct filter_cfg g_filter_cfg;

struct __attribute__((aligned(256))) slot {
  struct consts k[2][2]; /* eye, step (copy, filter) */
  u32 cb[256];
  volatile u32 label; /* seq * 8 + step; seq * 8 + 4 when done */
  u32 pad;
  volatile u64 ts[2]; /* GPU clock at the start and the end */
};

static struct {
  float sharp, fxaa;
  u8 *mem; /* the shader, then the slots */
  u8 *tmp; /* the copy of one eye picture */
  u64 tmp_size;
  u32 pitch, h, tile; /* the eye pictures the copy was made for */
  u32 seq, accounted, failed, off;
  /* the 10 s report */
  u64 report_at, cal_cpu, cal_gpu, done_cpu, done_gpu;
  u32 n, n_gpu, skipped_late, skipped_busy, waited;
  u64 s_wait, s_gpu, gpu_max;
} g_f;

static u32 pm4(u32 op, u32 body) { return 0xc0000000u | ((body - 1) << 16) | (op << 8); }

/* RELEASE_MEM, gfx7 compute form: once the work before it is done and its stores are in memory,
 * 32 bits of `v` (data_sel 1) or the GPU's clock (data_sel 3) to `addr` */
static u32 release(u32 *cb, u32 n, u64 addr, u32 data_sel, u32 v) {
  cb[n++] = pm4(0x49, 6);
  cb[n++] = (1u << 16) | (1u << 17) | (1u << 15) | (5u << 8) | 0x14;
  cb[n++] = data_sel << 29;
  cb[n++] = (u32)addr, cb[n++] = (u32)(addr >> 32), cb[n++] = v, cb[n++] = 0;
  return n;
}

/* ACQUIRE_MEM over everything: the L1 texture caches and the constant cache, with `l2` the L2
 * and the instruction cache too */
static u32 acquire(u32 *cb, u32 n, int l2) {
  cb[n++] = pm4(0x58, 6);
  cb[n++] = (1u << 22) | (1u << 27) | (l2 ? (1u << 23) | (1u << 29) : 0);
  cb[n++] = 0xffffffffu, cb[n++] = 0xff, cb[n++] = 0, cb[n++] = 0, cb[n++] = 0x0a;
  return n;
}

/* the step before done: its label (its stores written back to memory, as RELEASE_MEM does), the
 * queue waiting for it (WAIT_REG_MEM, memory, equal), the L1 caches */
static u32 barrier(u32 *cb, u32 n, u64 label, u32 v) {
  n = release(cb, n, label, 1, v);
  cb[n++] = pm4(0x3c, 6);
  cb[n++] = 3 | (1u << 4);
  cb[n++] = (u32)label, cb[n++] = (u32)(label >> 32), cb[n++] = v, cb[n++] = 0xffffffffu;
  cb[n++] = 4;
  return acquire(cb, n, 0);
}

static u32 dispatch(u32 *cb, u32 n, const struct consts *k) {
  u64 a = (u64)k;
  cb[n++] = pm4(0x76, 3), cb[n++] = 0x240, cb[n++] = (u32)a, cb[n++] = (u32)(a >> 32);
  cb[n++] = pm4(0x15, 4);
  cb[n++] = ((u32)k->w + 7) / 8, cb[n++] = ((u32)k->h + 7) / 8, cb[n++] = 1, cb[n++] = 0x41;
  return n;
}

static u32 build(struct slot *s, u32 seq) {
  u32 *cb = s->cb, n = 0;
  u64 shader = (u64)g_f.mem, label = (u64)&s->label;
  n = acquire(cb, n, 1); /* the constants and the commands were written by the CPU */
  cb[n++] = pm4(0x76, 4), cb[n++] = 0x204, cb[n++] = 0, cb[n++] = 0, cb[n++] = 0; /* START */
  cb[n++] = pm4(0x76, 4), cb[n++] = 0x207, cb[n++] = 8, cb[n++] = 8, cb[n++] = 1; /* NUM_THREAD */
  cb[n++] = pm4(0x76, 3), cb[n++] = 0x20c; /* PGM_LO/HI */
  cb[n++] = (u32)(shader >> 8), cb[n++] = (u32)(shader >> 40);
  /* RSRC1: VGPR and SGPR blocks, float mode 0xc0, DX10 clamp; RSRC2: 2 user SGPRs, group x
   * and y, thread x and y */
  u32 rsrc1 = ((K_FILTER_GCN_VGPRS - 1) / 4) | (((K_FILTER_GCN_SGPRS - 1) / 8) << 6) |
              (0xc0u << 12) | (1u << 21);
  u32 rsrc2 = (2u << 1) | (1u << 7) | (1u << 8) | (1u << 11);
  cb[n++] = pm4(0x76, 3), cb[n++] = 0x212, cb[n++] = rsrc1, cb[n++] = rsrc2;
  n = release(cb, n, (u64)&s->ts[0], 3, 0);
  for (int eye = 0; eye < 2; eye++) {
    n = dispatch(cb, n, &s->k[eye][0]);
    n = barrier(cb, n, label, seq * 8 + eye * 2 + 1);
    n = dispatch(cb, n, &s->k[eye][1]);
    if (eye == 0)
      n = barrier(cb, n, label, seq * 8 + 2); /* before the copy of the right eye replaces it */
  }
  n = release(cb, n, (u64)&s->ts[1], 3, 0);
  /* and the queue held until it is all written: Hmd2's next work, submitted right after, reads
   * the eye pictures (and the next buffer the copy) */
  return barrier(cb, n, label, seq * 8 + 4);
}

static int setup(const u32 *t) {
  /* the copy: an eye picture's size, layout and tiling (its pitch, rows to 256 for the tiles) */
  u32 h = ((t[2] >> 14) & 0x3fff) + 1, pitch = ((t[4] >> 13) & 0x3fff) + 1;
  g_f.pitch = pitch, g_f.h = h, g_f.tile = (t[3] >> 20) & 0x1f;
  g_f.tmp_size = (u64)pitch * ((h + 255) & ~255u) * 4;
  g_f.mem = vr2_dalloc(SHADER_SPACE + NSLOT * sizeof(struct slot), 0x10000);
  g_f.tmp = g_f.mem ? vr2_dalloc(g_f.tmp_size, 0x200000) : 0;
  if (!g_f.tmp) {
    LOG("filter: no memory for it (%lu MB): off", g_f.tmp_size >> 20);
    return -1;
  }
  memcpy(g_f.mem, k_filter_gcn, sizeof k_filter_gcn);
  LOG("filter: %u KB of shader, a copy of %lu MB for the eye pictures (pitch %u)",
      (u32)(sizeof k_filter_gcn >> 10), g_f.tmp_size >> 20, pitch);
  return 0;
}

static struct slot *slot(u32 i) { return (struct slot *)(g_f.mem + SHADER_SPACE) + i; }

/* an eye picture's T#, read and written as its sRGB values (UNORM), `base` instead if not 0 */
static void view(u32 *out, const u32 *t, u64 base) {
  memcpy(out, t, 32);
  out[1] &= ~(0xfu << 26);
  if (base) {
    out[0] = (u32)(base >> 8);
    out[1] = (out[1] & ~0xffu) | (u32)((base >> 40) & 0xff);
  }
}

static void report(u64 now) {
  if (!g_f.report_at) {
    g_f.report_at = now + 10000000;
    return;
  }
  if (now < g_f.report_at)
    return;
  /* the GPU's clock against the processor's, from the first frame filtered to the last seen
   * done (seen up to a frame late: under 0.2% off over 10 s) */
  u64 gpu_hz = 0;
  if (g_f.cal_cpu && g_f.done_cpu > g_f.cal_cpu + 1000000 && g_f.done_gpu > g_f.cal_gpu)
    gpu_hz = (g_f.done_gpu - g_f.cal_gpu) * 1000000 / (g_f.done_cpu - g_f.cal_cpu);
  u64 avg = g_f.n_gpu ? g_f.s_gpu / g_f.n_gpu : 0;
  LOG("filter: %u frames sharpened %u%%, FXAA %u%% in the last 10 s; the GPU took %lu ticks a "
      "frame (longest %lu, %lu ticks a second: %lu us), %u waited for the game's GPU (%lu us "
      "on average), %u left alone as it wasn't done in %u us, %u as the filter was still busy",
      g_f.n, (u32)(g_f.sharp * 100 + 0.5f), (u32)(g_f.fxaa * 100 + 0.5f), avg, g_f.gpu_max,
      gpu_hz, gpu_hz ? avg * 1000000 / gpu_hz : 0, g_f.waited,
      g_f.waited ? g_f.s_wait / g_f.waited : 0, g_f.skipped_late, WAIT_GAME_US,
      g_f.skipped_busy);
  g_f.n = g_f.n_gpu = g_f.waited = g_f.skipped_late = g_f.skipped_busy = 0;
  g_f.s_wait = g_f.s_gpu = g_f.gpu_max = 0;
  g_f.report_at = now + 10000000;
}

/* the frame's eye pictures filtered, before they go to the headset; vw x vh of them are drawn */
void filter_frame(const struct vr_frame *f, u32 vw, u32 vh) {
  u64 now = sceKernelGetProcessTime();
  aniso_report(now);
  if (g_f.off)
    return;
  if (!g_f.mem) {
    g_f.sharp = g_filter_cfg.sharp, g_f.fxaa = g_filter_cfg.fxaa;
    if (g_f.sharp <= 0 && g_f.fxaa <= 0) {
      g_f.off = 1;
      return;
    }
    /* the first frames come before Hmd2 has submitted its own work, which is when its queue is
     * known (gen1.c): until then, left as they are */
    if (!gen1_queue_ready())
      return;
    if (setup(f->tsharp[0]) != 0) {
      g_f.off = 1;
      return;
    }
    LOG("filter: sharpening %u%% (sharpen.txt), FXAA %u%% (fxaa.txt, %s)",
        (u32)(g_f.sharp * 100 + 0.5f), (u32)(g_f.fxaa * 100 + 0.5f),
        g_filter_cfg.fxaa_q ? "quality" : "console");
  }
  report(now);
  /* both eye pictures as the copy was made for: 2D, 32 bits a pixel (8_8_8_8 or 2_10_10_10),
   * the same pitch, height and tiling, one mip level, no array slice; the drawn part a group at
   * least */
  const u32 *t = f->tsharp[0];
  u32 tw = (t[2] & 0x3fff) + 1, th = ((t[2] >> 14) & 0x3fff) + 1;
  for (int eye = 0; eye < 2; eye++) {
    const u32 *e = f->tsharp[eye];
    u32 dfmt = (e[1] >> 20) & 0x3f;
    if ((dfmt != 10 && dfmt != 9) || (e[3] >> 28) != 9 || (e[5] & 0x1fff) != 0 ||
        ((e[3] >> 12) & 0xff) != 0 ||
        ((e[4] >> 13) & 0x3fff) + 1 != g_f.pitch || ((e[2] >> 14) & 0x3fff) + 1 != g_f.h ||
        ((e[3] >> 20) & 0x1f) != g_f.tile || (e[2] & 0x3fff) + 1 != tw) {
      static u32 logged;
      if (logged++ < 4)
        LOG("filter: %s eye picture not as the copy was made for (format %u type %u slice %u "
            "pitch %u tiling %u): left alone", eye ? "right" : "left", dfmt, e[3] >> 28,
            e[5] & 0x1fff, ((e[4] >> 13) & 0x3fff) + 1, (e[3] >> 20) & 0x1f);
      return;
    }
  }
  if (vw < 8 || vh < 8 || vw > tw || vh > th)
    return;
  /* the slot's previous frame (NSLOT before this one) done on the GPU */
  u32 next = g_f.seq + 1;
  struct slot *s = slot(next % NSLOT);
  if (next > NSLOT) {
    u32 before = next - NSLOT;
    if (s->label != before * 8 + 4) {
      g_f.skipped_busy++;
      if (g_f.skipped_busy > 30 && g_f.n == 0) {
        LOG("filter: the GPU hasn't finished the filter for 30 frames: off");
        g_f.off = 1;
      }
      return;
    }
    if (g_f.accounted != before && s->ts[1] > s->ts[0]) { /* its GPU time, once (none if failed) */
      g_f.accounted = before;
      u64 d = s->ts[1] - s->ts[0];
      g_f.s_gpu += d, g_f.n_gpu++, g_f.gpu_max = d > g_f.gpu_max ? d : g_f.gpu_max;
      g_f.done_cpu = now, g_f.done_gpu = s->ts[1];
    }
  }
  /* the game's GPU done drawing the frame */
  if (f->label && !*f->label) {
    u64 t0 = now, t1 = now;
    while (!*f->label && (t1 = sceKernelGetProcessTime()) - t0 < WAIT_GAME_US)
      sceKernelUsleep(100);
    if (!*f->label) {
      g_f.skipped_late++;
      return;
    }
    g_f.waited++, g_f.s_wait += t1 - t0;
  }
  u32 seq = ++g_f.seq; /* = next */
  for (int eye = 0; eye < 2; eye++) {
    struct consts *c = &s->k[eye][0], *k = &s->k[eye][1];
    memset(c, 0, sizeof *c);
    view(c->src, f->tsharp[eye], 0);
    view(c->dst, f->tsharp[eye], (u64)g_f.tmp);
    memcpy(c->samp, f->sampler, 16);
    c->mode = 0, c->w = (s32)vw, c->h = (s32)vh;
    c->rw = 1.0f / (float)tw, c->rh = 1.0f / (float)th;
    c->sharp = g_f.sharp, c->fxaa = g_f.fxaa, c->quality = (s32)g_filter_cfg.fxaa_q;
    *k = *c;
    memcpy(k->src, c->dst, 32);
    memcpy(k->dst, c->src, 32);
    k->mode = 1;
  }
  u32 ndw = build(s, seq);
  __asm__ volatile("mfence" ::: "memory");
  int rc = gen1_submit_acb(s->cb, ndw);
  if (rc != 0) {
    s->label = seq * 8 + 4, s->ts[0] = s->ts[1] = 0; /* the slot free again, no GPU time */
    if (g_f.failed++ < 8)
      LOG("filter: frame %u: submit 0x%x", seq, rc);
    if (g_f.failed > 30) {
      LOG("filter: giving up");
      g_f.off = 1;
    }
    return;
  }
  g_f.n++;
  if (seq == 1) {
    /* the first: done on the GPU in time? (the timestamps calibrate from here) */
    for (int i = 0; i < 500 && s->label != seq * 8 + 4; i++)
      sceKernelUsleep(100);
    int done = s->label == seq * 8 + 4;
    LOG("filter: the first frame %s (label 0x%x, GPU clock %lu -> %lu)",
        done ? "done" : "NOT done in 50 ms: off", s->label, s->ts[0], s->ts[1]);
    g_f.cal_cpu = sceKernelGetProcessTime(), g_f.cal_gpu = s->ts[1];
    g_f.off = !done;
  }
}
