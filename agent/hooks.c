/* PS VR (PS4) emulation: the game's libSceHmd / libSceVrTracker / libSceCamera /
 * libSceHmdSetupDialog imports are pointed here. The headset, camera and tracker
 * report "connected"; frames the game hands to sceHmdReprojectionStart are kept
 * in g_vr for the PS VR2 output (vr2.c).
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "agent.h"
#include "psvr1.h"
#include "vr2.h"

struct vr_state g_vr = {
    .user_id = -1,
    .ipd = 0.063f,
    /* PS VR2's own field of view (Hmd2 FOV of this headset; out, in, top, bottom), so the game
     * draws what PS VR2 shows: it asks once, at sceHmdOpen, before Hmd2 is up in the process.
     * A real PS VR reports 1.20743, 1.181346, 1.262872, 1.262872. */
    .title_fov = {1.8418f, 0.9472f, 1.3290f, 1.3290f},
    .force_modes = 1,
};

/* Original GOT values (the real library functions). */
#define H(name) static void *orig_##name;
#include "hooks.inc"
#undef H

/* ---------------------------------------------------------------- helpers */
static u64 now_us(void) { return sceKernelGetProcessTime(); }

static int once(volatile u32 *flag) {
  return __atomic_exchange_n(flag, 1, __ATOMIC_ACQ_REL) == 0;
}

#define CALL_ORIG(type, name, ...) (((type)orig_##name)(__VA_ARGS__))
#define LOG_FIRST(counter, n, ...)                                                               \
  do {                                                                                           \
    if (__atomic_fetch_add(&(counter), 1, __ATOMIC_RELAXED) < (n))                               \
      LOG(__VA_ARGS__);                                                                          \
  } while (0)

#define HMD_HANDLE 0x0f000000
#define VBL_USER_ID 0x7a5b /* see "main port at 120 Hz" */

/* ---------------------------------------------------------------- libSceHmd */
static s32 h_sceHmdInitialize315(const void *param) {
  LOG("hmd: Initialize315(%p)", param);
  return 0;
}

static s32 h_sceHmdOpen(s32 user, s32 type, s32 index, void *param) {
  LOG("hmd: Open(user %d, type %d, index %d, %p) -> 0x%x", user, type, index, param, HMD_HANDLE);
  g_vr.user_id = user;
  return HMD_HANDLE;
}

static s32 h_sceHmdClose(s32 handle) {
  LOG("hmd: Close(0x%x)", handle);
  return 0;
}

static s32 h_sceHmdTerminate(void) {
  LOG("hmd: Terminate");
  return 0;
}

static s32 h_sceHmdGetDeviceInformation(struct hmd_device_information *info) {
  static u32 n;
  if (!info)
    return HMD_ERR_PARAMETER_NULL;
  agent_tick();
  s32 rc = orig_sceHmdGetDeviceInformation
               ? CALL_ORIG(s32(*)(void *), sceHmdGetDeviceInformation, info)
               : -1;
  s32 real_status = rc == 0 ? (s32)info->status : -1;
  s32 user = rc == 0 ? info->user_id : -1;
  if (g_vr.user_id < 0) {
    s32 u = -1;
    if (sceUserServiceGetInitialUser(&u) == 0 && u >= 0)
      g_vr.user_id = u;
  }
  if (user < 0)
    user = g_vr.user_id;
  memset(info, 0, sizeof *info);
  info->status = HMD_STATUS_READY;
  info->user_id = user >= 0 ? user : g_vr.user_id;
  info->panel_width = 1920;
  info->panel_height = 1080;
  info->latency_90hz = 13000;
  info->latency_120hz = 10000;
  info->hmu_mount = !g_vr.hmd_off;
  u32 k = __atomic_fetch_add(&n, 1, __ATOMIC_RELAXED);
  if (k < 4 || k % 600 == 0)
    LOG("hmd: GetDeviceInformation #%u (real rc 0x%x status %d) -> ready, user %d", k, rc,
        real_status, info->user_id);
  return 0;
}

static s32 h_sceHmdGetFieldOfView(s32 handle, struct hmd_fov *fov) {
  if (!fov)
    return HMD_ERR_PARAMETER_NULL;
  *fov = g_vr.title_fov;
  LOG("hmd: GetFieldOfView(0x%x) -> %f %f %f %f", handle, fov->tan_out, fov->tan_in, fov->tan_top,
      fov->tan_bottom);
  return 0;
}

static s32 h_sceHmdGet2DEyeOffset(s32 handle, struct hmd_eye_offset *l, struct hmd_eye_offset *r) {
  if (!l || !r)
    return HMD_ERR_PARAMETER_NULL;
  memset(l, 0, sizeof *l);
  memset(r, 0, sizeof *r);
  l->x = -g_vr.ipd * 0.5f;
  r->x = g_vr.ipd * 0.5f;
  LOG("hmd: Get2DEyeOffset(0x%x) -> +-%f", handle, r->x);
  return 0;
}

/* ---------------------------------------------------------------- reprojection */
static s32 h_sceHmdReprojectionInitialize(const struct hmd_reprojection_resource *res, s32 type,
                                          void *option) {
  if (res)
    LOG("hmd: ReprojectionInitialize(type %d) onion %p garlic %p prio %d mask 0x%lx pipe %u "
        "queue %u",
        type, res->onion_buff, res->garlic_buff, res->thread_priority, res->cpu_affinity_mask,
        res->pipe_id, res->queue_id);
  if (res) {
    g_vr.reproj_prio = res->thread_priority;
    g_vr.reproj_affinity = res->cpu_affinity_mask;
  }
  g_vr.reproj_initialized = 1;
  return 0;
}

static s32 h_sceHmdReprojectionSetDisplayBuffers(s32 vo, s32 i0, s32 i1, void *option) {
  LOG("hmd: ReprojectionSetDisplayBuffers(vo 0x%x, %d, %d, %p)", vo, i0, i1, option);
  g_vr.display_vo = vo;
  g_vr.display_index[0] = i0;
  g_vr.display_index[1] = i1;
  return 0;
}

static s32 h_sceHmdReprojectionSetOutputMinColor(float r, float g, float b) {
  LOG("hmd: ReprojectionSetOutputMinColor(%f %f %f)", r, g, b);
  return 0;
}

static void *vblank_thread(void *arg);
static void raise_vblank(u32 k, int shown);

static s32 h_sceHmdReprojectionSetUserEventEnd(void *eq, s32 id) {
  LOG("hmd: ReprojectionSetUserEventEnd(eq %p, id %d)", eq, id);
  g_vr.end_eq = eq;
  g_vr.end_id = id;
  __atomic_store_n(&g_vr.end_set, 1, __ATOMIC_RELEASE);
  agent_tick();
  return 0;
}

/* Starts the agent's threads once there is something for them to do (also after a hot swap,
 * where the game set its events up with the previous agent). Called from frequent hooks. */
void agent_tick(void) {
  static volatile u32 vblank_started;
  if (g_vr.end_eq && !vblank_started && once(&vblank_started)) {
    u8 attr[64], thr[16];
    scePthreadAttrInit(attr);
    scePthreadAttrSetstacksize(attr, 256 * 1024);
    int rc = scePthreadCreate(thr, attr, vblank_thread, 0, "AstroBotVR2 vblank");
    scePthreadAttrDestroy(attr);
    LOG("agent: vblank thread -> 0x%x (eq %p id %d)", rc, g_vr.end_eq, g_vr.end_id);
  }
  /* PS VR2 once the game has been rendering VR frames for a while (not during its setup). */
  static volatile u32 vr2_once;
  if (g_vr.vr2_started != VR2_BUILD && g_vr.user_id >= 0 && g_vr.frames_in > 120 &&
      once(&vr2_once)) {
    g_vr.vr2_started = VR2_BUILD;
    vr2_start();
  }
}

