/* PS VR2 from inside the PS4 game: loads the PS5 VR stack (AgcDriver, Agc, Hmd2, VrTracker2),
 * reads the head pose from VrTracker2, and hands every frame the game renders for PS VR (its two
 * eye textures and the pose they were drawn for) to Hmd2's reprojection at 120 Hz.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "vr2.h"

#define VR_QUEUE_FULL ((int)0x8A72001A)
#define VR_MODE_120HZ 0x2000full
#define VR_MODE_90HZ 0x2000cull /* Hmd2 takes these two (EnableVrMode); its timings 81:108 */

struct layer_set {
  void *layers;
  u32 count, pad;
};
struct vo_buffer {
  void *data, *metadata, *r0, *r1;
};

static int g_hmd = -1;
int vr2_hmd_handle(void) { return g_hmd; }
static int g_vh = -1;

/* ---------------------------------------------------------------- helpers */
/* 0 once the injector has patched a slot */
int vr2_override(int handle, const char *nid, void *fn) {
  if (handle < 0)
    return -1;
  u64 patched = 0;
  if (agent_call(CMD_OVERRIDE, (u64)handle, (u64)nid, (u64)fn, 0, 3000, 3, &patched) != 0)
    return -1;
  return patched ? 0 : -1;
}

struct mod_info {
  u64 size;
  char name[256];
  struct {
    u64 addr;
    u32 size;
    s32 prot;
  } seg[4];
  u32 nseg;
  u8 rest[0x160 - 0x14c];
};

/* The process's module handles: 0..1999 in order (sceKernelGetModuleInfo turns away the unused
 * ones), then any handle sceKernelGetModuleList adds past them. The scan alone missed AvPlayer in
 * two games of ten (its handle past 2000 there: the tutorial screens stayed blank), and the list
 * alone lists fewer (Ghost VR: libScePad and the PS5 VideoOut went missing from it). The VR
 * thread (the PS5 libraries' set-up) and the game's (AvPlayer's start) look modules up at the
 * same time: everything here is on the stack. */
#define SCAN_HANDLES 2000
#define LISTED 256
static int module_info(int h, struct mod_info *mi) {
  memset(mi, 0, sizeof *mi);
  mi->size = sizeof *mi;
  return sceKernelGetModuleInfo(h, mi) == 0;
}

/* Each module handle in turn to fn, until it answers 1 (then that handle), else -1 */
static int each_module(int (*fn)(int h, const struct mod_info *mi, void *arg), void *arg) {
  struct mod_info mi;
  for (int h = 0; h < SCAN_HANDLES; h++)
    if (module_info(h, &mi) && fn(h, &mi, arg))
      return h;
  int listed[LISTED];
  size_t n = 0;
  if (sceKernelGetModuleList && sceKernelGetModuleList(listed, LISTED, &n) == 0)
    for (size_t i = 0; i < n && i < LISTED; i++)
      if (listed[i] >= SCAN_HANDLES && module_info(listed[i], &mi) && fn(listed[i], &mi, arg))
        return listed[i];
  return -1;
}

static int module_named(int h, const struct mod_info *mi, void *arg) {
  (void)h;
  const char *name = arg;
  return !memcmp(mi->name, name, strlen(name) + 1);
}

/* A module the scan and the list both miss (AvPlayer's handle past the scan, the list giving
 * 3 modules: blank tutorial videos in about one game of fifteen) is asked of the injector, which
 * sees the process's whole module list; what it finds is kept, so a miss costs one round trip. */
#define FOUND_KEPT 4
static struct {
  const char *name;
  volatile int handle;
} g_found[FOUND_KEPT];
static volatile u32 g_found_n;

static int same_name(const char *a, const char *b) {
  while (*a && *a == *b)
    a++, b++;
  return *a == *b;
}

int vr2_find_module(const char *name) {
  int h = each_module(module_named, (void *)name);
  if (h >= 0)
    return h;
  for (u32 i = 0; i < FOUND_KEPT && i < g_found_n; i++)
    if (g_found[i].name && same_name(g_found[i].name, name))
      return g_found[i].handle;
  u64 got = ~0ull;
  if (agent_call(CMD_FIND_MODULE, (u64)name, 0, 0, 0, 3000, 3, &got) != 0 || got > 0x7fffffff) {
    LOG("vr2: %s not found, by the agent's search or the injector's", name);
    return -1;
  }
  LOG("vr2: %s is module %d (past the agent's search; the injector's list)", name, (int)got);
  u32 i = __atomic_fetch_add(&g_found_n, 1, __ATOMIC_RELAXED);
  if (i < FOUND_KEPT)
    g_found[i].handle = (int)got, g_found[i].name = name;
  return (int)got;
}

