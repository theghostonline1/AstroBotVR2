/* The TV: what the headset shows, the way PS VR's reprojection put it on the main video output.
 *
 * With PS VR the reprojection drew the headset picture into the game's main port and flipped it,
 * and the processor unit showed it on the TV. With PS VR2 that port still goes to the TV, but
 * nothing flips it, so the TV kept the game's last 2D picture. Here every frame the game hands
 * over is cropped from its left eye texture into display buffers of our own on that port (a
 * small GCN compute dispatch on Hmd2's GPU queue, mirror.s) and flipped there.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "vr2.h"
#include "mirror_gcn.h"

#define NBUF 3
#define FIRST_INDEX 4     /* the game registers buffers 0-3 on its main port */
#define HALF_TAN_X 0.85f  /* the crop's horizontal field of view: 2 atan(0.85) = 80 degrees */

struct consts {
  u32 tsharp[8];
  u32 sampler[4];
  u32 vsharp[4];
  float u0, du, v0, dv;
  u32 pitch, pad[3];
};

static struct {
  volatile s32 port; /* the game's main port */
  u32 attr[10];      /* PS4 SceVideoOutBufferAttribute for our buffers */
  u32 w, h, pitch;   /* pitch in pixels */
  u8 *mem;           /* shader, constants, command buffer, label */
  u8 *buf[NBUF];
} g_m = {.port = -1};

void mirror_note_port(s32 port, const void *attr) {
  const u32 *a = attr;
  if (port < 0 || !a || g_m.port >= 0)
    return;
  memcpy(g_m.attr, a, sizeof g_m.attr);
  g_m.attr[1] = 1;               /* linear */
  g_m.attr[6] = 0;               /* no options */
  g_m.attr[5] = (a[3] + 63) & ~63u; /* pitch */
  g_m.w = a[3], g_m.h = a[4], g_m.pitch = g_m.attr[5];
  __atomic_store_n(&g_m.port, port, __ATOMIC_RELEASE);
  LOG("mirror: main port 0x%x, %ux%u format 0x%x", port, g_m.w, g_m.h, a[0]);
}

/* ---------------------------------------------------------------- GPU */
static u32 pm4(u32 op, u32 body) { return 0xc0000000u | ((body - 1) << 16) | (op << 8); }

/* compute command buffer: one dispatch of 8x8 thread groups, one pixel each, then the label
 * written once its stores are in memory */
static u32 build_acb(u32 *cb, u64 shader, u64 consts, u64 label, u32 seq) {
  u32 n = 0;
  /* ACQUIRE_MEM (gfx7 compute form): the constants were written by the CPU */
  cb[n++] = pm4(0x58, 6);
  cb[n++] = (1u << 22) | (1u << 23) | (1u << 27) | (1u << 29);
  cb[n++] = 0xffffffffu, cb[n++] = 0xff, cb[n++] = 0, cb[n++] = 0, cb[n++] = 0x0a;
  cb[n++] = pm4(0x76, 4), cb[n++] = 0x204, cb[n++] = 0, cb[n++] = 0, cb[n++] = 0; /* START */
  cb[n++] = pm4(0x76, 4), cb[n++] = 0x207, cb[n++] = 8, cb[n++] = 8, cb[n++] = 1; /* NUM_THREAD */
  cb[n++] = pm4(0x76, 3), cb[n++] = 0x20c, cb[n++] = (u32)(shader >> 8), cb[n++] = (u32)(shader >> 40);
  /* RSRC1: VGPR and SGPR blocks, float mode 0xc0, DX10 clamp; RSRC2: 2 user SGPRs, group x
   * and y, thread x and y */
  u32 rsrc1 = ((K_MIRROR_GCN_VGPRS - 1) / 4) | (((K_MIRROR_GCN_SGPRS - 1) / 8) << 6) |
              (0xc0u << 12) | (1u << 21);
  u32 rsrc2 = (2u << 1) | (1u << 7) | (1u << 8) | (1u << 11);
  cb[n++] = pm4(0x76, 3), cb[n++] = 0x212, cb[n++] = rsrc1, cb[n++] = rsrc2;
  cb[n++] = pm4(0x76, 3), cb[n++] = 0x240, cb[n++] = (u32)consts, cb[n++] = (u32)(consts >> 32);
  cb[n++] = pm4(0x15, 4);
  cb[n++] = (g_m.w + 7) / 8, cb[n++] = (g_m.h + 7) / 8, cb[n++] = 1, cb[n++] = 0x41;
  /* RELEASE_MEM (gfx7 compute form): caches written back, then 32 bits of label */
  cb[n++] = pm4(0x49, 6);
  cb[n++] = (1u << 16) | (1u << 17) | (1u << 15) | (5u << 8) | 0x14;
  cb[n++] = 1u << 29;
  cb[n++] = (u32)label, cb[n++] = (u32)(label >> 32), cb[n++] = seq, cb[n++] = 0;
  return n;
}

