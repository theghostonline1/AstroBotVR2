/* The DualSense's triggers: adaptive triggers, and the touchpad on them.
 *  - The triggers work the touchpad (triggerpad.txt 0: not), as AstroQuest gives the touchpad to
 *    the Sense controllers: the right trigger pulled presses it, for the water cannon and the
 *    machine gun; the left trigger pulled is a finger pulled back on it, for the catapult at the
 *    end of a level, fired when the trigger is let go quickly; and R1 swipes forward (vr.c), for
 *    the hook, the throwing stars and the chests. Its own touchpad goes on working (a finger on
 *    it has it).
 *  - Adaptive triggers (triggers.txt 0: none): working the touchpad, the left trigger stiffens as
 *    it is pulled back (the catapult), the right one pushes back where it starts to fire, and
 *    shakes there with the game's rumble while it fires; otherwise a light resistance on both.
 * The game's rumble itself stays the system's own rendering on the DualSense.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "vr2.h"

/* astro_hdr.pads (the injector's pad_options) */
#define PADS_NO_TRIGGERS 8u
#define PADS_TRIGGER_PAD 16u

/* a pad sample (ScePadData, 0x78 bytes): buttons at +0x00, sticks +0x04, triggers +0x08 (L2) and
 * +0x09 (R2), the touch count at +0x34 and its first touch from +0x3c */
#define PAD_SAMPLE 0x78
#define B_TOUCHPAD 0x100000u

/* The right trigger presses the touchpad from here (a third of its travel), where its resistance
 * starts. */
#define FIRE_AT 0x55

enum { LEFT, RIGHT }; /* the triggers: L2, R2 */

static u64 now_us(void) { return sceKernelGetProcessTime(); }

/* The left trigger pulled is a finger pulled back on the touchpad (the catapult): it lands at a
 * fifth of the pad's depth from its far edge, stays a moment so that the game sees where it
 * landed, then comes back with the trigger (as far as 85% at the end of its travel). Let go
 * quickly (PULL_QUICK of its travel within PULL_QUICK_US), it lifts where it was pulled to, as a
 * finger letting the catapult fly does; eased back slowly, it follows the trigger back and lifts
 * where it landed (the catapult let down, not fired). After a quick one it lands again only once
 * the trigger is let go. In the pad's 1920x942. */
#define PULL_AT 0x30
#define PULL_FROM 0.20f
#define PULL_REACH 0.65f
#define PULL_DWELL 60000
#define PULL_QUICK 0x50      /* of the trigger's 255 ... */
#define PULL_QUICK_US 80000  /* ... within this: let go quickly */
static struct {
  u32 on, n, spent, fire;
  u64 landed;
  struct {
    u64 t;
    u32 v;
  } h[16]; /* the trigger, its last readings */
  u32 nh;
  u8 id;
} g_pull = {.id = 0x40};

static void pull_touch(u8 *d, u64 t) {
  u32 v = d[8];
  /* the most it read within PULL_QUICK_US */
  u32 j = g_pull.nh++ % 16, recent = v;
  g_pull.h[j].t = t, g_pull.h[j].v = v;
  for (u32 k = 0; k < 16 && k < g_pull.nh; k++)
    if (t - g_pull.h[k].t <= PULL_QUICK_US && g_pull.h[k].v > recent)
      recent = g_pull.h[k].v;
  if (v < PULL_AT)
    g_pull.spent = 0;
  int quick = g_pull.on && !g_pull.fire && t - g_pull.landed >= PULL_DWELL &&
              recent >= v + PULL_QUICK && recent > PULL_AT;
  if (quick) /* this sample where it was pulled to, then lifted */
    g_pull.fire = recent;
  else if (g_pull.fire || v < PULL_AT || d[0x34] || g_pull.spent) { /* or a real finger has it */
    if (g_pull.on && g_pull.n++ < 12)
      LOG("pad: L2 off the touchpad (%u ms, %s)", (u32)((t - g_pull.landed) / 1000),
          g_pull.fire ? "let go quickly: fired" : "eased back");
    if (g_pull.fire)
      g_pull.spent = 1;
    g_pull.on = 0, g_pull.fire = 0;
    return;
  }
  if (!g_pull.on) {
    g_pull.on = 1, g_pull.landed = t;
    g_pull.id = (u8)(0x40 | ((g_pull.id + 1) & 0x3f));
  }
  u32 at = g_pull.fire ? g_pull.fire : v;
  float k = t - g_pull.landed < PULL_DWELL ? 0.0f : (float)(at - PULL_AT) / (float)(255 - PULL_AT);
  d[0x34] = 1;
  *(u16 *)(d + 0x3c) = 960;
  *(u16 *)(d + 0x3e) = (u16)((PULL_FROM + PULL_REACH * k) * 941.0f);
  d[0x40] = g_pull.id;
}

/* The triggers on the touchpad: the right one pulled past FIRE_AT presses it, the left one pulls
 * a finger back on it. They still reach the game as L2 and R2. */
static void trigger_pad(u8 *d, u64 t) {
  if (d[9] >= FIRE_AT)
    *(u32 *)d |= B_TOUCHPAD;
  pull_touch(d, t);
}

/* ---------------------------------------------------------------- the game's rumble */
static volatile u8 g_rumble[2]; /* its large and small motors, for the right trigger's shake */