u64 vr2_module_base(int handle) {
  struct mod_info mi;
  return handle >= 0 && module_info(handle, &mi) ? mi.seg[0].addr : 0;
}

/* CPU and GPU readable and writable direct memory of one memory type */
void *vr2_dalloc_type(size_t size, size_t align, int type) {
  size = (size + 0xffff) & ~(size_t)0xffff;
  if (align < 0x10000)
    align = 0x10000;
  s64 off = 0;
  void *va = 0;
  if (sceKernelAllocateDirectMemory(0, (s64)sceKernelGetDirectMemorySize(), size, align, type,
                                    &off) != 0 ||
      sceKernelMapDirectMemory(&va, size, 0x33, 0, off, align) != 0)
    return 0;
  memset(va, 0, size);
  return va;
}

/* ... of the first type that is available */
/* ---------------------------------------------------------------- the reserve
 * A PS4 game's direct-memory container on PS5 holds 512 MB more than the size the game is told:
 * the segment the kernel sets up for SISR, at offsets 0x4000000000 + the game's size, which
 * nothing allocates (Ghost VR, theghostonline, GPL-3.0-or-later: ps4/agent/vr2.c reserve_hidden;
 * SummerLessonVR2's steps of it). PS VR2's buffers go there: the reprojection's work and the
 * headset's display buffers, the head tracker's work, the reprojection shader, the TV mirror, so
 * the game keeps its whole range for its own pools and heap (at 2000x2136 a level came up short
 * with them beside it). The rest of the segment serves blocks the game is refused in its own
 * range (hooks.c). Never hand tracking's work and pool: with them in the segment the game stopped
 * inside VrHand's start, credentials raised (SummerLessonVR2 2026-11-04; Ghost VR's hand.c says
 * the same). */
#define RESERVE_MB 160 /* PS VR2's buffers take ~153 MB; the remaining ~350 MB is the game's */
struct vr2_reserve g_reserve;
void vr2_reserve_init(void) {
  u64 total = (u64)sceKernelGetDirectMemorySize(), size = (u64)RESERVE_MB << 20;
  s64 base = 0x4000000000ll + (s64)total, top = base + 0x20000000ll, phys = 0, at = 0;
  u64 avail = 0;
  void *va = 0;
  s32 q = sceKernelAvailableDirectMemorySize ? sceKernelAvailableDirectMemorySize(base, top, 0x200000,
                                                                                  &at, &avail)
                                             : -1;
  s64 gat = 0;
  u64 gavail = 0;
  s32 gq = sceKernelAvailableDirectMemorySize
               ? sceKernelAvailableDirectMemorySize(0, (s64)total, 0x10000, &gat, &gavail) : -1;
  LOG("reserve: %lu MB direct memory, the game's range: %lu MB free in one piece at 0x%lx (0x%x); "
      "the extra segment 0x%lx-0x%lx: %lu MB free in one piece at 0x%lx (0x%x)",
      total >> 20, gavail >> 20, gat, gq, base, top, avail >> 20, at, q);
  int rc = sceKernelAllocateDirectMemory(top - (s64)size, top, size, 0x200000, 0, &phys);
  int mrc = rc == 0 ? sceKernelMapDirectMemory(&va, size, 0x33, 0, phys, 0x200000) : -1;
  int ok = 0;
  if (rc == 0 && mrc == 0 && va) {
    volatile u8 *b = va;
    b[0] = 0x5a, b[size - 1] = 0xa5;
    ok = b[0] == 0x5a && b[size - 1] == 0xa5;
    b[0] = 0, b[size - 1] = 0;
  }
  LOG("reserve: %u MB at the top of the extra segment: allocate -> 0x%x at 0x%lx, map -> 0x%x at %p, "
      "first and last byte %s", RESERVE_MB, rc, phys, mrc, va,
      ok ? "written and read back" : "NOT usable: PS VR2's buffers from the game's range");
  if (ok) { /* the mirror thread's first vr2_ralloc comes after gen1's queue-ready flag, which
               the VR thread sets later than this: these stores reach it through that */
    g_reserve.va = va, g_reserve.phys = phys, g_reserve.size = size, g_reserve.used = 0;
    g_reserve.spare_lo = base;
    __atomic_store_n(&g_reserve.spare_hi, phys, __ATOMIC_RELEASE); /* the gate (hooks.c) last */
  } else if (rc == 0 && sceKernelReleaseDirectMemory) {
    sceKernelReleaseDirectMemory(phys, size); /* allocated and not usable: given back */
  }
}

/* a piece of the reserve, cleared, as vr2_dalloc gives one (0 when there is none, or no room;
 * an alignment past the mapping's own 2 MB is not promised: the game's range then) */