static void log_tsharp(const char *what, const u32 *t) {
  /* GCN T#: base = dw0 | (dw1 & 0xff) << 32 (in 256-byte units), dfmt dw1[25:20], nfmt dw1[29:26],
   * width-1 dw2[13:0], height-1 dw2[27:14], tiling index dw3[24:20], type dw3[31:28],
   * pitch-1 dw4[26:13]. */
  u64 base = ((u64)t[0] | ((u64)(t[1] & 0xff) << 32)) << 8;
  LOG("  %s T# %08x %08x %08x %08x %08x %08x %08x %08x", what, t[0], t[1], t[2], t[3], t[4], t[5],
      t[6], t[7]);
  LOG("  %s base 0x%lx %ux%u dfmt %u nfmt %u tile %u type %u pitch %u", what, base,
      (t[2] & 0x3fff) + 1, ((t[2] >> 14) & 0x3fff) + 1, (t[1] >> 20) & 0x3f, (t[1] >> 26) & 0xf,
      (t[3] >> 20) & 0x1f, t[3] >> 28, ((t[4] >> 13) & 0x3fff) + 1);
}

/* ---- the game's time step at 90 fps (framerate.txt; the payload's patch_frame_rate) ----
 * Shown a frame for every refresh, the game draws as many as it can, and its time, counted in
 * sixtieths of a second, would run fast. Each frame it hands over, the time its frames take is
 * written where the game keeps its frame rate (a double), its time step (a float) and the step in
 * microseconds (a u64), as AstroQuest's PC version does (known_title.cpp, TimeStep): the average
 * of what frames take, and a little of what its clock is behind or ahead of real time, so that
 * what is seen keeps in step with what is heard. Where frames come steadily every refresh of the
 * headset (or every two or three), exactly that long, as AstroQuest snaps to the game's own
 * sixtieth: each frame then moves the game on by the time it is seen for, not by the few tenths
 * of a millisecond either way that measuring it gives. */
#define STEP_NOMINAL (1.0 / 60.0)
#define STEP_SHORTEST (1.0 / 250.0)
#define STEP_LONGEST (1.0 / 30.0)
#define STEP_STALL 0.25 /* a frame this long is a load or a hitch, not the pace */
#define STEP_FOLLOW 0.15
#define STEP_MOST_OWED 0.1
#define STEP_REPAY 0.1
#define GAME_FRAME_RATE 0x16688a8    /* double */
#define GAME_FRAME_SECONDS 0x16688b0 /* float */
#define GAME_FRAME_US 0x16688b8      /* u64 */
static struct {
  u64 last;
  double average, step, owed;
  double real, stepped; /* for the log */
  u32 frames, held;     /* held: frames given whole refreshes */
} g_step = {0, STEP_NOMINAL, STEP_NOMINAL, 0, 0, 0, 0, 0};

static double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

static void game_time_step(u64 now) {
  if (astro_hdr.frame_pace != 1 || !astro_hdr.game_base)
    return;
  if (!g_step.last) {
    g_step.last = now;
    return;
  }
  double frame = (double)(now - g_step.last) * 1e-6;
  g_step.last = now;
  if (frame <= STEP_STALL) {
    g_step.real += frame, g_step.stepped += g_step.step, g_step.frames++;
    g_step.average += (frame - g_step.average) * STEP_FOLLOW;
    g_step.owed = clampd(g_step.owed + frame - g_step.step, -STEP_MOST_OWED, STEP_MOST_OWED);
    g_step.step = clampd(g_step.average + g_step.owed * STEP_REPAY, STEP_SHORTEST, STEP_LONGEST);
    /* the headset's refresh: 119.88 or 89.91 Hz (framerate.txt) */
    double refresh = (astro_hdr.refresh_hz == 90 ? 90 : 120) / 1.001;
    double period = 1.0 / refresh, whole = (double)(u32)(g_step.average * refresh + 0.5) * period;
    double off = g_step.average - whole;
    if (whole > 0 && whole <= 3 * period && (off < 0 ? -off : off) < 0.04 * period &&
        (g_step.owed < 0 ? -g_step.owed : g_step.owed) < period / 2)
      g_step.step = whole, g_step.owed = 0, g_step.held++;
  }
  u8 *g = (u8 *)astro_hdr.game_base;
  *(volatile double *)(g + GAME_FRAME_RATE) = 1.0 / g_step.step;
  *(volatile float *)(g + GAME_FRAME_SECONDS) = (float)g_step.step;
  *(volatile u64 *)(g + GAME_FRAME_US) = (u64)(g_step.step * 1e6);
}

/* PS VR2 refused its 90 Hz mode (vr2.c): a frame every two refreshes at 120 Hz, the game's own
 * sixtieth back (once more after any step a frame was already taking) */
void game_time_stock(void) {
  astro_hdr.refresh_hz = 0;
  astro_hdr.frame_pace = 2;
  for (int i = 0; i < 2; i++) {
    u8 *g = (u8 *)astro_hdr.game_base;
    if (g) {
      *(volatile double *)(g + GAME_FRAME_RATE) = 60.0;
      *(volatile float *)(g + GAME_FRAME_SECONDS) = (float)STEP_NOMINAL;
      *(volatile u64 *)(g + GAME_FRAME_US) = 16666;
    }
    if (!i)
      sceKernelUsleep(100000);
  }
}

static void game_time_report(void) {
  if (astro_hdr.frame_pace != 1 || !g_step.frames)
    return;
  LOG("hmd: a frame a refresh: frames take %u.%u ms, the time step %u.%u ms, the game ran at "
      "%u%% of its speed (%u%% left to count sixtieths)",
      (u32)(g_step.real / g_step.frames * 1e3), (u32)(g_step.real / g_step.frames * 1e4) % 10,
      (u32)(g_step.step * 1e3), (u32)(g_step.step * 1e4) % 10,
      (u32)(100.0 * g_step.stepped / g_step.real),
      (u32)(100.0 * STEP_NOMINAL * g_step.frames / g_step.real));
  LOG("hmd: %u%% of frames given whole refreshes", 100 * g_step.held / g_step.frames);
  g_step.real = g_step.stepped = 0, g_step.frames = g_step.held = 0;
}

static s32 h_sceHmdReprojectionStart(const struct hmd_reprojection_param *p,
                                     const struct hmd_tracker_state *ts, s64 flip_arg,
                                     s32 option) {
  if (!p || !ts || !p->texture[0] || !p->texture[1])
    return HMD_ERR_PARAMETER_NULL;
  u32 n = __atomic_fetch_add(&g_vr.frames_in, 1, __ATOMIC_RELAXED);
  { /* how many frames the game draws: 60 a second at full speed (resolution.txt) */
    static u64 since;
    static u32 n0;
    u64 now = sceKernelGetProcessTime();
    game_time_step(now);
    if (!since)
      since = now, n0 = n;
    else if (now - since >= 10000000) {
      u32 d = n - n0;
      LOG("hmd: the game drew %u frames in the last 10 s (%u.%u a second)", d, d / 10, d % 10);
      game_time_report();
      since = now, n0 = n;
    }
  }
  if (n < 3 || (n % 3600) == 0) {
    LOG("hmd: ReprojectionStart #%u flip_arg %ld option %d flags 0x%x u40 0x%x u48 0x%lx u50 0x%x "
        "label %p",
        n, flip_arg, option, p->flags, p->unknown_40, p->unknown_48, p->unknown_50,
        p->frame_label);
    log_tsharp("L", p->texture[0]);
    log_tsharp("R", p->texture[1]);
    if (p->sampler) {
      const u32 *s = p->sampler;
      LOG("  S# %08x %08x %08x %08x", s[0], s[1], s[2], s[3]);
    }
    LOG("  uv L %f %f %f %f  R %f %f %f %f", p->uv[0].scale_x, p->uv[0].scale_y,
        p->uv[0].offset_x, p->uv[0].offset_y, p->uv[1].scale_x, p->uv[1].scale_y,
        p->uv[1].offset_x, p->uv[1].offset_y);
    LOG("  pose %f %f %f  q %f %f %f %f  ts %lu frame %u", ts->position[0], ts->position[1],
        ts->position[2], ts->orientation[0], ts->orientation[1], ts->orientation[2],
        ts->orientation[3], ts->timestamp, ts->user_frame_number);
  }
  vr_submit_frame(p, ts, flip_arg);
  /* The PS VR reprojection zeroes the label of every frame older than the newest once it is
   * done with it (libSceHmd sub_fff0); the game waits for that before reusing an eye buffer. */
  static u64 *last_label;
  if (last_label && last_label != p->frame_label)
    *(volatile u64 *)last_label = 0;
  last_label = p->frame_label;
  agent_tick();
  return 0;
}

