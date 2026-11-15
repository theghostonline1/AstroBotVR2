/* AstroBotVR2 agent: freestanding code that runs inside the PS4 game process.
 * The payload (payload/main.c) maps it, applies its relative relocations,
 * resolves its imports by NID in the game's modules, points the game's GOT
 * slots for the hooked functions at it and saves the old values in the
 * hooks' "orig" pointers.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "nids_gen.h"

typedef int8_t s8;
typedef uint8_t u8;
typedef int16_t s16;
typedef uint16_t u16;
typedef int32_t s32;
typedef uint32_t u32;
typedef int64_t s64;
typedef uint64_t u64;

#define AGENT_MAGIC 0x32524f5254534100ull /* "\0ASTROR2": header has vr_state */
#define LOG_SIZE (256 * 1024)

struct agent_import {
  const char *module;
  const char *nid;
  void **slot;
};

struct agent_hook {
  const char *nid;
  void *hook;
  void **orig;
  u64 slot; /* game VA of the eboot GOT slot (filled by the injector, 0 = not imported) */
};

/* Shared with the injector, which polls it with kernel reads. */
struct agent_shared {
  volatile u64 log_wpos; /* bytes ever written; the ring holds the last LOG_SIZE */
  volatile u32 log_lock;
  volatile u32 boot_done;
  volatile u32 cmd;      /* written by the injector */
  volatile u32 cmd_seq;
  volatile u64 cmd_arg[4];
  volatile u32 cmd_ack;
  volatile u32 repatch;  /* set by the agent: GOT needs re-pointing (injector does it) */
  char log[LOG_SIZE];
};

/* Hmd2's reprojection shader as GCN code: built on the console by the injector (from the
 * console's own libSceHmd2) and written here before the agent is mapped. */
#define GCN_MAX_DWORDS 0x1400
struct agent_gcn {
  u32 magic, dwords, rsrc1_vgprs, rsrc1_sgprs;
  u32 code[GCN_MAX_DWORDS];
};

struct agent_header {
  u64 magic;
  struct agent_import *imports;
  u32 nimports;
  struct agent_hook *hooks;
  u32 nhooks;
  struct agent_shared *shared;
  void (*boot)(void); /* unused */
  void *vr_state;     /* struct vr_state; its first vr_persist bytes survive a hot swap */
  u32 vr_persist;
  void *unbound_stub; /* what CMD_STUB points unbound imports at */
  struct agent_gcn *gcn;
  u32 ipd_um; /* written by the injector: the eye distance saved by CMD_SAVE_IPD, 0 = none */
  u32 firmware; /* injector-selected profile, formerly padding; header size is unchanged */
  u64 game_base;  /* written by the injector: where the game's eboot is */
  u32 frame_pace; /* written by the injector: refreshes a frame is shown for (2, or 1 for 90 fps
                   * with the game's time step following its frames: framerate.txt) */
  u32 refresh_hz; /* written by the injector: the headset's refresh rate, 90 or 0 for 120 (and
                   * by vr2.c, 0 with frame_pace 2, where PS VR2 refuses its 90 Hz mode) */
  u32 scenes;     /* written by the injector: 1 = its copies of the scene files are in
                   * /astrobotvr2/spx (shadows.txt, lod.txt) */
  u32 pads; /* written by the injector: the DualSense's triggers (pads.c: triggers.txt,
             * triggerpad.txt), 32 = hand tracking off (hand.c: hands.txt), the headset's motor
             * (head.c: headbuzz.txt: 64 = off, bits 24..30 a test level), bit 31 = a notification
             * at each change of the scene size (hooks.c: notifysize.txt) */
};
extern struct agent_header astro_hdr;

struct size_align {
  u64 size, align;
};

#define CMD_QUIT 1
#define CMD_RESOLVE 2 /* injector: resolve every import slot that is still zero */
#define CMD_STUB 5    /* injector: unbound imports of modules cmd_arg[0..3] -> unbound_stub */
#define CMD_OVERRIDE 6 /* injector: module cmd_arg[0]'s import of NID (char *)cmd_arg[1] -> cmd_arg[2];
                        * the slots patched back in cmd_arg[3] */
#define CMD_STAGE 7 /* injector: make PS5 lib cmd_arg[0] (0-3) visible in the game's sandbox as
                     * /astrobotvr2/<name>; cmd_arg[1] = 1: done with it */
#define CMD_SAVE_IPD 8 /* injector: keep cmd_arg[0] (micrometres) for the next start */
#define CMD_NOTIFY 9 /* injector: show (char *)cmd_arg[0] as a PS5 notification */
#define CMD_MODEL 10 /* injector: libSceVrHand model cmd_arg[0] into cmd_arg[1] (cmd_arg[2] bytes);
                      * cmd_arg[3] = bytes read, -1 failed, -2 buffer too small */
#define CMD_CAMERA 11 /* injector: cmd_arg[0] = 1: let the game open the headset cameras (raise its
                       * credentials), 0: done, its own back; cmd_arg[0] = 0 or -1 failed */
#define CMD_FIND_MODULE 12 /* injector: the handle of the module named (char *)cmd_arg[0] back in
                            * cmd_arg[3] (~0: none) */
/* agent_request: the VR thread's bring-up only (cmd_arg[] set first, no lock); any thread once
 * hand tracking runs uses agent_call. */
int agent_request(u32 cmd);
int agent_call(u32 cmd, u64 a0, u64 a1, u64 a2, u64 a3, u32 wait_ms, u32 k, u64 *out);

/* Imports: one function pointer per entry of imports.def. */
#define IMP(ret, name, args) extern ret(*name) args;
#include "imports.inc"
#undef IMP

void agent_log(const char *fmt, ...);
int agent_vsnprintf(char *out, size_t n, const char *fmt, __builtin_va_list ap);
int agent_snprintf(char *out, size_t n, const char *fmt, ...); /* returns what it wrote */
void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);

extern struct agent_shared g_shared;
extern struct agent_gcn g_gcn;

#define LOG(...) agent_log(__VA_ARGS__)