void *vr2_ralloc(size_t size, size_t align) {
  static volatile u32 lock;
  if (!g_reserve.va || align > 0x200000)
    return 0;
  size = (size + 0xffff) & ~(size_t)0xffff;
  if (align < 0x10000)
    align = 0x10000;
  while (__atomic_exchange_n(&lock, 1, __ATOMIC_ACQUIRE))
    sceKernelUsleep(100);
  u64 at = (g_reserve.used + align - 1) & ~(u64)(align - 1);
  void *va = 0;
  if (at + size <= g_reserve.size) {
    va = g_reserve.va + at;
    g_reserve.used = at + size;
  }
  u64 used = g_reserve.used;
  __atomic_store_n(&lock, 0, __ATOMIC_RELEASE);
  if (va) {
    memset(va, 0, size);
    LOG("reserve: %lu KB at +0x%lx, %lu of %lu MB used", (u64)size >> 10, at, used >> 20,
        g_reserve.size >> 20);
  } else {
    LOG("reserve: no room for %lu KB (%lu of %lu MB used): the game's range instead",
        (u64)size >> 10, used >> 20, g_reserve.size >> 20);
  }
  return va;
}

/* the reserve first, else the game's range */
void *vr2_dalloc_pref(size_t size, size_t align, const char *what) {
  void *va = vr2_ralloc(size, align);
  LOG("reserve: %s, %lu KB, %s", what, (u64)size >> 10, va ? "in the reserve" : "in the game's range");
  return va ? va : vr2_dalloc(size, align);
}

void *vr2_dalloc(size_t size, size_t align) {
  static const int types[] = {0, 3, 10, 12};
  for (unsigned t = 0; t < sizeof types / sizeof types[0]; t++) {
    void *va = vr2_dalloc_type(size, align, types[t]);
    if (va)
      return va;
  }
  LOG("vr2: out of direct memory (0x%lx bytes)", size);
  return 0;
}

/* ---------------------------------------------------------------- the PS5 libraries */
/* They are PS5-only (ELF ABI version 2); the payload built version-3 fake-signed copies from this
 * console's firmware. The injector makes them visible in the game's sandbox (a read-only mount
 * at /astrobotvr2) while they load. */
static int load_stack(void) {
  static const char *const names[NLIBS] = {"libSceAgcDriver.sprx", "libSceAgc.sprx",
                                           "libSceHmd2.sprx", "libSceVrTracker2.sprx"};
  int h[NLIBS] = {-1, -1, -1, -1}, ok = 1;
  char path[64];
  for (int i = 0; i < NLIBS && ok; i++) {
    g_shared.cmd_arg[0] = (u64)i;
    g_shared.cmd_arg[1] = 0;
    agent_request(CMD_STAGE);
    agent_snprintf(path, sizeof path, "/astrobotvr2/%s", names[i]);
    int res = 0;
    h[i] = sceKernelLoadStartModule(path, 0, 0, 0, 0, &res);
    LOG("vr2: load %s -> 0x%x (start 0x%x)", names[i], h[i], res);
    ok = h[i] >= 0;
    g_shared.cmd_arg[0] = (u64)i;
    g_shared.cmd_arg[1] = 1;
    agent_request(CMD_STAGE);
  }
  for (int i = 0; i < NLIBS; i++)
    g_shared.cmd_arg[i] = h[i] >= 0 ? (u64)h[i] : 0;
  agent_request(CMD_STUB);
  if (!ok)
    return -1;
  ps5compat_install(h);
  gen1_install(h);
  agent_request(CMD_RESOLVE);
  return sceHmd2Initialize && sceHmd2ReprojectionSetParam && sceVrTracker2GetResult &&
                 sceVideoOutRegisterBuffers2
             ? 0
             : -1;
}

static int open_hmd(void) {
  u8 init[16] = {0};
  int rc = sceHmd2Initialize(init);
  float fov[16];
  memset(fov, 0, sizeof fov);
  sceHmd2GetFieldOfViewWithoutHandle(fov);
  g_hmd = sceHmd2Open(g_vr.user_id, 0, 0, 0);
  u8 info[64];
  memset(info, 0, sizeof info);
  sceHmd2GetDeviceInformation(info);
  LOG("vr2: Hmd2Initialize 0x%x, Hmd2Open 0x%x (status %u, worn %u, lens separation %u)", rc,
      g_hmd, *(u32 *)info, info[20], info[21]);
  /* The lenses are set to the player's eye distance, which the game should draw its eyes
   * apart by. It asks once, before PS VR2 is up, so it is kept for the next start. */
  if (info[21] >= 50 && info[21] <= 80 && (u32)(g_vr.ipd * 1000.0f + 0.5f) != info[21]) {
    g_shared.cmd_arg[0] = (u64)info[21] * 1000;
    agent_request(CMD_SAVE_IPD);
    LOG("vr2: eye distance %u mm kept for the next start (this one draws at %f mm)", info[21],
        g_vr.ipd * 1000.0f);
  }
  return g_hmd < 0 ? -1 : 0;
}