static s32 h_sceHmdReprojectionStop(void) {
  LOG("hmd: ReprojectionStop");
  return 0;
}

/* 120 Hz: the PS VR reprojection's end-of-refresh event, which the game paces on. Once PS VR2
 * shows the game, it is raised on each refresh of the headset (Hmd2 flips it every one); before
 * that, and if a refresh is late, on a clock at the headset's 119.88 Hz (89.91 in its 90 Hz mode:
 * framerate.txt). A clock of its own
 * would drift from the headset's: every few seconds a frame would come too many or too few. */
static void *vblank_thread(void *arg) {
  (void)arg;
  /* Made from the game's main thread, it would run where that does (core 0 above all) and wake
   * every fraction of a millisecond there: onto the cores and priority of the agent's other
   * threads and the game's own PS VR thread (Hmd::ReproThread: 4 to 6, 256). */
  {
    void *self = scePthreadSelf();
    int a = scePthreadSetaffinity ? scePthreadSetaffinity(self, 0x70) : -1;
    int pr = scePthreadSetprio ? scePthreadSetprio(self, 256) : -1;
    LOG("vblank: on cores 0x70 (0x%x), priority 256 (0x%x)", a, pr);
  }
  u64 next_ns = now_us() * 1000, last_sync = 0;
  u32 seen = gen1_refreshes(), locked = 0, switches = 0;
  while (g_shared.cmd != 1) {
    /* a refresh in us: 120 Hz (119.88), or 90 (89.91) where framerate.txt says 90 (vr2.c may
     * still go back to 120) */
    u32 hz = astro_hdr.refresh_hz == 90 ? 90 : 120, period = 1001000 / hz;
    /* a refresh is due a period after the last: sleep most of that, then watch for it */
    u32 doze = period - period / 6;
    /* the clock read once: read again, it could have passed the moment (the sleep then wrapping
     * to 71 minutes, no refresh events, the game frozen waiting for one) */
    u64 now0 = now_us();
    if (locked && last_sync + doze > now0)
      sceKernelUsleep((u32)(last_sync + doze - now0));
    u64 t0 = now_us();
    int synced = 0;
    for (u64 t = t0; t - t0 < (locked ? 6000 : 1000); t = now_us()) {
      u32 r = gen1_refreshes();
      if (r != seen) {
        seen = r, synced = 1;
        break;
      }
      sceKernelUsleep(locked ? 200 : 500);
    }
    if (synced != (int)locked) {
      locked = synced;
      if (switches++ < 16)
        LOG("vblank: %s (%u Hz)", locked ? "on the headset's refreshes" : "on the clock", hz);
    }
    if (synced) {
      last_sync = now_us();
      next_ns = last_sync * 1000;
    } else {
      next_ns += 1001000000ull / hz; /* ns */
      u64 t = now_us(), next = next_ns / 1000;
      if (next > t)
        sceKernelUsleep((u32)(next - t));
      else if (t - next > 100000)
        next_ns = t * 1000;
    }
    u32 k = __atomic_fetch_add(&g_vr.vblanks, 1, __ATOMIC_RELAXED);
    if (k % 7200 == 7199)
      LOG("status: %u refreshes, %u frames from the game, %u tracker reads", k + 1,
          g_vr.frames_in, g_vr.tracker_reads);
    u64 at = now_us();
    raise_vblank(k, 1);
    /* The game goes on to its next frame after two refreshes of its PS VR. At 90 fps
     * (framerate.txt) its PS VR refreshes twice for each of the headset's, as AstroQuest's
     * emulated headset does at a pace of one (videoout/driver.cpp): the second half way. */
    if (astro_hdr.frame_pace == 1) {
      u64 half = at + period / 2, t = now_us();
      if (half > t)
        sceKernelUsleep((u32)(half - t));
      raise_vblank(k, 0);
    }
  }
  return 0;
}

/* a refresh of the game's PS VR; `shown`: one of the headset's, where the newest frame is shown */
static void raise_vblank(u32 k, int shown) {
  if (g_vr.vbl_eq) {
    /* As the PS VR reprojection at half rate: a frame is shown for two refreshes, then the
     * newest one the game handed over; at 90 fps for one of the headset's. */
    static u32 shown_for;
    u32 w = g_vr.frame_w;
    u32 pace = astro_hdr.frame_pace == 1 ? 1 : 2; /* 1: 90 fps (framerate.txt) */
    if (shown && ++shown_for >= pace && w &&
        g_vr.frame[w & 3].flip_arg != g_vr.vbl_flip_arg) {
      g_vr.vbl_flip_arg = g_vr.frame[w & 3].flip_arg;
      shown_for = 0;
    }
    u32 lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    g_vr.vbl_tsc = ((u64)hi << 32) | lo;
    g_vr.vbl_time = now_us();
    g_vr.vbl_count++;
    sceKernelTriggerUserEvent(g_vr.vbl_eq, VBL_USER_ID, 0);
  }
  if (g_vr.end_eq) {
    int rc = sceKernelTriggerUserEvent(g_vr.end_eq, g_vr.end_id, 0);
    if (rc != 0) {
      /* The real library adds the user event to the game's queue itself. */
      int a = sceKernelAddUserEvent(g_vr.end_eq, g_vr.end_id);
      int rc2 = sceKernelTriggerUserEvent(g_vr.end_eq, g_vr.end_id, 0);
      static u32 n;
      LOG_FIRST(n, 4, "vblank: trigger -> 0x%x, AddUserEvent -> 0x%x, trigger -> 0x%x", rc, a, rc2);
    } else if (k < 2 && shown) {
      LOG("vblank: trigger ok");
    }
  }
}

/* ---------------------------------------------------------------- main port at 120 Hz */
/* The game paces its renderer on vblank events of its main VideoOut port (on the queue it gave
 * the PS VR reprojection) and on that port's flip status: with PS VR the reprojection flipped
 * it at 120 Hz with each frame's flip_arg. Here it is the 60 Hz TV and nothing flips it, which
 * holds the game to 30 fps. Its vblank event there is replaced by a user event the vblank
 * thread raises every 120 Hz refresh, handed to the game as a VideoOut event, and the port's
 * flip status reports those refreshes. */
#define EVFILT_USER_ (-11)
#define EVFILT_VIDEO_OUT_ (-13)

static s32 h_sceVideoOutAddVblankEvent(void *eq, s32 vo, void *udata) {
  if (g_vr.end_eq && eq == g_vr.end_eq) {
    g_vr.vbl_eq = eq;
    g_vr.main_vo = vo;
    s32 rc = sceKernelAddUserEventEdge(eq, VBL_USER_ID); /* auto-clearing */
    LOG("videoout: AddVblankEvent(eq %p, port 0x%x) on the VR queue -> 120 Hz user event (0x%x)", eq,
        vo, rc);
    return 0;
  }
  return CALL_ORIG(s32(*)(void *, s32, void *), sceVideoOutAddVblankEvent, eq, vo, udata);
}

static s32 h_sceKernelWaitEqueue(void *eq, u8 *ev, s32 num, s32 *out, u32 *timo) {
  s32 rc = CALL_ORIG(s32(*)(void *, u8 *, s32, s32 *, u32 *), sceKernelWaitEqueue, eq, ev, num, out,
                     timo);
  if (rc == 0 && eq && eq == g_vr.vbl_eq && ev && out)
    for (s32 i = 0; i < *out; i++) {
      u8 *e = ev + (u64)i * 32; /* struct kevent: ident, filter, flags, fflags, data, udata */
      if (*(u64 *)e == VBL_USER_ID && *(s16 *)(e + 8) == EVFILT_USER_) {
        *(u64 *)e = 1; /* SCE_VIDEO_OUT_EVENT_VBLANK */
        *(s16 *)(e + 8) = EVFILT_VIDEO_OUT_;
        *(u64 *)(e + 16) = g_vr.vbl_count;
      }
    }
  return rc;
}