int pads_vibration(s32 handle, const u8 *p) {
  u8 large = p ? p[0] : 0, small = p ? p[1] : 0;
  (void)handle;
  g_rumble[0] = large, g_rumble[1] = small;
  return 0; /* the DualSense's own, as the game sends it */
}

/* ---------------------------------------------------------------- adaptive triggers */
/* ScePadTriggerEffectCommand (0x38 bytes): the mode at +0, its parameters from +8 */
enum {
  TE_OFF,
  TE_FEEDBACK,
  TE_WEAPON,
  TE_VIBRATION,
  TE_MULTI_FEEDBACK,
  TE_SLOPE,
  TE_MULTI_VIBRATION
};
struct te_cmd {
  u32 mode, pad;
  u8 p[0x30];
};

static void te_set(struct te_cmd *c, u32 mode, u8 a, u8 b, u8 x, u8 y) {
  memset(c, 0, sizeof *c);
  c->mode = mode;
  c->p[0] = a, c->p[1] = b, c->p[2] = x, c->p[3] = y;
}

/* The triggers that work the touchpad: the left stiffens along its travel; the right pushes back
 * from a third of its travel (FIRE_AT) and, while it is pulled past that and the game rumbles,
 * shakes as hard. [LEFT] is L2, [RIGHT] R2. */
static void gadget_effects(const u8 *d, struct te_cmd want[2]) {
  te_set(&want[LEFT], TE_SLOPE, 1, 9, 1, 6);
  u32 r = g_rumble[0] > g_rumble[1] ? g_rumble[0] : g_rumble[1];
  if (d[9] >= FIRE_AT && r)
    te_set(&want[RIGHT], TE_VIBRATION, 3, (u8)(1 + r * 7 / 255), 40, 0);
  else
    te_set(&want[RIGHT], TE_FEEDBACK, 3, 3, 0, 0);
}

/* The DualSense (scePadSetTriggerEffect: a mask of the triggers it sets, L2's command at +0x08 and
 * R2's at +0x40): the gadgets' effects with triggerpad.txt, else a light resistance from a fifth
 * of the way on both. Each trigger is set when its effect changes (at most every 50 ms) and again
 * whenever the controller comes back; refused, once more in 5 s. */
static void dualsense_triggers(s32 handle, const u8 *d, int connected, u64 now) {
  static struct te_cmd sent[2];
  static u32 have[2], logged;
  static u64 next;
  if (!connected) {
    have[0] = have[1] = 0;
    return;
  }
  if (now < next || !scePadSetTriggerEffect)
    return;
  struct te_cmd want[2];
  if (astro_hdr.pads & PADS_TRIGGER_PAD)
    gadget_effects(d, want);
  else
    te_set(&want[LEFT], TE_FEEDBACK, 2, 2, 0, 0), te_set(&want[RIGHT], TE_FEEDBACK, 2, 2, 0, 0);
  u8 param[0x78] __attribute__((aligned(8)));
  memset(param, 0, sizeof param);
  for (int i = 0; i < 2; i++)
    if (!have[i] || memcmp(&want[i], &sent[i], sizeof want[i])) {
      param[0] |= (u8)(1 << i);
      memcpy(param + (i ? 0x40 : 0x08), &want[i], sizeof want[i]);
    }
  if (!param[0])
    return;
  int rc = scePadSetTriggerEffect(handle, param);
  next = now + (rc == 0 ? 50000 : 5000000);
  for (int i = 0; i < 2; i++)
    if (param[0] & (1 << i)) {
      have[i] = rc == 0;
      sent[i] = want[i];
    }
  if (logged < 16 || (rc != 0 && logged < 40)) {
    logged++;
    LOG("pads: DualSense 0x%x trigger effects (mask %u) L2 %u (%u %u %u %u), R2 %u (%u %u %u %u) "
        "-> 0x%x",
        handle, param[0], want[LEFT].mode, want[LEFT].p[0], want[LEFT].p[1], want[LEFT].p[2],
        want[LEFT].p[3], want[RIGHT].mode, want[RIGHT].p[0], want[RIGHT].p[1], want[RIGHT].p[2],
        want[RIGHT].p[3], rc);
  }
}

/* ---------------------------------------------------------------- start and the game's reads */
void pads_start(void) {
  LOG("pads: adaptive triggers %s (triggers.txt), the DualSense's triggers %s (triggerpad.txt)",
      astro_hdr.pads & PADS_NO_TRIGGERS ? "off" : "on",
      astro_hdr.pads & PADS_TRIGGER_PAD ? "on the touchpad" : "as they are");
}

/* Every read of the game's controller (hooks.c), before vr.c sees the samples: the triggers work
 * the touchpad with triggerpad.txt, and are set their effects. Returns the samples it gets. */
s32 pads_read(s32 handle, u8 *data, s32 num, s32 n) {
  (void)num;
  u64 now = now_us();
  if (data && (astro_hdr.pads & PADS_TRIGGER_PAD))
    for (s32 i = 0; i < n; i++)
      trigger_pad(data + (u64)i * PAD_SAMPLE, now);
  if (!(astro_hdr.pads & PADS_NO_TRIGGERS) && data && n > 0)
    dualsense_triggers(handle, data + (u64)(n - 1) * PAD_SAMPLE,
                       data[(u64)(n - 1) * PAD_SAMPLE + 0x4c], now);
  return n;
}