/* The output switches to VR only once PS VR2 is ready (Hmd2 status 0). Switched while the
 * headset is off (status 2), the system puts its own "turn on PS VR2" screen over the game.
 * The game runs on meanwhile. A status other than "off" that never turns ready gets 20 s. */
static void wait_headset_ready(void) {
  u8 info[64];
  for (u32 i = 0; g_shared.cmd != CMD_QUIT; i++) {
    memset(info, 0, sizeof info);
    int rc = sceHmd2GetDeviceInformation(info);
    u32 st = *(u32 *)info;
    if (rc == 0 && st == 0) {
      if (i)
        LOG("vr2: headset ready after %u s", i / 2);
      return;
    }
    if (i == 0)
      LOG("vr2: headset not ready (status %u, rc 0x%x): the VR switch waits for it", st, rc);
    if (i == 2) {
      g_shared.cmd_arg[0] = (u64) "AstroBotVR2: turn on your PS VR2. The game goes to the "
                                  "headset as soon as it's on.";
      agent_request(CMD_NOTIFY);
    }
    if (st != 2 && i >= 40) {
      LOG("vr2: headset status %u for 20 s, switching anyway", st);
      return;
    }
    sceKernelUsleep(500000);
  }
}

/* ---------------------------------------------------------------- output */
static int output_init(void) {
  struct size_align wb = sceHmd2ReprojectionQueryBufferSizeAlign();
  struct size_align db = sceHmd2ReprojectionQueryDisplayBufferSizeAlign();
  void *work = vr2_dalloc_pref(wb.size, wb.align, "the reprojection's work"),
       *disp = vr2_dalloc_pref(db.size, db.align, "the headset's display buffers");
  if (!work || !disp)
    return -1;
  u8 rp[72];
  memset(rp, 0, sizeof rp);
  *(void **)(rp + 0x00) = work;
  *(void **)(rp + 0x08) = disp;
  /* the reprojection thread gets the game's own PS VR reprojection priority and CPUs (a PS4
   * process may not use the cores a PS5 app would name) */
  *(u32 *)(rp + 0x10) = g_vr.reproj_prio > 0 ? (u32)g_vr.reproj_prio : 256;
  *(s32 *)(rp + 0x14) = g_vr.reproj_affinity ? (s32)g_vr.reproj_affinity : 0x30;
  *(u32 *)(rp + 0x18) = 1;
  int rc = sceHmd2ReprojectionInitialize(rp, 0);
  LOG("vr2: ReprojectionInitialize -> 0x%x", rc);
  if (rc != 0 || gen1_upload_shader() != 0)
    return -1;
  ps5compat_allow_vr_layout();
  int hz90 = astro_hdr.refresh_hz == 90;
  for (int tries = 0; tries < 30 && g_shared.cmd != CMD_QUIT; tries++) {
    rc = sceHmd2ReprojectionEnableVrMode(hz90 ? VR_MODE_90HZ : VR_MODE_120HZ);
    if (rc == 0)
      break;
    /* 90 Hz refused where 120 is taken: the game at 60 fps, reprojected, as it was */
    if (hz90 && sceHmd2ReprojectionEnableVrMode(VR_MODE_120HZ) == 0) {
      LOG("vr2: EnableVrMode at 90 Hz -> 0x%x; 120 Hz taken, the game at 60 fps", rc);
      game_time_stock();
      rc = 0, hz90 = 0;
      break;
    }
    LOG("vr2: EnableVrMode -> 0x%x, retrying", rc);
    sceKernelUsleep(2000000);
  }
  g_vh = sceVideoOutOpen(0xff, 32, 0, 0);
  LOG("vr2: VR mode 0x%x at %u Hz, VR port 0x%x", rc, hz90 ? 90 : 120, g_vh);
  return g_vh < 0 ? -1 : 0;
}

/* ---------------------------------------------------------------- tracking */
static volatile int g_tracker_ok;