/* SceVideoOutFlipStatus: count, processTime, tsc, flipArg, submitTsc, reserved, gcQueueNum,
 * flipPendingNum, currentBuffer */
static s32 h_sceVideoOutGetFlipStatus(s32 vo, u64 *st) {
  if (g_vr.vbl_eq && vo == g_vr.main_vo && st) {
    memset(st, 0, 0x40);
    st[0] = g_vr.vbl_count;
    st[1] = g_vr.vbl_time;
    st[2] = g_vr.vbl_tsc;
    st[3] = (u64)g_vr.vbl_flip_arg;
    st[4] = g_vr.vbl_tsc;
    return 0;
  }
  return CALL_ORIG(s32(*)(s32, u64 *), sceVideoOutGetFlipStatus, vo, st);
}

/* ---------------------------------------------------------------- pad */
/* The game copies only acceleration and angular velocity from each sample; libScePad's own
 * fused orientation (+0x0c, tilt-corrected) becomes the tracked controller's orientation. */
/* The game's rumble, seen by pads.c (the right trigger shakes with it) on its way to the
 * DualSense. */
static s32 h_scePadSetVibration(s32 handle, const u8 *param) {
  pads_vibration(handle, param);
  return CALL_ORIG(s32(*)(s32, const u8 *), scePadSetVibration, handle, param);
}

/* The DualSense's triggers work the touchpad (triggerpad.txt) and get their effects (pads.c). */
static s32 h_scePadRead(s32 handle, u8 *data, s32 num) {
  static s32 player = -1; /* the first controller the game reads is the one it tracks */
  s32 n = CALL_ORIG(s32(*)(s32, u8 *, s32), scePadRead, handle, data, num);
  if (player < 0 && n > 0)
    player = handle;
  if (handle == player)
    n = pads_read(handle, data, num, n);
  for (s32 i = 0; data && handle == player && i < n; i++)
    vr_pad_read(data + (u64)i * 0x78);
  return n;
}

/* ---------------------------------------------------------------- system service */
/* With PS VR2 in VR mode the system reports this PS4 title as running in the background
 * (status byte 5), and the game pauses on that (its VR loop then hands over a black eye
 * texture). The system-UI-overlay flag (byte 4) still pauses it, so the PS menu works. */
static s32 h_sceSystemServiceGetStatus(u8 *st) {
  s32 rc = CALL_ORIG(s32(*)(u8 *), sceSystemServiceGetStatus, st);
  if (rc == 0 && st && g_vr.vr2_started)
    st[5] = 0;
  /* With the headset off the player's head, a console puts its own screen over the game
   * (isSystemUiOverlaid, byte 4), and that is what the game pauses for (AstroQuest). */
  if (rc == 0 && st && g_vr.hmd_off)
    st[4] = 1;
  /* the game only asks for events while the status counts some (eventNum, +0) */
  if (rc == 0 && st && vr_reset_event(0))
    *(s32 *)st += 1;
  return rc;
}

/* A seat reset tells the game to recentre, as a console does when the player resets the view. */
#define SYSTEM_EVENT_RESET_VR_POSITION 0x1000000a
static s32 h_sceSystemServiceReceiveEvent(u8 *ev) {
  if (ev && vr_reset_event(1)) {
    memset(ev, 0, 4 + 8192); /* SceSystemServiceEvent: type, 8 KiB of parameters */
    *(u32 *)ev = SYSTEM_EVENT_RESET_VR_POSITION;
    LOG("system: ResetVrPosition -> game");
    return 0;
  }
  return CALL_ORIG(s32(*)(u8 *), sceSystemServiceReceiveEvent, ev);
}

/* ---------------------------------------------------------------- setup dialog */
static s32 h_sceHmdSetupDialogInitialize(void) {
  static u32 n;
  LOG_FIRST(n, 3, "hmdsetup: Initialize");
  return 0;
}
static s32 h_sceHmdSetupDialogOpen(const void *param) {
  /* OrbisHmdSetupDialogParam: CommonDialog base (48 bytes), u64 size, s32 user_id */
  s32 user = param ? *(const s32 *)((const u8 *)param + 56) : -1;
  static u32 n;
  LOG_FIRST(n, 3, "hmdsetup: Open(%p) user %d", param, user);
  if (user >= 0)
    g_vr.user_id = user;
  return 0;
}
/* A real dialog the game opened before the hooks went in (the agent came late) is ShellUI's
 * "connect PS VR" screen. Terminate alone left it on screen until a quick-settings visit or a
 * headset off/on cleared it (issue #4), so it is closed the CommonDialog way: real Close, real
 * UpdateStatus until FINISHED, and only then does the game see FINISHED and go on. */
static s32 h_sceHmdSetupDialogUpdateStatus(void) {
  static u32 closing;
  static u64 since;
  s32 real = CALL_ORIG(s32(*)(void), sceHmdSetupDialogUpdateStatus);
  if (real == CDLG_STATUS_RUNNING) {
    if (!closing) {
      closing = 1;
      since = now_us();
      s32 rc = sceHmdSetupDialogClose ? sceHmdSetupDialogClose() : -1;
      LOG("hmdsetup: the real dialog is up (opened before the agent): Close -> 0x%x", rc);
    }
    if (now_us() - since < 5000000)
      return CDLG_STATUS_RUNNING;
    if (closing == 1) {
      closing = 2;
      LOG("hmdsetup: the real dialog is still up after 5 s");
    }
    return CDLG_STATUS_FINISHED;
  }
  if (closing) {
    LOG("hmdsetup: the real dialog closed after %lu ms (status 0x%x)",
        (unsigned long)((now_us() - since) / 1000), real);
    closing = 0;
  }
  return CDLG_STATUS_FINISHED;
}
static s32 h_sceHmdSetupDialogGetResult(struct hmd_setup_dialog_result *r) {
  static u32 n;
  LOG_FIRST(n, 3, "hmdsetup: GetResult -> OK");
  if (r)
    r->result = 0;
  return 0;
}
static s32 h_sceHmdSetupDialogTerminate(void) {
  static u32 n;
  /* A dialog the real library opened before the hooks went in is closed by the real one. */
  s32 real = CALL_ORIG(s32(*)(void), sceHmdSetupDialogTerminate);
  LOG_FIRST(n, 3, "hmdsetup: Terminate (real -> 0x%x)", real);
  return 0;
}

/* ---------------------------------------------------------------- libSceVrTracker */
static s32 h_sceVrTrackerQueryMemory(const void *param, struct vrt_query_memory_result *r) {
  LOG("vrt: QueryMemory");
  if (!r)
    return VRT_ERR_ARGUMENT_INVALID;
  u32 size = r->size;
  memset(r, 0, sizeof *r);
  r->size = size;
  r->onion_size = 0x400000;
  r->onion_align = 0x10000;
  r->garlic_size = 0x3000000;
  r->garlic_align = 0x10000;
  r->work_size = 0x1000000;
  r->work_align = 0x10000;
  return 0;
}

static s32 h_sceVrTrackerInit(const void *param) {
  LOG("vrt: Init(%p)", param);
  g_vr.tracker_init = 1;
  return 0;
}

static s32 h_sceVrTrackerTerm(void) {
  LOG("vrt: Term");
  g_vr.tracker_init = 0;
  return 0;
}

static s32 h_sceVrTrackerRegisterDevice(s32 type, s32 handle) {
  LOG("vrt: RegisterDevice(type %d, handle 0x%x)", type, handle);
  if (type == VRT_DEVICE_HMD)
    g_vr.hmd_tracker_handle = handle;
  else if (type == VRT_DEVICE_DUALSHOCK4 && !g_vr.pad_tracker_handle)
    g_vr.pad_tracker_handle = handle;
  return 0;
}

static s32 h_sceVrTrackerUnregisterDevice(s32 handle) {
  LOG("vrt: UnregisterDevice(0x%x)", handle);
  if (handle == g_vr.pad_tracker_handle)
    g_vr.pad_tracker_handle = 0;
  return 0;
}

