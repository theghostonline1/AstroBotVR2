/* The DualSense's triggers: adaptive triggers, and the touchpad on them.
 *  - The triggers work the touchpad (triggerpad.txt 0: not), as AstroQuest gives the touchpad to
 *    the Sense controllers: the right trigger pulled presses it, for the water cannon and the
 *    machine gun; the left trigger pulled follows the gadget in hand (read from the game, below):
 *    with the catapult at the end of a level it is a finger pulled back on the pad, fired when
 *    the trigger is let go quickly; with the hook rope or the throwing stars it is a swipe
 *    forward (vr.c), the one R1 does too, for the chests as well. Its own touchpad goes on
 *    working (a finger on it has it).
 *  - Adaptive triggers (triggers.txt 0: none): working the touchpad, they follow the gadget in
 *    hand (gadget_effects): the left trigger stiffens as it is pulled back with the catapult; the
 *    right one pushes back where it starts to fire with the water cannon, the machine gun and the
 *    hoover, and shakes there with the game's rumble while it fires; a bazooka's shot has a hard
 *    stop; the hook and the throwing stars resist lightly on the left, the light on the right;
 *    both are free with no gadget. Where the gadget can't be known (the hook not in: the payload
 *    sent after the game started, or not the stock build), the fixed effects of 1.1.9: the
 *    catapult's on the left, the water cannon's on the right. Without the touchpad on them, a
 *    light resistance on both.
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

/* ---------------------------------------------------------------- the gadget in hand
 * The game keeps the player's controller object with its gadget object at +0x180 and three
 * types: the one in hand at +0x188, the one being switched to at +0x18c (-1 at rest), the last
 * at +0x190. The factory at 0x5a0490 makes one of nine, named by the source files and resources
 * their classes' methods refer to (MupGadget*.cpp): 0 none (an empty 0x20-byte gadget), 1 hook
 * rope, 2 water gun, 3 shuriken, 4 torch light (the spotlight/laser), 5 hoover, 6 bazooka,
 * 7 machine gun, 8 slingshot. Nothing global points at the controller: it reaches the function
 * that remakes the gadget (0x5a3770) in rsi, through a command object, with the new type in
 * +0x18c; every change of gadget goes through it. The injector puts a jump to gadget_entry over
 * that function's first 16 bytes (push rbp; mov rbp,rsp; push rbx; push rax; mov rbx,rsi;
 * mov rdi,[rbx+0x180]); gadget_entry keeps the new type (on the game's thread, so the pad thread
 * never reads the game's heap), does those, and goes on in the game at g_gadget_back. rax is
 * free there: the function's first use of it is a load. Each change is logged at the next pad
 * read (gadget_now), and the triggers' effects follow it (gadget_effects). */
#define SYM_(p, x) #p #x
#define SYM2(p, x) SYM_(p, x)
#define SYM(x) SYM2(__USER_LABEL_PREFIX__, x)
__attribute__((used)) volatile u32 g_gadget_type = 0xffffffffu; /* the type set last, by the game */
__attribute__((used)) volatile u64 g_gadget_back;               /* the injector: 0x5a3770 + 16 */
/* 1 from the injector once its jump is in (patch_gadget, which checks the stock bytes): without
 * it (sent late, or not the stock bytes) the gadget is never known and the triggers keep the
 * fixed effects of the touchpad mode (gadget_effects) */
__attribute__((used)) volatile u32 g_gadget_hooked;
/* the player's controller, kept on the game's thread for the hook rope's entry (trig_rope_entry) */
__attribute__((used)) volatile u64 g_gadget_ctl;
__attribute__((naked, used)) void gadget_entry(void) {
  __asm__ volatile("pushq %rbp\n"
                   "movq %rsp, %rbp\n"
                   "pushq %rbx\n"
                   "pushq %rax\n"
                   "movq %rsi, " SYM(g_gadget_ctl) "(%rip)\n"
                   "movl 0x18c(%rsi), %eax\n"
                   "movl %eax, " SYM(g_gadget_type) "(%rip)\n"
                   "movq %rsi, %rbx\n"
                   "movq 0x180(%rbx), %rdi\n"
                   "jmpq *" SYM(g_gadget_back) "(%rip)\n");
}
#define GADGET_TYPES 9
#define GADGET_NONE 0xffu
enum { G_NONE, G_HOOK, G_WATER, G_SHURIKEN, G_LIGHT, G_HOOVER, G_BAZOOKA, G_MACHINEGUN, G_CATAPULT };
static const char *const g_gadget_names[GADGET_TYPES] = {
    "none",   "hook rope", "water cannon", "throwing stars", "light",
    "hoover", "bazooka",   "machine gun",  "catapult"};