static int tracker_init(void) {
  u32 qparam[8] = {0x20, 0}, qout[8] = {0};
  if (sceVrTracker2QueryMemory(qparam, qout) != 0)
    return -1;
  void *twork = vr2_dalloc_pref(qout[1], qout[2] > 0x10000 ? qout[2] : 0x10000,
                                "the head tracker's work");
  if (!twork)
    return -1;
  const u64 mask = 0x30; /* CPUs 4 and 5, which a PS4 process may use */
  u8 ip[0x48];
  memset(ip, 0, sizeof ip);
  *(u32 *)(ip + 0x00) = 0x48;
  *(s32 *)(ip + 0x08) = 700;
  *(s32 *)(ip + 0x0c) = 700;
  *(u64 *)(ip + 0x10) = mask;
  *(u64 *)(ip + 0x18) = mask;
  *(void **)(ip + 0x20) = twork;
  *(u32 *)(ip + 0x28) = qout[1];
  *(u32 *)(ip + 0x2c) = qout[2];
  int rc = sceVrTracker2Initialize(ip);
  int rc2 = rc == 0 ? sceVrTracker2RegisterDevice(0, g_hmd) : -1;
  LOG("vr2: VrTracker2 0x%x, headset 0x%x", rc, rc2);
  if (rc != 0 || rc2 != 0)
    return -1;
  g_tracker_ok = 1;
  return 0;
}

/* Head pose in VrTracker2 space at `time` (process time, us; 0 = now). Called by the game's
 * tracker hook (vr.c) on game threads. */
int vr2_head_pose(u64 time, float pos[3], float quat[4]) {
  if (!g_tracker_ok)
    return 0;
  u8 gp[0x20], res[0x400] __attribute__((aligned(16)));
  memset(gp, 0, sizeof gp);
  *(u32 *)(gp + 0x00) = 0x20;
  *(s32 *)(gp + 0x04) = g_hmd;
  *(u64 *)(gp + 0x10) = time;
  if (sceVrTracker2GetResult(gp, res) != 0)
    return 0;
  /* Right after registration the tracker answers with fixed default poses, not the head; a
   * tracked head changes on every sample: wait for 8 changing samples in a row. */
  static float prev[7];
  static volatile u32 changes, live;
  if (!live) {
    float now[7];
    memcpy(now, res + 0x60, 12);
    memcpy(now + 3, res + 0x70, 16);
    float d = 0;
    for (int i = 0; i < 7; i++)
      d += (now[i] - prev[i]) * (now[i] - prev[i]);
    memcpy(prev, now, sizeof prev);
    changes = d > 1e-12f ? changes + 1 : 0;
    if (changes < 8)
      return 0;
    live = 1;
    LOG("vr2: head tracking live");
  }
  memcpy(pos, res + 0x60, 12);
  memcpy(quat, res + 0x70, 16);
  return 1;
}

/* ---------------------------------------------------------------- the game's frames */
#define NPAIRS 3
static u8 g_layers[NPAIRS][0x130] __attribute__((aligned(16)));
static struct layer_set g_sets[NPAIRS];
static u64 g_pair_base[NPAIRS];

static u64 tsharp_base(const u32 *t) { return ((u64)t[0] | ((u64)(t[1] & 0xff) << 32)) << 8; }

/* The game draws into three fixed pairs of eye textures. They become the VR port's three
 * buffers, with the game's own GCN descriptors (no copy, no detiling). */
static int register_game_pairs(void) {
  u32 seen = 0, last = g_vr.frame_w;
  u64 deadline = sceKernelGetProcessTime() + 10000000;
  while (seen < NPAIRS && sceKernelGetProcessTime() < deadline && g_shared.cmd != CMD_QUIT) {
    u32 w = g_vr.frame_w;
    if (w == last) {
      sceKernelUsleep(2000);
      continue;
    }
    last = w;
    const struct vr_frame *f = &g_vr.frame[w & 3];
    u64 b = tsharp_base(f->tsharp[0]);
    int known = 0;
    for (u32 i = 0; i < seen; i++)
      known |= g_pair_base[i] == b;
    if (known)
      continue;
    g_pair_base[seen] = b;
    *(u32 *)g_layers[seen] = 0x10;
    memcpy(g_layers[seen] + 0x04, f->tsharp[0], 32);
    memcpy(g_layers[seen] + 0x24, f->tsharp[1], 32);
    gen1_note_game_tsharp(f->tsharp[0]);
    gen1_note_game_tsharp(f->tsharp[1]);
    g_sets[seen].layers = g_layers[seen];
    g_sets[seen].count = 1;
    seen++;
  }
  if (seen < NPAIRS)
    return -1;
  const u32 *t = (const u32 *)(g_layers[0] + 4);
  u32 w = (t[2] & 0x3fff) + 1, h = ((t[2] >> 14) & 0x3fff) + 1;
  struct vo_buffer bufs[NPAIRS];
  memset(bufs, 0, sizeof bufs);
  for (int i = 0; i < NPAIRS; i++)
    bufs[i].data = &g_sets[i];
  u8 attr[80];
  memset(attr, 0, sizeof attr);
  sceVideoOutSetBufferAttribute2(attr, 0x8000000000000000ull, 0, w, h, 0, 0, 0);
  int rc = sceVideoOutRegisterBuffers2(g_vh, 0, 0, bufs, NPAIRS, attr, 0x10, 0);
  /* half rate: 60 fps -> 120 Hz; full rate at 90 fps (framerate.txt) */
  int full = astro_hdr.frame_pace == 1;
  int c2 = sceHmd2ReprojectionSetRenderConfig(full ? 0 : 1, 0, 0);
  LOG("vr2: eye textures %ux%u registered -> 0x%x, %s rate 0x%x", w, h, rc, full ? "full" : "half",
      c2);
  return rc;
}