static s32 h_sceVrTrackerGpuSubmit(const void *p) { return 0; }
static s32 h_sceVrTrackerGpuWait(const void *p) { return 0; }
static s32 h_sceVrTrackerCpuProcess(const void *p) { return 0; }
/* A console's tracker answers "calibrating" for a moment after sceVrTrackerRecalibrate, then
 * "tracking" again. The game from 1.01 on waits on its silhouette screen until it has seen that
 * for the controller (AstroQuest 0.18), so at least one result says so, however late it asks. */
static struct {
  volatile u64 until;
  volatile u32 reported;
} g_recal[4] = {{0, 1}, {0, 1}, {0, 1}, {0, 1}};

static int recalibrating(u32 type, u64 now) {
  if (g_recal[type].reported && now >= g_recal[type].until)
    return 0;
  g_recal[type].reported = 1;
  return 1;
}

static s32 h_sceVrTrackerRecalibrate(const u32 *p) {
  u32 type = p ? p[1] : 0;
  LOG("vrt: Recalibrate(device %u, calibration %u)", type, p ? p[2] : 0);
  if (type < 4) {
    g_recal[type].until = now_us() + 200000;
    g_recal[type].reported = 0;
  }
  if (type == VRT_DEVICE_HMD)
    vr_recenter();
  return 0;
}
/* How the game registers its controllers (Func_B4D26B7D8B18DF06(type, handle, colour); the HMD
 * goes through RegisterDevice): type 1 = DualShock 4, 2 = Move; colour = light bar 0..4. */
static s32 h_sceVrTrackerFuncB4D2(s32 type, s32 handle, s32 colour) {
  LOG("vrt: register controller (type %d, handle 0x%x, colour %d)", type, handle, colour);
  if (type == VRT_DEVICE_DUALSHOCK4 && !g_vr.pad_tracker_handle) {
    g_vr.pad_tracker_handle = handle;
    g_vr.pad_led = colour;
  }
  return 0;
}

static void write_pose(struct vrt_pose *o, const struct pose *p) {
  o->px = p->pos[0];
  o->py = p->pos[1];
  o->pz = p->pos[2];
  o->qx = p->rot[0];
  o->qy = p->rot[1];
  o->qz = p->rot[2];
  o->qw = p->rot[3];
}

static s32 h_sceVrTrackerGetResult(const struct vrt_get_result_param *param, struct vrt_result *r) {
  static u32 n;
  if (!param || !r)
    return VRT_ERR_ARGUMENT_INVALID;
  s32 handle = param->handle;
  int is_hmd = handle == g_vr.hmd_tracker_handle;
  int is_pad = !is_hmd && handle == g_vr.pad_tracker_handle;
  memset(r, 0, sizeof *r);
  r->handle = handle;
  r->user_frame_number = param->user_frame_number;
  r->camera_orientation[3] = 1.0f;
  if (!is_hmd && !is_pad) {
    r->status = 2; /* not tracking */
    return 0;
  }
  agent_tick();
  __atomic_fetch_add(&g_vr.tracker_reads, 1, __ATOMIC_RELAXED);
  struct tracked dev;
  u64 now = now_us();
  vr_get_pose(is_hmd, param->prediction_time, &dev);
  r->connected = 1;
  r->timestamp = param->prediction_time ? param->prediction_time : now;
  r->device_timestamp = now;
  r->led_color = is_pad ? (u32)g_vr.pad_led : 0;
  r->status = recalibrating(is_hmd ? VRT_DEVICE_HMD : VRT_DEVICE_DUALSHOCK4, now) ? 3 : 1;
  r->position_quality = 9;
  r->orientation_quality = 9;
  for (int i = 0; i < 3; i++) {
    r->vel[i] = dev.vel[i];
    r->ang_vel[i] = dev.ang_vel[i];
  }
  if (is_pad) {
    write_pose(&r->pad.device_pose, &dev.pose);
  } else {
    write_pose(&r->hmd.device_pose, &dev.pose);
    write_pose(&r->hmd.head_pose, &dev.head);
    write_pose(&r->hmd.left_eye_pose, &dev.eye[0]);
    write_pose(&r->hmd.right_eye_pose, &dev.eye[1]);
    r->hmd.rear_tracking_status = 1;
    r->hmd.sensor_read_system_timestamp = now;
  }
  LOG_FIRST(n, 6, "vrt: GetResult(%s 0x%x, type %u, pred %lu, orient %u, usage %u) pos %f %f %f",
            is_hmd ? "hmd" : "pad", handle, param->result_type, param->prediction_time,
            param->orientation_type, param->usage_type, dev.pose.pos[0], dev.pose.pos[1],
            dev.pose.pos[2]);
  return 0;
}

/* ---------------------------------------------------------------- libSceCamera */
#define CAM_W 1280
#define CAM_H 800
static u8 g_cam_frame[CAM_W * CAM_H * 2] __attribute__((aligned(256)));
static struct {
  volatile u32 started;
  u32 format[2][4];
  struct cam_exposure_gain eg[2];
  u64 count, frame_time, next_time;
} g_cam;

static s32 h_sceCameraOpen(s32 user, s32 type, s32 index, void *param) {
  LOG("cam: Open(user %d, type %d, index %d) -> 1", user, type, index);
  return 1;
}
static s32 h_sceCameraStart(s32 handle, const void *param) {
  LOG("cam: Start(%d)", handle);
  g_cam.started = 1;
  g_cam.next_time = 0;
  return 0;
}
static s32 h_sceCameraStop(s32 handle) {
  LOG("cam: Stop(%d)", handle);
  g_cam.started = 0;
  return 0;
}
static s32 h_sceCameraSetConfig(s32 handle, const struct cam_config *c) {
  if (c) {
    LOG("cam: SetConfig(%d, type %u, fmt0 %u/%u/%u/%u fmt1 %u, %u fps)", handle, c->type,
        c->ext[0].format.level[0], c->ext[0].format.level[1], c->ext[0].format.level[2],
        c->ext[0].format.level[3], c->ext[1].format.level[0], c->ext[0].framerate);
    for (int d = 0; d < 2; d++)
      for (int l = 0; l < 4; l++)
        g_cam.format[d][l] = c->ext[d].format.level[l];
  }
  return 0;
}
static s32 h_sceCameraSetVideoSync(s32 handle, const void *p) { return 0; }
static s32 h_sceCameraSetAutoWhiteBalance(s32 handle, s32 ch, u32 en, void *opt) { return 0; }
static s32 h_sceCameraSetExposureGain(s32 handle, s32 channel, const struct cam_exposure_gain *eg,
                                      void *opt) {
  if (eg)
    for (int d = 0; d < 2; d++)
      if (channel & (1 << d))
        g_cam.eg[d] = *eg;
  return 0;
}
static s32 h_sceCameraGetCalibrationData(const u32 *param, struct cam_calibration_data *out) {
  LOG("cam: GetCalibrationData");
  if (!param || !out)
    return CAM_ERR_PARAM;
  memset(out, 0, sizeof *out);
  out->format_type = param[1];
  out->function_type = param[2];
  return 0;
}
static s32 h_sceCameraGetFrameData(s32 handle, struct cam_frame_data *fd) {
  static u32 n;
  if (!fd || fd->size_this > sizeof(struct cam_frame_data) + 64)
    return CAM_ERR_PARAM;
  if (!g_cam.started)
    return CAM_ERR_NOT_START;
  if ((fd->read_mode & 1) || g_cam.count == 0) {
    u64 t = now_us();
    if (g_cam.next_time > t)
      sceKernelUsleep((u32)(g_cam.next_time - t));
    g_cam.frame_time = now_us();
    g_cam.next_time =
        (g_cam.next_time > g_cam.frame_time ? g_cam.next_time : g_cam.frame_time) + 16667;
    g_cam.count++;
  }
  struct cam_frame_data f;
  memset(&f, 0, sizeof f);
  for (int d = 0; d < 2; d++) {
    for (int l = 0; l < 4; l++) {
      u32 w = CAM_W >> l, h = CAM_H >> l;
      f.position[d][l].xsize = w;
      f.position[d][l].ysize = h;
      f.frame[d][l] = g_cam_frame;
      f.frame_garlic[d][l] = g_cam_frame;
      f.frame_size[d][l] = w * h * 2;
      f.meta.format[d][l] = g_cam.format[d][l];
    }
    f.status[d] = 1;
    f.meta.frame[d] = g_cam.count - 1;
    f.meta.timestamp[d] = g_cam.frame_time;
    f.meta.device_timestamp[d] = (u32)g_cam.frame_time;
    f.meta.exposure_gain[d] = g_cam.eg[d];
  }
  f.meta.acc_y = 1.0f;
  f.meta.vcounter = g_cam.count - 1;
  size_t hdr = 8, size = fd->size_this < sizeof f ? fd->size_this : sizeof f;
  if (size > hdr)
    memcpy((u8 *)fd + hdr, (u8 *)&f + hdr, size - hdr);
  LOG_FIRST(n, 2, "cam: GetFrameData(size %u, mode %u) frame %lu", fd->size_this, fd->read_mode,
            g_cam.count - 1);
  return 0;
}

