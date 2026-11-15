/* PS VR2 inside the PS4 game: shared by vr2.c (output and tracking), gen1.c (running the PS5
 * GPU work in a PS4-mode GPU context) and ps5compat.c (making the PS5 libraries work in a PS4
 * process).
 * SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "vr.h"

/* the four libraries, in load order */
enum { LIB_AGCDRIVER, LIB_AGC, LIB_HMD2, LIB_VRTRACKER2, NLIBS };

/* helpers (vr2.c) */
int vr2_override(int handle, const char *nid, void *fn); /* 0: a slot patched */
int vr2_find_module(const char *name);
u64 vr2_module_base(int handle);
void *vr2_dalloc(size_t size, size_t align);
void *vr2_dalloc_type(size_t size, size_t align, int type);
/* The reserve: PS VR2's buffers in the extra segment of the game's direct-memory container, beyond
 * the size the game is told (vr2.c). spare_lo..spare_hi: the rest of the segment, for blocks the
 * game is refused in its own range (hooks.c). */
struct vr2_reserve {
  u8 *va;
  s64 phys;
  u64 size, used;
  s64 spare_lo, spare_hi;
};
extern struct vr2_reserve g_reserve;
void vr2_reserve_init(void);
void *vr2_ralloc(size_t size, size_t align); /* a piece of the reserve, cleared; 0: none */
void *vr2_dalloc_pref(size_t size, size_t align, const char *what); /* the reserve first */

/* gen1.c */
void gen1_install(const int handles[NLIBS]);
int gen1_upload_shader(void);
void gen1_note_game_tsharp(const u32 *t);
int gen1_queue_ready(void);
u32 gen1_refreshes(void);
u64 gen1_last_flip(void); /* when Hmd2 last flipped the headset (us) */
u32 gen1_last_built(u32 *frame); /* Hmd2's builds so far, and the frame the newest took */
#ifndef RELEASE
u64 gen1_last_built_at(void); /* when the newest was built (us), for the `hv:` trace */
#endif
/* hooks.c: the hand-off (vr2.c) passed a frame too late for its refresh; the next honoured
 * frame timer arm aims a refresh later, and counts the releases */
extern volatile u32 g_late_pass, g_release_n;
int gen1_submit_acb(const u32 *cb, u32 ndw);
extern volatile u32 g_display_pitch; /* set by ps5compat.c for the linear headset buffers */

/* ps5compat.c */
void ps5compat_install(const int handles[NLIBS]);
void ps5compat_mark_thread(void);
void ps5compat_allow_vr_layout(void);
void ps5compat_install_hand(int handle);

/* hooks.c, at 120 fps */
void hooks_wake(void);         /* the vblank thread woken: Hmd2 flipped */
void hooks_flip(u32 flip_arg); /* Hmd2 flipped, showing this frame of vr2.c's */
void vr2_frame_ready(void);    /* vr2.c: the game handed a frame over */

/* hand.c: PS VR2 hand tracking (libSceVrHand) */
void hand_start(void); /* hand_palm() is in vr.h */

/* filter.c: the eye pictures' filter (sharpen.txt, fxaa.txt) and the settings the injector
 * writes; aniso.c: anisotropic filtering of the game's textures (aniso.txt) */
struct filter_cfg {
  float sharp, fxaa; /* 0 off ... 1 */
  u32 aniso;         /* MAX_ANISO_RATIO: 0 off, 1 2x, 2 4x, 3 8x, 4 16x */
  u32 fxaa_q;        /* 1: FXAA's PC quality form (fxaa.txt 2) */
  u64 aniso_back;    /* where aniso_entry goes on in the game's code */
};
extern struct filter_cfg g_filter_cfg;
void filter_frame(const struct vr_frame *f, u32 vw, u32 vh);
void aniso_report(u64 now);

/* mirror.c: the headset picture on the TV */
void mirror_start(void);
void mirror_note_port(s32 port, const void *attr);

/* hooks.c: the game's own VideoOut buffer registration (PS4 attribute) */
void hooks_log_audio(void);
void hooks_video_queues(void);
s32 hooks_register_buffers(s32 port, s32 start, void *const *addrs, s32 n, const void *attr);

/* head.c: the player's head in the game, and the headset's motor (headbuzz.txt) */
int vr2_hmd_handle(void); /* vr2.c: Hmd2's handle, -1 before the headset is open */
void head_start(void);    /* once the headset is up: the option, the VrPlayer watch */
void head_ready(void);    /* the headset ready: what the motor has */
void head_worn(void);     /* the headset put on: a test buzz if asked (headbuzz.txt) */
void head_tick(u64 now);  /* every read of the game's controller (pads.c) */
void head_off(void);      /* the motor off: the headset taken off, the agent quitting */
void head_watchdog(u64 now);     /* the motor's timed ends and 2 s cap (pads.c) */
void head_watchdog_try(u64 now); /* the same from vr2.c's loop, never waiting for the lock */
void head_buzz(u32 level, u32 ms); /* the motor at level (0..25) for ms (0: until changed) */
void head_motion(const float w[3]); /* hooks.c: the head's angular velocity, each tracker read */