/* the game handed a frame over (hooks.c): game_loop's wait ends then, not up to 2 ms later as its
 * 1 ms sleep had it (measured: the hand-off went from 0.5-2 ms to under 0.1) */
#define READY_ID 0x5245
static void *volatile g_ready_eq;

void vr2_frame_ready(void) {
  void *eq = g_ready_eq;
  if (eq)
    sceKernelTriggerUserEvent(eq, READY_ID, 0);
}

static void game_loop(void) {
  static u8 lp[0x148] __attribute__((aligned(16)));
  struct {
    void *layers;
    s32 count, pad;
    void *ext;
  } param = {lp, 1, 0, 0};
  u64 frame = 0;
  u32 last = g_vr.frame_w, errors = 0;
  LOG("vr2: game frames -> headset");
  {
    void *eq = 0;
    int c = sceKernelCreateEqueue ? sceKernelCreateEqueue(&eq, "AstroBotVR2 frames") : -1;
    int a = c == 0 ? sceKernelAddUserEventEdge(eq, READY_ID) : -1;
    if (c == 0 && a == 0)
      g_ready_eq = eq;
    LOG("vr2: woken by the game's frames (0x%x, 0x%x)", c, a);
  }
  u64 next_mount = 0, settle_at = 0;
  int mounted = -1;
  while (g_shared.cmd != CMD_QUIT) {
    /* PS VR2's attachment sensor: once the headset has been on for 2 s (strap done), the seat
     * is where the player is. A game started with the headset off took its seat elsewhere. */
    u64 now = sceKernelGetProcessTime();
    head_watchdog_try(now); /* the motor's cap even while the game reads no pad (a pause, a load) */
    if (now >= next_mount) {
      u8 info[64];
      memset(info, 0, sizeof info);
      next_mount = now + 500000;
      static u32 last_status = ~0u;
      int irc = sceHmd2GetDeviceInformation(info);
      if (*(u32 *)info != last_status) {
        LOG("vr2: headset status %u (rc 0x%x, worn %u)", *(u32 *)info, irc, info[20]);
        last_status = *(u32 *)info;
      }
      int worn = info[20] != 0 || (g_test & TEST_MOUNTED) != 0; /* test.txt: counted as worn */
      if (irc == 0 && worn != mounted) {
        LOG("vr2: headset %s", mounted < 0 ? (worn ? "on" : "off")
                                           : (worn ? "put on" : "taken off"));
        settle_at = mounted == 0 && worn ? now + 2000000 : 0;
        mounted = worn;
        g_vr.hmd_off = !mounted; /* the game pauses (hooks.c) */
        if (mounted)
          head_worn();
        else
          head_off();
      }
    }
    static u64 audio_at;
    if (!audio_at)
      audio_at = now + 10000000;
    else if (now >= audio_at && audio_at != 1) {
      audio_at = 1;
      hooks_log_audio();
    }
    if (settle_at && now >= settle_at) {
      settle_at = 0;
      vr_request_recenter("headset put on");
    }
    u32 w = g_vr.frame_w;
    /* Frames go to Hmd2 in order, one a refresh. Hmd2 builds each refresh just after the flip
     * before, from the newest frame passed by then (gen1.c sees which, in the flipArg it sets),
     * taking it just before the flip. A frame passed too late for that build is taken at the
     * next, and a frame passed meanwhile would be taken instead of it, the late one never
     * shown: so no frame goes while the last passed is not built yet. A pass that missed its
     * build (the build after it took an older frame, or it was made after the flip: the build's
     * record can predate the pass by microseconds) is a refresh late, and every frame after it
     * would be, each held: the frame after next is aimed a refresh later (hooks.c, on
     * g_late_pass), which has frames passed before their flips again. One release at a time:
     * landed once a pass is taken by the build after it, given up on after three misses in a
     * row. (Measured over the same four minutes replayed: the earlier hold, on the refresh
     * count, held every frame after the first late one for good; a 0.25 ms wait before the
     * flip cost repeats on frames that would have made it.) */
    static u32 last_vrf, build_at_pass, checked, releases_seen, misses;
#ifndef RELEASE
    static u32 built_frame_at_pass; /* the `hv:` trace */
#endif
    static u64 last_pass_us, last_pass_flip;
    static int last_after_flip;
    u32 built = 0, nb = gen1_last_built(&built);
    if (built > last_vrf + 4 || built + 8 < last_vrf)
      built = 0; /* not a frame passed lately */
    int seen = last_vrf && nb != build_at_pass && built != 0; /* a build since the last pass */
    int unbuilt = last_vrf && built != 0 && built < last_vrf;
    if (last_vrf && !checked && (seen || last_after_flip)) {
      checked = 1; /* once per pass: was it taken? */
      int late = 0;
      if (seen && built >= last_vrf) {
        releases_seen = g_release_n, misses = 0;
      } else {
        if (g_release_n != releases_seen && ++misses >= 3)
          releases_seen = g_release_n, misses = 0;
        if (g_release_n == releases_seen)
          g_late_pass = late = 1;
      }
#ifndef RELEASE
      if (g_test & TEST_FRAMES) /* the trace: the verdict, and the wait from the pass to a build */
        LOG("hv: %u seen %d built %u (at pass %u) after %d wait %ld %s", last_vrf, seen, built,
            built_frame_at_pass, last_after_flip,
            seen ? (s64)(gen1_last_built_at() - last_pass_us) : -1, late ? "LATE" : "ok");
#endif
    }
    int hold = w != last && unbuilt;
    static u64 held_since; /* a hold is bounded: Hmd2 may stop building (the headset dark) */
    if (!hold)
      held_since = 0;
    else if (!held_since)
      held_since = sceKernelGetProcessTime();
    else if (sceKernelGetProcessTime() - held_since > 20000)
      last_vrf = 0, hold = 0, held_since = 0; /* two refreshes without a build: the frame goes */
    if (w == last || hold) {
      if (hold) {
        sceKernelUsleep(200);
        continue;
      }
      /* woken as the game hands a frame over, or in 1 ms for the rest */
      if (g_ready_eq) {
        u8 ev[32];
        int out = 0;
        u32 timo = 1000;
        u64 t = sceKernelGetProcessTime();
        int rc = sceKernelWaitEqueue(g_ready_eq, ev, 1, &out, &timo);
        static u32 spurious; /* returns with nothing, in a row */
        if (out)
          spurious = 0;
        else if (sceKernelGetProcessTime() - t < 200 && ++spurious >= 3) {
          /* neither a frame nor the timeout: the wait doesn't work, sleep as before */
          LOG("vr2: the frames' wait returned 0x%x at once: sleeping instead", rc);
          g_ready_eq = 0;
        }
      } else {
        sceKernelUsleep(1000);
      }
      continue;
    }
    u32 next = last + 1;
    if (w - next >= 4)
      next = w - 3; /* the ring is four deep: the oldest still there */
    struct vr_frame f = g_vr.frame[next & 3];
    if (f.seq != next) { /* overwritten already */
      last = w;
      continue;
    }
    last = next;
    int b = -1;
    for (int i = 0; i < NPAIRS; i++)
      if (g_pair_base[i] == tsharp_base(f.tsharp[0]))
        b = i;
    if (b < 0)
      continue; /* the game's black "paused" picture: the headset keeps the last frame */
    frame++;
    int rc = sceHmd2ReprojectionBeginFrame(frame);
    for (int tries = 0; rc == VR_QUEUE_FULL && tries < 40; tries++) {
      sceKernelUsleep(1000);
      rc = sceHmd2ReprojectionBeginFrame(frame);
    }
    const u32 *t = f.tsharp[0];
    u32 tw = (t[2] & 0x3fff) + 1, th = ((t[2] >> 14) & 0x3fff) + 1;
    /* The game maps its FOV onto [0, k] of the texture (u = tan * scale + offset, scale =
     * 1 / (out + in) at full resolution; k < 1 under dynamic resolution). */
    const struct hmd_fov *fv = &g_vr.title_fov;
    float kx = f.uv[0].scale_x * (fv->tan_out + fv->tan_in);
    float ky = f.uv[0].scale_y * (fv->tan_top + fv->tan_bottom);
    if (kx <= 0.0f || kx > 1.0f)
      kx = 1.0f;
    if (ky <= 0.0f || ky > 1.0f)
      ky = 1.0f;
    u32 vw = (u32)(tw * kx + 0.5f), vh = (u32)(th * ky + 0.5f);
    filter_frame(&f, vw, vh);
    float tl[4] = {fv->tan_out, fv->tan_in, fv->tan_top, fv->tan_bottom}; /* left, right, up, down */
    float tr[4] = {fv->tan_in, fv->tan_out, fv->tan_top, fv->tan_bottom};
    float pos[3], rot[4];
    vr_game_to_tracker(&f.render_pose, pos, rot);
    /* Hmd2's layer type 0x10, as Horizon Call of the Mountain fills it */
    memset(lp, 0, sizeof lp);
    u32 *u = (u32 *)lp;
    u[0x00 / 4] = 0x10;
    u[0x08 / 4] = tw, u[0x0c / 4] = th, u[0x10 / 4] = tw, u[0x14 / 4] = th;
    u[0x18 / 4] = 0x92, u[0x1c / 4] = 0x00fff000, u[0x20 / 4] = 0x05500000; /* sampler */
    u[0x28 / 4] = vw, u[0x2c / 4] = vh; /* left viewport size, offset (0, 0) */
    u[0x38 / 4] = vw, u[0x3c / 4] = vh; /* right viewport size, offset (0, 0) */
    memcpy(lp + 0x48, tl, 16);
    memcpy(lp + 0x58, tr, 16);
    memcpy(lp + 0x68, pos, 12);
    memcpy(lp + 0x74, rot, 16);
    *(u64 *)(lp + 0x88) = f.render_time;
    *(u64 *)(lp + 0x90) = frame;
    u[0x98 / 4] = 100;
    u[0xa0 / 4] = vw, u[0xa4 / 4] = vh, u[0xa8 / 4] = vw, u[0xac / 4] = vh;
    int r1 = sceHmd2ReprojectionSetParam((u32)b, frame, &param, 0);
    int r2 = sceVideoOutSubmitFlip(g_vh, b, 2, (s64)frame);
    if (rc == 0 && r1 == 0 && r2 == 0) { /* passed: the build after it tells whether in time */
      last_vrf = (u32)frame;
      build_at_pass = gen1_last_built(&built);
      checked = 0;
      last_pass_us = sceKernelGetProcessTime(), last_pass_flip = gen1_last_flip();
      last_after_flip = last_pass_flip && last_pass_us > last_pass_flip &&
                        last_pass_us - last_pass_flip < 4000;
#ifndef RELEASE
      built_frame_at_pass = built;
      if (g_test & TEST_FRAMES)
        LOG("hp: %u at %lu flip %lu after %d built %u", last_vrf, last_pass_us, last_pass_flip,
            last_after_flip, built);
#endif
    }
    if ((rc || r1 || r2) && errors++ < 20)
      LOG("vr2: frame %lu: begin 0x%x, set 0x%x, flip 0x%x", frame, rc, r1, r2);
  }
  LOG("vr2: %lu frames; VR mode off -> 0x%x", frame, sceHmd2ReprojectionDisableVrMode());
}