/* ---------------------------------------------------------------- sysmodule / videoout */
static s32 h_sceSysmoduleLoadModule(u16 id) {
  s32 rc = CALL_ORIG(s32(*)(u16), sceSysmoduleLoadModule, id);
  LOG("sysmodule: LoadModule(0x%x) -> 0x%x", id, rc);
  /* Loading a module re-binds the game's imports from it, over our hooks: have the
   * injector re-point them before the game can call the real functions. */
  __atomic_store_n(&g_shared.repatch, 1, __ATOMIC_RELEASE);
  for (int i = 0; i < 400 && __atomic_load_n(&g_shared.repatch, __ATOMIC_ACQUIRE); i++)
    sceKernelUsleep(5000);
  LOG("sysmodule: re-patch %s", g_shared.repatch ? "timed out" : "done");
  return rc;
}

static s32 h_sceSysmoduleIsLoaded(u16 id) {
  s32 rc = CALL_ORIG(s32(*)(u16), sceSysmoduleIsLoaded, id);
  static u32 n;
  LOG_FIRST(n, 20, "sysmodule: IsLoaded(0x%x) -> 0x%x", id, rc);
  return rc;
}

#define BUS_MAIN 0
static s32 g_main_port = -1;

static s32 h_sceVideoOutOpen(s32 user, s32 bus, s32 index, const void *param) {
  s32 rc = CALL_ORIG(s32(*)(s32, s32, s32, const void *), sceVideoOutOpen, user, bus, index, param);
  LOG("videoout: Open(user %d, bus %d, index %d, %p) -> 0x%x", user, bus, index, param, rc);
  if (bus == BUS_MAIN && rc > 0 && g_main_port < 0)
    g_main_port = rc;
  return rc;
}

s32 hooks_register_buffers(s32 port, s32 start, void *const *addrs, s32 n, const void *attr) {
  return CALL_ORIG(s32(*)(s32, s32, void *const *, s32, const void *), sceVideoOutRegisterBuffers,
                   port, start, addrs, n, attr);
}

/* ---------------------------------------------------------------- audio */
/* The game's audio ports, and where the system sends them. With PS VR the wearer heard the main
 * port and the TV the AUX port (type 127, a mix for whoever watches), and the BGM port (type 1)
 * went to both. PS VR2 keeps the TV quiet, so the AUX port plays silence and the BGM port opens
 * as a main port, which the system sends to the headset's headphones only. A port's type is in
 * bits 16-23 of its handle. */
#define AUDIO_MAIN 0
#define AUDIO_BGM 1
#define AUDIO_AUX 127
static struct {
  s32 handle, type;
} g_audio[8];
static volatile u32 g_naudio, g_aux_silenced;
/* the longest buffer a port takes: 2048 samples of 8 float channels */
static const u8 g_silence[2048 * 8 * 4];

static int is_aux(s32 h) { return h >= 0 && ((h >> 16) & 0xff) == AUDIO_AUX; }

static s32 h_sceAudioOutOpen(s32 user, s32 type, s32 index, u32 len, u32 freq, u32 param) {
  s32 h = -1;
  if (type == AUDIO_BGM)
    h = CALL_ORIG(s32(*)(s32, s32, s32, u32, u32, u32), sceAudioOutOpen, user, AUDIO_MAIN, index,
                  len, freq, param);
  int moved = h >= 0;
  if (h < 0)
    h = CALL_ORIG(s32(*)(s32, s32, s32, u32, u32, u32), sceAudioOutOpen, user, type, index, len,
                  freq, param);
  LOG("audio: Open(user 0x%x, type %d, len %u, %u Hz, format 0x%x) -> 0x%x%s", user, type, len,
      freq, param, h,
      moved ? " (as a main port: headphones only)"
            : type == AUDIO_AUX && h >= 0 ? " (TV mix: played as silence)" : "");
  u32 n = g_naudio;
  if (h >= 0 && n < 8) {
    g_audio[n].handle = h, g_audio[n].type = type;
    g_naudio = n + 1;
  }
  return h;
}

static s32 h_sceAudioOutOutput(s32 h, const void *buf) {
  if (buf && is_aux(h)) {
    buf = g_silence;
    __atomic_fetch_add(&g_aux_silenced, 1, __ATOMIC_RELAXED);
  }
  return CALL_ORIG(s32(*)(s32, const void *), sceAudioOutOutput, h, buf);
}

/* SceAudioOutOutputParam */
struct audio_out_param {
  s32 handle;
  const void *ptr;
};

static s32 h_sceAudioOutOutputs(const struct audio_out_param *p, u32 num) {
  struct audio_out_param q[25];
  if (p && num <= 25) {
    for (u32 i = 0; i < num; i++) {
      q[i] = p[i];
      if (q[i].ptr && is_aux(q[i].handle)) {
        q[i].ptr = g_silence;
        __atomic_fetch_add(&g_aux_silenced, 1, __ATOMIC_RELAXED);
      }
    }
    p = q;
  }
  return CALL_ORIG(s32(*)(const struct audio_out_param *, u32), sceAudioOutOutputs, p, num);
}

void hooks_log_audio(void) {
  for (u32 i = 0; i < g_naudio; i++) {
    u8 st[32];
    memset(st, 0, sizeof st);
    s32 rc = sceAudioOutGetPortState ? sceAudioOutGetPortState(g_audio[i].handle, st) : -1;
    /* SceAudioOutPortState: output (u16, connected devices), channels, volume, reroute count */
    LOG("audio: port type %d (0x%x): state 0x%x output 0x%x channels %u volume %d reroutes %u",
        g_audio[i].type, g_audio[i].handle, rc, *(u16 *)st, st[2], *(s16 *)(st + 4),
        *(u16 *)(st + 6));
  }
  LOG("audio: %u TV mix buffers played as silence", g_aux_silenced);
}

static s32 h_sceVideoOutSubmitFlip(s32 vo, s32 index, u32 mode, s64 arg) {
  s32 rc = CALL_ORIG(s32(*)(s32, s32, u32, s64), sceVideoOutSubmitFlip, vo, index, mode, arg);
  static u32 n;
  LOG_FIRST(n, 12, "videoout: game flip(port 0x%x, buffer %d, mode %u, arg %ld) -> 0x%x", vo, index,
            mode, arg, rc);
  return rc;
}

static s32 h_sceVideoOutRegisterBuffers(s32 h, s32 start, void *const *addrs, s32 n,
                                        const u32 *attr) {
  s32 rc = CALL_ORIG(s32(*)(s32, s32, void *const *, s32, const u32 *), sceVideoOutRegisterBuffers,
                     h, start, addrs, n, attr);
  LOG("videoout: RegisterBuffers(0x%x, start %d, n %d, %p) -> 0x%x", h, start, n,
      n > 0 ? addrs[0] : 0, rc);
  if (attr)
    LOG("  attr %08x %08x %08x %08x %08x %08x %08x %08x", attr[0], attr[1], attr[2], attr[3],
        attr[4], attr[5], attr[6], attr[7]);
  for (s32 i = 0; i < n && i < 8; i++)
    if (start + i >= 0 && start + i < 16)
      g_vr.vo_buffers[start + i] = addrs[i];
  if (rc >= 0 && h == g_main_port && start == 0)
    mirror_note_port(h, attr);
  return rc;
}