static u32 g_gadget = GADGET_NONE;
static u32 g_rope_on; /* the hook rope attached (its state 3; trig_events) */
static u32 g_swipe_armed; /* the left trigger seen let go since the hook or the stars came in hand */
static const char *gadget_name(u32 v) {
  return v < GADGET_TYPES ? g_gadget_names[v] : v == GADGET_NONE ? "none known" : "unknown";
}
/* the gadget's type now (0..8) into g_gadget, GADGET_NONE while none is known; logged as it
 * changes */
static void gadget_now(u64 now) {
  u32 t = g_gadget_type, v = t < GADGET_TYPES ? t : GADGET_NONE;
  if (v != g_gadget) {
    static u32 n;
    if (n++ < 60)
      LOG("pad: gadget %s (type %d; was %s) at %lu.%03lu s", gadget_name(v), (s32)t,
          gadget_name(g_gadget), now / 1000000, now / 1000 % 1000);
    g_gadget = v;
    g_swipe_armed = 0;
  }
}

/* The left trigger with the hook rope or the throwing stars in hand: pulled past FIRE_AT, one
 * swipe forward on the touchpad (vr.c's, the one R1 makes; a pull back fired the hook only some
 * of the time), the next once it is back under PULL_AT; let go first if it was held as the gadget
 * came in hand. */
static void swipe_pull(u8 *d) {
  static u32 n;
  u32 v = d[8];
  if (v < PULL_AT) {
    g_swipe_armed = 1;
  } else if (v >= FIRE_AT && g_swipe_armed && vr_swipe()) {
    g_swipe_armed = 0;
    if (n++ < 12)
      LOG("pad: L2 pulled with the %s: a swipe forward", gadget_name(g_gadget));
  }
  if (g_pull.on) { /* a pull back under way when the gadget changed: lifted */
    if (g_pull.n++ < 12)
      LOG("pad: L2 off the touchpad (the gadget changed)");
    g_pull.on = g_pull.fire = 0;
  }
}

/* The triggers on the touchpad: the right one pulled past FIRE_AT presses it, the left one pulls
 * a finger back on it (the catapult) or swipes forward (the hook rope, the throwing stars), by
 * the gadget in hand. They still reach the game as L2 and R2. */