static void *vr2_thread(void *arg) {
  (void)arg;
  ps5compat_mark_thread();
  if (!g_gcn.dwords) {
    LOG("vr2: no GCN reprojection shader (the payload could not build it)");
    return 0;
  }
  /* the reserve once the game has made its own pools and maps (made at its start, its mapping
   * would take address space before the game's) */
  vr2_reserve_init();
  hooks_video_queues(); /* before the PS5 libraries: see hooks.c */
  if (load_stack() != 0 || open_hmd() != 0) {
    LOG("vr2: the PS VR2 libraries could not be started");
    g_shared.cmd_arg[0] = (u64) "AstroBotVR2: the PS VR2 libraries didn't load in the game. Is "
                                "kstuff loaded?";
    agent_request(CMD_NOTIFY);
    return 0;
  }
  wait_headset_ready();
  head_ready();
  if (tracker_init() != 0)
    LOG("vr2: no head tracking");
  pads_start();
  if (output_init() != 0 || register_game_pairs() != 0) {
    LOG("vr2: the headset output could not be started");
    return 0;
  }
  if (g_tracker_ok)
    hand_start();
  game_loop();
  head_off();
  return 0;
}

void vr2_start(void) {
  u8 attr[64], thr[16];
  scePthreadAttrInit(attr);
  scePthreadAttrSetstacksize(attr, 512 * 1024);
  int rc = scePthreadCreate(thr, attr, vr2_thread, 0, "AstroBotVR2");
  scePthreadAttrDestroy(attr);
  if (rc)
    LOG("agent: VR thread -> 0x%x", rc);
  else
    mirror_start();
}