static s32 h_sceVideoOutSetBufferAttribute(u32 *attr, u32 fmt, u32 tiling, u32 aspect, u32 w,
                                           u32 h, u32 pitch) {
  LOG("videoout: SetBufferAttribute(fmt 0x%x, tiling %u, aspect %u, %ux%u pitch %u)", fmt, tiling,
      aspect, w, h, pitch);
  return CALL_ORIG(s32(*)(u32 *, u32, u32, u32, u32, u32, u32), sceVideoOutSetBufferAttribute, attr,
                   fmt, tiling, aspect, w, h, pitch);
}

static s32 h_sceVideoOutGetDeviceCapabilityInfo_(s32 h, u64 *info) {
  s32 rc = CALL_ORIG(s32(*)(s32, u64 *), sceVideoOutGetDeviceCapabilityInfo_, h, info);
  static u32 n;
  if (info) {
    LOG_FIRST(n, 4, "videoout: GetDeviceCapabilityInfo(0x%x) -> 0x%x cap 0x%lx, adding VR view", h,
              rc, info[0]);
    info[0] |= 0x20;
  }
  return 0;
}

/* The game asks for the PS VR output mode (119.88 Hz, refresh code 0x0d) on its main port.
 * Passed through, the system sees a PS VR mode with no PS VR attached and suspends the game
 * ("can't continue ... PlayStation VR isn't connected"), so it is only pretended. */
static s32 h_sceVideoOutConfigureOutputMode_(s32 h, u32 a1, const void *mode, const void *opt) {
  const u8 *m = mode;
  if (m && m[8] == 0x0d) {
    LOG("videoout: ConfigureOutputMode(0x%x, %u) 119.88 Hz VR mode: pretended", h, a1);
    g_vr.vr_mode_vo = h;
    return 0;
  }
  s32 rc = CALL_ORIG(s32(*)(s32, u32, const void *, const void *), sceVideoOutConfigureOutputMode_,
                     h, a1, mode, opt);
  if (m)
    LOG("videoout: ConfigureOutputMode(0x%x, %u) mode %02x %02x %02x %02x %02x %02x %02x %02x "
        "%02x %02x %02x %02x -> 0x%x",
        h, a1, m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11], rc);
  return rc;
}

static s32 h_sceVideoOutModeSetAny_(void *mode, u32 size) {
  s32 rc = CALL_ORIG(s32(*)(void *, u32), sceVideoOutModeSetAny_, mode, size);
  LOG("videoout: ModeSetAny(%p, %u) -> 0x%x", mode, size, rc);
  return rc;
}

static s32 h_sceVideoOutGetResolutionStatus(s32 h, u32 *st) {
  s32 rc = CALL_ORIG(s32(*)(s32, u32 *), sceVideoOutGetResolutionStatus, h, st);
  static u32 n;
  if (st && rc == 0 && h == g_vr.vr_mode_vo && g_vr.vr_mode_vo)
    *(u64 *)(st + 4) = 0x0d; /* refreshRate: 119.88 Hz, as the PS VR mode would give */
  if (st)
    LOG_FIRST(n, 6, "videoout: GetResolutionStatus(0x%x) -> 0x%x %ux%u refresh 0x%x", h, rc, st[0],
              st[1], st[4]);
  return rc;
}

/* ---------------------------------------------------------------- the video decoder's GPU queues
 * The tutorial screens play with AvPlayer's Software2 decoder (Videodec2), which maps a GPU compute
 * queue (sceGnmMapComputeQueue, through libSceVdecCore) when a video starts. With the PS5
 * libraries in the game, every new gen1 compute queue is refused (0x80d170ff on all pipes; queues
 * mapped before keep working), so the decoder never started and the screens stayed blue (issue
 * #4). Two of its queues are made before the PS5 libraries load, on pipe 2 (Hmd2's queue is pipe 1
 * queue 0), and lent to AvPlayer in place of the ones it would make. */
#define VQ_N 2
static struct {
  u64 handle;
  volatile u32 used;
} g_vq[VQ_N];
static int vq_alloc(const void *cfg, const void *mem, u64 *out) {
  for (u32 i = 0; i < VQ_N && out; i++)
    if (g_vq[i].handle && !__atomic_exchange_n(&g_vq[i].used, 1, __ATOMIC_ACQ_REL)) {
      *out = g_vq[i].handle;
      return 0;
    }
  int rc = sceVideodec2AllocateComputeQueue(cfg, mem, out);
  LOG("video: no free decoder queue; AvPlayer's own -> 0x%x", rc);
  return rc;
}

static int vq_release(u64 q) {
  for (u32 i = 0; i < VQ_N; i++)
    if (g_vq[i].handle && g_vq[i].handle == q) {
      __atomic_store_n(&g_vq[i].used, 0, __ATOMIC_RELEASE);
      return 0;
    }
  return sceVideodec2ReleaseComputeQueue(q);
}

void hooks_video_queues(void) {
  agent_request(CMD_RESOLVE); /* the game loaded Videodec2 after the agent went in */
  if (!sceVideodec2QueryComputeMemoryInfo || !sceVideodec2AllocateComputeQueue ||
      !sceVideodec2ReleaseComputeQueue) {
    LOG("video: libSceVideodec2 isn't loaded: no decoder queues");
    return;
  }
  /* SceVideodec2ComputeMemoryInfo: size of the struct, memory size, memory */
  u64 mi[3] = {0x18, 0, 0};
  int rc = sceVideodec2QueryComputeMemoryInfo(mi);
  u32 made = 0;
  for (u32 i = 0; rc == 0 && i < VQ_N; i++) {
    void *mem = vr2_dalloc((mi[1] + 0x1fffff) & ~(u64)0x1fffff, 0x200000);
    /* SceVideodec2ComputeConfigInfo: size, u16 pipe, u16 queue, checkMemoryType 0 */
    u64 cfg[2] = {0x10, 2 | ((u64)i << 16)}, mem_info[3] = {0x18, mi[1], (u64)mem};
    rc = mem ? sceVideodec2AllocateComputeQueue(cfg, mem_info, &g_vq[i].handle) : -1;
    made += rc == 0;
  }
  LOG("video: %u decoder queues ready on pipe 2 (%lu KB each, 0x%x)", made,
      (unsigned long)(mi[1] >> 10), rc);
}

static void video_queues_lend(void) {
  static volatile u32 done;
  if (!g_vq[0].handle || !once(&done))
    return;
  int m = vr2_find_module("libSceAvPlayer.sprx");
  int a = vr2_override(m, "eD+X2SmxUt4", (void *)vq_alloc);     /* AllocateComputeQueue */
  int r = vr2_override(m, "UvtA3FAiF4Y", (void *)vq_release);   /* ReleaseComputeQueue */
  LOG("video: AvPlayer (%d) gets the decoder queues (%d %d)", m, a, r);
}

/* ---------------------------------------------------------------- libSceAvPlayer (logged)
 * The game plays its tutorial videos with AvPlayer. Passed through; what AvPlayer reports
 * (events, warnings, whether frames come) goes to the log. SceAvPlayerInitData: event
 * replacement (object, callback) at +0x50, 0x78 bytes in all. */
struct avp_watch {
  void *handle, *game_obj;
  void (*game_cb)(void *, s32, s32, void *);
  u32 frames, empty;
  u8 init[0x78];
};
static struct avp_watch g_avp[4];
static u32 g_avp_next;

static struct avp_watch *avp_find(void *h) {
  for (u32 i = 0; i < 4; i++)
    if (h && g_avp[i].handle == h)
      return &g_avp[i];
  return 0;
}

static void avp_event(void *p, s32 event, s32 src, void *data) {
  struct avp_watch *w = p;
  static u32 n;
  if (event == 0x20 && data) /* WarningId */
    LOG_FIRST(n, 60, "avplayer: %p warning 0x%x (stream %d)", w->handle, *(s32 *)data, src);
  else
    LOG_FIRST(n, 60, "avplayer: %p event 0x%x (stream %d)", w->handle, event, src);
  if (w->game_cb)
    w->game_cb(w->game_obj, event, src, data);
}