static int setup(void) {
  if (g_m.w < 640 || g_m.w > 3840 || g_m.h < 360 || g_m.h > 2160) {
    LOG("mirror: unexpected main port size, no TV mirror");
    return -1;
  }
  /* the mirror's memory from the reserve (vr2.c). Its buffers are the main port's (VideoOut scans
   * them out): refused there, they are made again in the game's range and registered again */
  g_m.mem = vr2_dalloc_pref(0x10000, 0x10000, "the TV mirror's shader and commands");
  if (!g_m.mem)
    return -1;
  memcpy(g_m.mem, k_mirror_gcn, sizeof k_mirror_gcn);
  size_t sz = (size_t)g_m.pitch * ((g_m.h + 7) & ~7u) * 4; /* rows rounded to 8: whole 8x8 groups */
  /* pass 0 from the reserve; refused by VideoOut, pass 1 from the game's range (the first
   * pass's pieces stay in the reserve: nothing is taken from it after the mirror) */
  for (int pass = 0; pass < 2; pass++) {
    void *addrs[NBUF];
    for (int i = 0; i < NBUF; i++) {
      g_m.buf[i] = pass == 0 ? vr2_dalloc_pref(sz, 0x10000, "a TV mirror buffer")
                             : vr2_dalloc(sz, 0x10000);
      if (!g_m.buf[i])
        return -1;
      addrs[i] = g_m.buf[i];
    }
    int rc = hooks_register_buffers(g_m.port, FIRST_INDEX, addrs, NBUF, g_m.attr);
    LOG("mirror: %d buffers on the main port (pitch %u) -> 0x%x%s", NBUF, g_m.pitch, rc,
        pass ? " (in the game's range)" : "");
    if (rc >= 0)
      return 0;
  }
  return -1;
}

/* ---------------------------------------------------------------- the loop */
static void *mirror_thread(void *arg) {
  (void)arg;
  /* the game's main port, and Hmd2's GPU queue (which the dispatch goes on) */
  while (g_shared.cmd != CMD_QUIT && (g_m.port < 0 || !gen1_queue_ready()))
    sceKernelUsleep(100000);
  if (g_shared.cmd == CMD_QUIT || setup() != 0)
    return 0;
  u8 *mem = g_m.mem;
  struct consts *k = (struct consts *)(mem + 0x1000);
  u32 *cb = (u32 *)(mem + 0x2000);
  volatile u32 *label = (volatile u32 *)(mem + 0x3000);
  u32 last = g_vr.frame_w, seq = 0, cur = 0, errors = 0;
  LOG("mirror: headset -> TV");
  while (g_shared.cmd != CMD_QUIT) {
    u32 w = g_vr.frame_w;
    if (w == last) {
      sceKernelUsleep(2000);
      continue;
    }
    last = w;
    struct vr_frame f = g_vr.frame[w & 3];
    if ((f.tsharp[0][2] & 0x3fff) + 1 < 256)
      continue; /* the game's 1x1 black "paused" picture: the TV keeps the last frame */
    /* The TV refreshes 60 times a second: at a frame a refresh of the headset, every other
     * frame goes (flipped 120 times a second, the port's queue filled and the TV showed
     * whichever it caught: uneven), and the GPU does half the copies. (At 90 fps the same:
     * 45 on the TV.) */
    static u64 flipped_at;
    u64 t = sceKernelGetProcessTime();
    if (astro_hdr.frame_pace == 1 && flipped_at && t - flipped_at < 14000)
      continue;
    flipped_at = t;
    /* the left eye maps tan(x) to u = offset + tan * scale (v likewise, down = +) */
    float tx = HALF_TAN_X, ty = HALF_TAN_X * (float)g_m.h / (float)g_m.w;
    float sx = f.uv[0].scale_x, sy = f.uv[0].scale_y;
    float dtx = 2 * tx / (float)g_m.w, dty = 2 * ty / (float)g_m.h;
    memcpy(k->tsharp, f.tsharp[0], 32);
    k->tsharp[1] &= ~(0xfu << 26); /* sRGB -> UNORM: the display buffer is sRGB-encoded too */
    memcpy(k->sampler, f.sampler, 16);
    u64 out = (u64)g_m.buf[cur];
    k->vsharp[0] = (u32)out, k->vsharp[1] = (u32)(out >> 32) & 0xffff;
    k->vsharp[2] = g_m.pitch * ((g_m.h + 7) & ~7u) * 4;
    k->vsharp[3] = 0x24fac; /* 32-bit UINT, x y z w */
    k->u0 = f.uv[0].offset_x + sx * (-tx + 0.5f * dtx), k->du = sx * dtx;
    k->v0 = f.uv[0].offset_y + sy * (-ty + 0.5f * dty), k->dv = sy * dty;
    k->pitch = g_m.pitch * 4;
    seq++;
    u32 ndw = build_acb(cb, (u64)mem, (u64)k, (u64)label, seq);
    __asm__ volatile("mfence" ::: "memory");
    int rc = gen1_submit_acb(cb, ndw);
    int done = 0;
    for (int i = 0; rc == 0 && i < 300 && !(done = *label == seq); i++)
      sceKernelUsleep(100);
    if (rc != 0 || !done) {
      if (errors++ < 8)
        LOG("mirror: frame %u: submit 0x%x, %s", seq, rc, done ? "done" : "GPU timed out");
      if (errors > 30) {
        LOG("mirror: giving up");
        return 0;
      }
      continue;
    }
    /* flip_arg as PS VR's reprojection gave it: the game's frame */
    rc = sceVideoOutSubmitFlip(g_m.port, FIRST_INDEX + (s32)cur, 1, f.flip_arg);
    if (rc != 0 && errors++ < 8)
      LOG("mirror: flip -> 0x%x", rc);
    if (seq == 1 || seq % 7200 == 0)
      LOG("mirror: frame %u on the TV (u %f+%f v %f+%f)", seq, k->u0, k->du, k->v0, k->dv);
    cur = (cur + 1) % NBUF;
  }
  return 0;
}

void mirror_start(void) {
  u8 attr[64], thr[16];
  scePthreadAttrInit(attr);
  scePthreadAttrSetstacksize(attr, 128 * 1024);
  int rc = scePthreadCreate(thr, attr, mirror_thread, 0, "AstroBotVR2 TV");
  scePthreadAttrDestroy(attr);
  if (rc)
    LOG("mirror: thread -> 0x%x", rc);
}