static void trigger_pad(u8 *d, u64 t) {
  if (d[9] >= FIRE_AT)
    *(u32 *)d |= B_TOUCHPAD;
  if (g_gadget == G_HOOK || g_gadget == G_SHURIKEN)
    swipe_pull(d);
  else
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
void pads_rumble(u8 out[2]) { out[0] = g_rumble[0], out[1] = g_rumble[1]; }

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

/* The triggers that work the touchpad, following the gadget in hand (the game's own type, read
 * at its gadget-remaking function; GADGET_NONE until the game has set one). [LEFT] is L2,
 * [RIGHT] R2.
 *  - the catapult (the end of a level): the left trigger stiffens along its travel, like the
 *    band; the right is free.
 *  - the water cannon, the machine gun, the hoover: the right trigger pushes back from a third
 *    of its travel (FIRE_AT, where it presses the touchpad) and, pulled past that while the game
 *    rumbles, shakes with it (1 to 5 of the trigger's 8: 8 at full rumble was too strong, then
 *    6); the left is free.
 *  - the bazooka: the right trigger's shot has a hard stop past FIRE_AT; the left is free.
 *  - the hook rope, the throwing stars (fired by the left trigger's swipe): a light resistance
 *    on the left; the right free. The light (a press held): the same on the right.
 *  - no gadget, or none known yet (the game has not set one): both free.
 *  - the hook not in (a late injection, a build that is not the stock one: the gadget is never
 *    known): the fixed effects of 1.1.9's touchpad mode, the catapult's on the left and the
 *    water cannon's on the right, whatever is in hand. */
static void gadget_effects(u32 gadget, const u8 *d, struct te_cmd want[2]) {
  u32 r = g_rumble[0] > g_rumble[1] ? g_rumble[0] : g_rumble[1];
  te_set(&want[LEFT], TE_OFF, 0, 0, 0, 0);
  te_set(&want[RIGHT], TE_OFF, 0, 0, 0, 0);
  int unknown = !g_gadget_hooked; /* no hook: both the catapult's and the water cannon's, as before */
  if (unknown || gadget == G_CATAPULT)
    te_set(&want[LEFT], TE_SLOPE, 1, 9, 1, 6);
  if (unknown || gadget == G_WATER || gadget == G_MACHINEGUN || gadget == G_HOOVER) {
    if (d[9] >= FIRE_AT && r)
      te_set(&want[RIGHT], TE_VIBRATION, 3, (u8)(1 + r * 4 / 255), 40, 0); /* 1..5 of 8 */
    else
      te_set(&want[RIGHT], TE_FEEDBACK, 3, 3, 0, 0);
  }
  if (unknown)
    return;
  switch (gadget) {
  case G_CATAPULT:
  case G_WATER:
  case G_MACHINEGUN:
  case G_HOOVER:
    break;
  case G_BAZOOKA:
    te_set(&want[RIGHT], TE_WEAPON, 2, 3, 6, 0); /* the break where the press fires (FIRE_AT) */
    break;
  case G_HOOK:
    if (g_rope_on) { /* attached: the rope's tension */
      te_set(&want[LEFT], TE_FEEDBACK, 1, 6, 0, 0);
      break;
    }
    /* fall through: shot like a star */
  case G_SHURIKEN: /* a click where the pull throws (FIRE_AT, a third of the way) */
    te_set(&want[LEFT], TE_WEAPON, 2, 3, 5, 0);
    break;
  case G_LIGHT:
    te_set(&want[RIGHT], TE_FEEDBACK, 2, 2, 0, 0);
    break;
  case G_NONE:
  default: /* none, or not set yet (the game sets one as it starts); the factory makes no gadget
             for a type past 8, so -1 passed to it means none too */
    break;
  }
}

/* ---------------------------------------------------------------- the gadgets' moments
 * Where the game acts with the gadget in hand (found in its code: the gadget classes' methods),
 * the injector puts a jump to an entry here (each site's displaced instructions whole and no
 * branch target, redone by the entry); each entry counts on the game's thread, and the pad thread
 * turns the counts into a short trigger effect (trig_events), so the pad thread never reads the
 * game's heap:
 *  - a throwing star thrown (0x5de248, after the only switch of the stars to their throw state)
 *  - the slingshot let go (0x4375bf and 0x43718b, where its shot flag is set: the normal release
 *    and the lock-and-release one)
 *  - a bazooka missile fired (0x42e803, after its barrel's fire, 0x42ea80)
 *  - the hook rope's state (0x67d2a0, its set-state: 3 attached, 4 or 5 coming back, 0 stowed) */
__attribute__((used)) volatile u32 g_trig_star_seq, g_trig_sling_seq, g_trig_missile_seq;
__attribute__((used)) volatile u32 g_trig_rope_seq, g_trig_rope_state;
__attribute__((used)) volatile u64 g_trig_star_back, g_trig_sling1_back, g_trig_sling2_back,
    g_trig_missile_back, g_trig_rope_back;
__attribute__((naked, used)) void trig_star_entry(void) {
  __asm__ volatile("incl " SYM(g_trig_star_seq) "(%rip)\n"
                   "leaq 0x1750(%r14), %rax\n addq $0x16a0, %r14\n"
                   "jmpq *" SYM(g_trig_star_back) "(%rip)\n");
}
__attribute__((naked, used)) void trig_sling1_entry(void) {
  __asm__ volatile("incl " SYM(g_trig_sling_seq) "(%rip)\n"
                   "movb $1, 0xcc(%r15)\n movl $0, 0xd4(%r15)\n"
                   "jmpq *" SYM(g_trig_sling1_back) "(%rip)\n");
}
__attribute__((naked, used)) void trig_sling2_entry(void) {
  __asm__ volatile("incl " SYM(g_trig_sling_seq) "(%rip)\n"
                   "movb $1, 0xcc(%r15)\n movl $0, 0xd4(%r15)\n"
                   "jmpq *" SYM(g_trig_sling2_back) "(%rip)\n");
}
__attribute__((naked, used)) void trig_missile_entry(void) {
  __asm__ volatile("incl " SYM(g_trig_missile_seq) "(%rip)\n"
                   "movq 0x38(%rbx), %rcx\n movslq 0x4c(%rbx), %rax\n xorl %edx, %edx\n"
                   "subq 0x30(%rbx), %rcx\n"
                   "jmpq *" SYM(g_trig_missile_back) "(%rip)\n");
}
/* the set-state's own start redone (push rbp; mov rbp,rsp; push r15, r14, rbx, rax; mov
 * r14,rdi; mov r15d,esi); rax is free at a function's entry. Kept only for the player's own rope
 * (the gadget in the controller's hand at +0x180, its rope at +0x28; compared, not followed):
 * other ropes may share the function. */
__attribute__((naked, used)) void trig_rope_entry(void) {
  __asm__ volatile("movq " SYM(g_gadget_ctl) "(%rip), %rax\n"
                   "testq %rax, %rax\n jz 1f\n"
                   "movq 0x180(%rax), %rax\n"
                   "testq %rax, %rax\n jz 1f\n"
                   "cmpq %rdi, 0x28(%rax)\n jne 1f\n"
                   "movl %esi, " SYM(g_trig_rope_state) "(%rip)\n"
                   "incl " SYM(g_trig_rope_seq) "(%rip)\n"
                   "1: pushq %rbp\n movq %rsp, %rbp\n pushq %r15\n pushq %r14\n pushq %rbx\n"
                   "pushq %rax\n movq %rdi, %r14\n movl %esi, %r15d\n"
                   "jmpq *" SYM(g_trig_rope_back) "(%rip)\n");
}

/* A moment's effect on one trigger, over what the gadget gives it until `until` */
static struct {
  struct te_cmd c;
  u64 until;
} g_kick[2];
static volatile u32 g_kick_new; /* a kick to send now, not at the next 50 ms */

static void kick(int side, u32 mode, u8 a, u8 b, u8 x, u32 ms, u64 now) {
  te_set(&g_kick[side].c, mode, a, b, x, 0);
  g_kick[side].until = now + (u64)ms * 1000;
  g_kick_new = 1;
}

/* the gadgets' moments counted since the last pad read, as trigger effects */
static void trig_events(u64 now) {
  static u32 star, sling, missile, rope, lines;
  u32 s = g_trig_star_seq, l = g_trig_sling_seq, m = g_trig_missile_seq, r = g_trig_rope_seq;
  if (s != star) {
    star = s; /* the star leaves the hand: a flick */
    kick(LEFT, TE_VIBRATION, 2, 6, 60, 80, now);
    if (lines++ < 60)
      LOG("pad: a star thrown at %lu.%03lu s", now / 1000000, now / 1000 % 1000);
  }
  if (l != sling) {
    sling = l; /* the band let go: a snap */
    kick(LEFT, TE_VIBRATION, 1, 8, 40, 100, now);
    if (lines++ < 60)
      LOG("pad: the slingshot let go at %lu.%03lu s", now / 1000000, now / 1000 % 1000);
  }
  if (m != missile) {
    missile = m; /* the kick of a missile */
    kick(RIGHT, TE_VIBRATION, 1, 8, 30, 80, now);
    if (lines++ < 60)
      LOG("pad: a missile fired at %lu.%03lu s", now / 1000000, now / 1000 % 1000);
  }
  if (r != rope) {
    rope = r;
    u32 st = g_trig_rope_state, on = st == 3;
    if (g_rope_on && !on) /* let go: the tension gives */
      kick(LEFT, TE_VIBRATION, 1, 5, 50, 60, now);
    if (on != g_rope_on && lines++ < 60)
      LOG("pad: the hook rope %s at %lu.%03lu s", on ? "attached" : "let go", now / 1000000,
          now / 1000 % 1000);
    g_rope_on = on;
  }
  if (g_gadget != G_HOOK)
    g_rope_on = 0;
}

/* The DualSense (scePadSetTriggerEffect: a mask of the triggers it sets, L2's command at +0x08 and
 * R2's at +0x40): the gadgets' effects with triggerpad.txt, else a light resistance from a fifth
 * of the way on both. Each trigger is set when its effect changes (at most every 50 ms) and again
 * whenever the controller comes back; refused, once more in 5 s. */
static void dualsense_triggers(s32 handle, const u8 *d, int connected, u64 now) {
  static struct te_cmd sent[2];
  static u32 have[2], logged;
  static u64 next;
  if (astro_hdr.pads & PADS_TRIGGER_PAD)
    trig_events(now); /* while it is away too: no stale kick when it comes back */
  if (!connected) {
    have[0] = have[1] = 0;
    return;
  }
  if ((now < next && !g_kick_new) || !scePadSetTriggerEffect)
    return;
  g_kick_new = 0;
  struct te_cmd want[2];
  if (astro_hdr.pads & PADS_TRIGGER_PAD) {
    gadget_effects(g_gadget, d, want);
    for (int i = 0; i < 2; i++)
      if (now < g_kick[i].until)
        want[i] = g_kick[i].c;
  } else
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
  head_start();
}

/* Every read of the game's controller (hooks.c), before vr.c sees the samples: the triggers work
 * the touchpad with triggerpad.txt, and are set their effects. Returns the samples it gets. */
s32 pads_read(s32 handle, u8 *data, s32 num, s32 n) {
  (void)num;
  u64 now = now_us();
  gadget_now(now);
  head_tick(now);
  if (data && (astro_hdr.pads & PADS_TRIGGER_PAD))
    for (s32 i = 0; i < n; i++)
      trigger_pad(data + (u64)i * PAD_SAMPLE, now);
  if (!(astro_hdr.pads & PADS_NO_TRIGGERS) && data && n > 0)
    dualsense_triggers(handle, data + (u64)(n - 1) * PAD_SAMPLE,
                       data[(u64)(n - 1) * PAD_SAMPLE + 0x4c], now);
  return n;
}

#ifndef RELEASE
/* ---------------------------------------------------------------- test mode (test.txt)
 * The console tested without a player (tools/testrun.sh). Recording: the controller goes to the
 * log as `pad:` lines (ms of the game's process time, buttons, left and right stick, L2, R2;
 * one at most every 4 ms, when something changed).
 * Replaying: the same lines from pad.txt, read into g_pad_script by the injector, overwrite
 * every sample the game reads, and a sample is made up when no controller answers. */
u32 g_test;
struct pad_step {
  u32 t_ms, buttons;
  u8 lx, ly, rx, ry, l2, r2, pad[2];
};
struct pad_step g_pad_script[16384];
u32 g_pad_script_n;

static void test_record(const u8 *d, u64 now) {
  static struct pad_step last = {0, 0, 0x80, 0x80, 0x80, 0x80, 0, 0, {0}};
  static u64 next;
  /* every changed sample at full resolution (the sixteenths and the 16 ms gate had a replay
   * drift off the recorded path within a minute: pad lines are cheap) */
  struct pad_step s = {(u32)(now / 1000), *(const u32 *)d, d[4], d[5], d[6], d[7], d[8], d[9], {0}};
  if (s.buttons == last.buttons && s.lx == last.lx && s.ly == last.ly && s.rx == last.rx &&
      s.ry == last.ry && s.l2 == last.l2 && s.r2 == last.r2)
    return;
  if (now < next)
    return; /* within 4 ms of the last line: still different at the next read, logged then */
  last = s;
  next = now + 4000;
  LOG("pad: %u %08x %02x %02x %02x %02x %02x %02x", s.t_ms, s.buttons, s.lx, s.ly, s.rx, s.ry,
      s.l2, s.r2);
}

static void test_replay(u8 *d, u64 now) {
  static u32 i;
  u32 t = (u32)(now / 1000);
  while (i < g_pad_script_n && g_pad_script[i].t_ms <= t) {
    i++;
    LOG("pad: step %u of %u at %u ms", i, g_pad_script_n, t);
  }
  struct pad_step s = {0, 0, 0x80, 0x80, 0x80, 0x80, 0, 0, {0}}; /* before the script: still */
  if (i)
    s = g_pad_script[i - 1];
  *(u32 *)d = s.buttons;
  d[4] = s.lx, d[5] = s.ly, d[6] = s.rx, d[7] = s.ry, d[8] = s.l2, d[9] = s.r2;
}

/* Every read of the game's controller (hooks.c), before pads_read: recorded, or replaced by the
 * script. Returns the samples there are. */
s32 pads_test_read(s32 handle, u8 *data, s32 num, s32 n) {
  (void)handle;
  if (!data || !(g_test & (TEST_RECORD | TEST_REPLAY)))
    return n;
  u64 now = now_us();
  if (g_test & TEST_RECORD) {
    if (n > 0)
      test_record(data + (u64)(n - 1) * PAD_SAMPLE, now);
    return n;
  }
  if (num >= 1) {
    /* The sample is made up whether a controller answers or not: connected, held level and
     * still, the script's buttons and sticks. (With a real one, left lying any way on the desk,
     * its orientation went into the samples and the game's world select, which goes by where
     * the controller points, never took the script's presses: three replays stuck there.) */
    static u32 said;
    if (!said++)
      LOG("pad: the controller made up for the script (%d samples answered)", n);
    memset(data, 0, PAD_SAMPLE);
    *(float *)(data + 0x18) = 1.0f; /* the orientation quaternion's w */
    data[0x4c] = 1;                 /* connected */
    *(u64 *)(data + 0x50) = now;    /* its timestamp */
    data[0x68] = 1;                 /* connectedCount */
    n = 1;
  }
  for (s32 k = 0; k < n; k++)
    test_replay(data + (u64)k * PAD_SAMPLE, now);
  return n;
}
#endif