static void *h_sceAvPlayerInit(const u8 *init) {
  video_queues_lend();
  struct avp_watch *w = &g_avp[__atomic_fetch_add(&g_avp_next, 1, __ATOMIC_RELAXED) % 4];
  const u8 *use = init;
  w->handle = 0, w->frames = w->empty = 0;
  if (init) {
    memcpy(w->init, init, sizeof w->init);
    w->game_obj = *(void *const *)(init + 0x50);
    w->game_cb = *(void *const *)(init + 0x58);
    *(void **)(w->init + 0x50) = w;
    *(void **)(w->init + 0x58) = (void *)avp_event;
    use = w->init;
  }
  void *h = CALL_ORIG(void *(*)(const u8 *), sceAvPlayerInit, use);
  w->handle = h;
  if (init)
    LOG("avplayer: Init(%d frame buffers, auto start %u, own file reader %s) -> %p",
        *(const s32 *)(init + 0x68), init[0x6c], *(void *const *)(init + 0x30) ? "yes" : "no", h);
  return h;
}

static s32 h_sceAvPlayerPostInit(void *h, const void *data) {
  s32 rc = CALL_ORIG(s32(*)(void *, const void *), sceAvPlayerPostInit, h, data);
  LOG("avplayer: %p PostInit -> 0x%x", h, rc);
  return rc;
}

static s32 h_sceAvPlayerAddSource(void *h, const char *path) {
  s32 rc = CALL_ORIG(s32(*)(void *, const char *), sceAvPlayerAddSource, h, path);
  LOG("avplayer: %p AddSource(%s) -> 0x%x", h, path ? path : "(null)", rc);
  return rc;
}

static s32 h_sceAvPlayerStart(void *h) {
  s32 rc = CALL_ORIG(s32(*)(void *), sceAvPlayerStart, h);
  LOG("avplayer: %p Start -> 0x%x", h, rc);
  return rc;
}

static s32 h_sceAvPlayerStop(void *h) {
  s32 rc = CALL_ORIG(s32(*)(void *), sceAvPlayerStop, h);
  struct avp_watch *w = avp_find(h);
  LOG("avplayer: %p Stop -> 0x%x (%u video frames, %u empty polls)", h, rc, w ? w->frames : 0,
      w ? w->empty : 0);
  return rc;
}

static s32 h_sceAvPlayerClose(void *h) {
  struct avp_watch *w = avp_find(h);
  LOG("avplayer: %p Close (%u video frames, %u empty polls)", h, w ? w->frames : 0,
      w ? w->empty : 0);
  s32 rc = CALL_ORIG(s32(*)(void *), sceAvPlayerClose, h);
  if (w)
    w->handle = 0;
  return rc;
}

/* SceAvPlayerFrameInfoEx: data pointer, timestamp at +0x10, video details (width, height) +0x18 */
static u8 h_sceAvPlayerGetVideoDataEx(void *h, u8 *info) {
  u8 ok = CALL_ORIG(u8(*)(void *, u8 *), sceAvPlayerGetVideoDataEx, h, info);
  struct avp_watch *w = avp_find(h);
  if (!w)
    return ok;
  if (ok && w->frames++ == 0 && info)
    LOG("avplayer: %p first video frame %ux%u at %p (after %u empty polls)", h,
        *(u32 *)(info + 0x18), *(u32 *)(info + 0x1c), *(void **)info, w->empty);
  else if (!ok && ++w->empty % 600 == 0 && !w->frames)
    LOG("avplayer: %p no video frame yet (%u polls)", h, w->empty);
  return ok;
}

/* Generic pass-through with logging (integer/pointer arguments only). */
#define PASS(name, force_ok)                                                                     \
  static s64 h_##name(s64 a, s64 b, s64 c, s64 d, s64 e, s64 f) {                               \
    s64 rc = ((s64(*)(s64, s64, s64, s64, s64, s64))orig_##name)(a, b, c, d, e, f);              \
    static u32 n;                                                                                \
    LOG_FIRST(n, 8, #name "(0x%lx, 0x%lx, 0x%lx, 0x%lx) -> 0x%x", a, b, c, d, (u32)rc);         \
    return ((s32)rc < 0 && (force_ok)) ? 0 : rc;                                                 \
  }
PASS(sceAudioInOpen, 0)
PASS(sceAudioInHqOpen, 0)
PASS(sceVideoOutAddFlipEvent, 0)
PASS(sceSocialScreenInitialize, 1)
PASS(sceSocialScreenSetMode, 1)
PASS(sceSocialScreenInitializeSeparateModeParameter, 1)
PASS(sceSocialScreenConfigureSeparateMode, 1)
PASS(sceSocialScreenOpenSeparateMode, 0)
PASS(sceSocialScreenCloseSeparateMode, 1)

/* ---------------------------------------------------------------- scene files */
/* With shadows.txt, shadowdistance.txt or lod.txt the payload has copied the game's scene
 * parameter files (data/multi_platformer/spx) with those values changed, to where
 * the libraries are mounted (/astrobotvr2/spx), and keeps that mounted while the game runs. The
 * game reads its data through Fios2: its opening or looking for one of its own scene files opens
 * the copy, where there is one. A Fios open goes on after the call returns, so the path it is
 * given lasts: one of a ring of them, each kept until 32 more have been made. */
#define SPX_IN "multi_platformer/spx/"

static const char *scene_copy(const char *path) {
  static char ring[32][192];
  static u32 next;
  if (!astro_hdr.scenes || !path)
    return path;
  for (const char *p = path; *p; p++) {
    const char *a = p, *b = SPX_IN;
    while (*b && *a == *b)
      a++, b++;
    if (*b)
      continue;
    char *buf = ring[__atomic_fetch_add(&next, 1, __ATOMIC_RELAXED) % 32];
    agent_snprintf(buf, sizeof ring[0], "/astrobotvr2/spx/%s", a);
    u8 st[256]; /* the game's own where there's no copy */
    static u32 n, missing;
    if (sceKernelStat(buf, st) != 0) {
      LOG_FIRST(missing, 4, "scenes: no %s, the game's own", buf);
      return path;
    }
    LOG_FIRST(n, 6, "scenes: %s -> %s", path, buf);
    return buf;
  }
  return path;
}

/* SceFiosOp sceFiosFHOpenWithMode(attr, SceFiosFH *, path, const SceFiosOpenParams *, mode) */
static s32 h_sceFiosFHOpenWithMode(const void *attr, void *fh, const char *path, const void *open,
                                   s32 mode) {
  return CALL_ORIG(s32(*)(const void *, void *, const char *, const void *, s32),
                   sceFiosFHOpenWithMode, attr, fh, scene_copy(path), open, mode);
}

/* bool sceFiosFileExistsSync(attr, path) */
static u8 h_sceFiosFileExistsSync(const void *attr, const char *path) {
  return CALL_ORIG(u8(*)(const void *, const char *), sceFiosFileExistsSync, attr,
                   scene_copy(path));
}

/* ---------------------------------------------------------------- table */
#define H(name) {HNID_##name, (void *)h_##name, &orig_##name, 0},
struct agent_hook g_hooks[] = {
#include "hooks.inc"
    {0, 0, 0, 0},
};
#undef H

/* Called by the injector on a hijacked game thread right after the hooks go live. */
void agent_boot(void) {
  /* the headset's own eye distance, as measured in an earlier session (vr2.c), for the game's
   * eye offsets: the game asks for them once, before PS VR2 is up */
  extern struct agent_header astro_hdr;
  if (astro_hdr.ipd_um >= 50000 && astro_hdr.ipd_um <= 80000)
    g_vr.ipd = (float)astro_hdr.ipd_um * 1e-6f;
  LOG("agent: boot (user %d, eq %p, vo 0x%x, eye distance %f mm)", g_vr.user_id, g_vr.end_eq,
      g_vr.display_vo, g_vr.ipd * 1000.0f);
  agent_tick();
}
