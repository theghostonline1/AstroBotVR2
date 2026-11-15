/* The player's head in the game, and the headset's motor.
 *  - The motor: sceHmd2SetVibration(handle, level) in libSceHmd2, a level 0..25 that stays until
 *    set again (the library only logs when a strong level is held long; nothing but a 0 stops
 *    it). head_buzz sets a level for a time; head_tick (every read of the game's controller)
 *    ends it, and a watchdog cuts any level left on for 2 s. Off when the headset is taken off
 *    and when the agent quits. headbuzz.txt: `0` or `off` leaves the motor alone; 1..25 asks for
 *    a test each time the headset is put on, three pulses up to that level, to be felt and logged.
 *    A 0 from the call is not proof the motor ran: to a process compiled for an SDK before 8.00,
 *    as this one answers, the library hides every error but "not ready".
 *  - The head in the game is the VrPlayer object (its definition, the tunables, is the
 *    singleton at 0x2e053c8). Nothing global points at the live one: the injector routes its
 *    update and its damage handler through the agent (below), which learns the object and every
 *    damage event the head takes. Jumps over the game's effect calls give the visor's splats
 *    and the head's own visor effects (rain) by name. What the head feels (below): damage by
 *    its type, a splat on the visor, the head in the wall (a trial), rain, shaking a splat off,
 *    a landed headbutt. With a test asked for (headbuzz.txt 1..25), a thread also logs the
 *    words of the live object that change, for finding more of its fields.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "vr2.h"

/* astro_hdr.pads (the injector's pad_options) */
#define PADS_NO_BUZZ 64u /* 32 is hand tracking off (hand.c) */
#define PADS_BUZZ_TEST_SHIFT 24
/* the test level, bits 24..30 (bit 31 is hooks.c's notifysize) */
#define BUZZ_TEST(pads) (((pads) >> PADS_BUZZ_TEST_SHIFT) & 0x7fu)

#define SYM_(p, x) #p #x
#define SYM2(p, x) SYM_(p, x)
#define SYM(x) SYM2(__USER_LABEL_PREFIX__, x)

static u64 now_us(void) { return sceKernelGetProcessTime(); }

/* ---------------------------------------------------------------- the motor */
#define BUZZ_MAX 25u
#define BUZZ_LONGEST_US 2000000 /* a level is held this long at most */
static struct {
  volatile u32 lock;
  u32 sent;     /* what the headset has (~0: nothing sent yet) */
  u64 since;    /* when `sent` was set */
  u64 until;    /* 0: until changed */
  u64 retry_at; /* after a refusal: not asked again before this */
  u32 logged, refused;
} g_buzz = {.sent = ~0u};

static void buzz_lock(void) {
  while (__atomic_exchange_n(&g_buzz.lock, 1, __ATOMIC_ACQUIRE))
    __builtin_ia32_pause();
}
/* when the VrPlayer's update last ran (head_tick): the object at g_head_this is the game's current
 * one while this is recent */
static volatile u64 g_head_fresh_at;
/* that recent: a few frames (at 60 fps too), so a level reload's freed object is hardly read */
#define HEAD_FRESH_US 40000
/* head_off (the VR thread): a pattern under way on the pad thread stops at its next tick */
static volatile u32 g_pat_stop;
static void buzz_unlock(void) { __atomic_store_n(&g_buzz.lock, 0, __ATOMIC_RELEASE); }

static int buzz_on(void) {
  return sceHmd2SetVibration && vr2_hmd_handle() >= 0 && !(astro_hdr.pads & PADS_NO_BUZZ);
}

/* under the lock */
static void buzz_send(u32 level, u64 now) {
  if (level > BUZZ_MAX)
    level = BUZZ_MAX;
  if (!buzz_on() || level == g_buzz.sent || now < g_buzz.retry_at)
    return;
  int rc = sceHmd2SetVibration(vr2_hmd_handle(), level);
  if (rc == 0) {
    g_buzz.sent = level, g_buzz.since = now;
  } else {
    /* refused (the library says not ready: the headset away, its motor stopped by the device):
     * asked again in 2 s, not at every read; the level that is on keeps its own cap */
    g_buzz.refused++;
    g_buzz.retry_at = now + BUZZ_LONGEST_US;
  }
  if (g_buzz.logged < (g_test & TEST_MARK ? 2000u : 60u) || (rc != 0 && g_buzz.refused < 20)) {
    g_buzz.logged++;
    LOG("head: motor %u -> 0x%x at %lu.%03lu s", level, rc, now / 1000000, now / 1000 % 1000);
  }
}

void head_buzz(u32 level, u32 ms) {
  u64 now = now_us();
  if (ms > BUZZ_LONGEST_US / 1000)
    ms = BUZZ_LONGEST_US / 1000;
  buzz_lock();
  if (level && level == g_buzz.sent)
    g_buzz.since = now; /* asked again: still wanted */
  buzz_send(level, now);
  g_buzz.until = ms ? now + (u64)ms * 1000 : 0;
  buzz_unlock();
}

void head_off(void) {
  g_pat_stop = 1;
  buzz_lock();
  buzz_send(0, now_us());
  g_buzz.until = 0;
  buzz_unlock();
}

/* The timed ends and the 2 s cap: from every pad read (head_tick) and from the VR thread's loop
 * (vr2.c), which goes on while the game pauses or loads and stops reading the pad. */
static void watchdog_locked(u64 now) {
  if (g_buzz.sent && g_buzz.sent != ~0u) {
    if (g_buzz.until && now >= g_buzz.until) {
      g_buzz.until = 0;
      buzz_send(0, now);
    } else if ((s64)(now - g_buzz.since) > (s64)BUZZ_LONGEST_US) {
      static u32 n;
      if (now >= g_buzz.retry_at && n++ < 20) /* logged when the off is attempted, not each tick */
        LOG("head: motor left at %u for 2 s: off", g_buzz.sent);
      g_buzz.until = 0;
      buzz_send(0, now);
    }
  }
}

void head_watchdog(u64 now) {
  buzz_lock();
  watchdog_locked(now);
  buzz_unlock();
}

/* The VR thread's loop: the same, but never waiting for the pad thread's send under the lock
 * (the loop may be handing a frame over); the next iteration, a millisecond on, tries again. */
void head_watchdog_try(u64 now) {
  if (__atomic_exchange_n(&g_buzz.lock, 1, __ATOMIC_ACQUIRE))
    return;
  watchdog_locked(now);
  buzz_unlock();
}

/* ---------------------------------------------------------------- the test (headbuzz.txt) */
static struct {
  u32 level, step;
  u64 at;
} g_test_buzz;

void head_ready(void) {
  u32 level = BUZZ_TEST(astro_hdr.pads);
  LOG("head: the headset's motor %s (sceHmd2SetVibration %s, handle %d)%s",
      astro_hdr.pads & PADS_NO_BUZZ ? "left alone (headbuzz.txt)" : "on",
      sceHmd2SetVibration ? "found" : "missing", vr2_hmd_handle(),
      level && !(astro_hdr.pads & PADS_NO_BUZZ) ? ", a test 3 s after it is put on (headbuzz.txt)"
                                                : "");
}

/* the headset put on: the test, 3 s later, each time */
void head_worn(void) {
  g_pat_stop = 0; /* a stop from head_off (this thread) that pattern_tick (the pad thread) hasn't
                   * taken yet: the motor is off already */
  u32 level = BUZZ_TEST(astro_hdr.pads);
  if (level && !(astro_hdr.pads & PADS_NO_BUZZ)) {
    g_test_buzz.level = level > BUZZ_MAX ? BUZZ_MAX : level;
    g_test_buzz.step = 0;
    g_test_buzz.at = now_us() + 3000000;
  }
}

/* three pulses of 150 ms, 700 ms apart: a third of the level, two thirds, all of it */
static void test_tick(u64 now) {
  if (!g_test_buzz.at || now < g_test_buzz.at)
    return;
  u32 k = g_test_buzz.step + 1, level = (g_test_buzz.level * k + 2) / 3;
  LOG("head: test pulse %u of 3 at level %u", k, level);
  head_buzz(level, 150);
  if (++g_test_buzz.step >= 3)
    g_test_buzz.at = 0;
  else
    g_test_buzz.at = now + 700000;
}

/* ---------------------------------------------------------------- the live VrPlayer
 * Two of its methods are routed through the agent by the injector (payload patch_head): its
 * update (0x9e90e0, `this` in rdi, the time step in xmm0; one caller, the room's update) keeps
 * the object's address in g_head_this; its damage handler (0x9ee310, `this` in rdi, the event
 * in rsi with the damage type at +4; called by every enemy, boss and hazard that can hurt the
 * head) keeps the type and counts, for head_tick to log. Each entry does what the function's
 * first bytes did (the jump took them) and goes on in the game at the kept address. */
__attribute__((used)) volatile u64 g_head_this;        /* the live VrPlayer, by its update */
__attribute__((used)) volatile u64 g_head_update_back; /* the injector: 0x9e90e0 + 20 */
__attribute__((used)) volatile u64 g_head_damage_back; /* the injector: 0x9ee310 + 18 */
__attribute__((used)) volatile u32 g_head_ev_type, g_head_ev_seq;
__attribute__((used)) volatile u32 g_head_updates;      /* the update's calls */
/* push rbp; mov rbp,rsp; push r15, r14, r13, r12, rbx; sub rsp,0x178 */
__attribute__((naked, used)) void head_update_entry(void) {
  __asm__ volatile("movq %rdi, " SYM(g_head_this) "(%rip)\n"
                   "incl " SYM(g_head_updates) "(%rip)\n"
                   "pushq %rbp\n"
                   "movq %rsp, %rbp\n"
                   "pushq %r15\n"
                   "pushq %r14\n"
                   "pushq %r13\n"
                   "pushq %r12\n"
                   "pushq %rbx\n"
                   "subq $0x178, %rsp\n"
                   "jmpq *" SYM(g_head_update_back) "(%rip)\n");
}
/* push rbp; mov rbp,rsp; push r15, r14, r12, rbx; sub rsp,0x100 (the flags the inc leaves are
 * remade by the function's own cmp before it reads them) */
__attribute__((naked, used)) void head_damage_entry(void) {
  __asm__ volatile("movq %rdi, " SYM(g_head_this) "(%rip)\n"
                   "pushq %rax\n"
                   "movl 4(%rsi), %eax\n"
                   "movl %eax, " SYM(g_head_ev_type) "(%rip)\n"
                   "incl " SYM(g_head_ev_seq) "(%rip)\n"
                   "popq %rax\n"
                   "pushq %rbp\n"
                   "movq %rsp, %rbp\n"
                   "pushq %r15\n"
                   "pushq %r14\n"
                   "pushq %r12\n"
                   "pushq %rbx\n"
                   "subq $0x100, %rsp\n"
                   "jmpq *" SYM(g_head_damage_back) "(%rip)\n");
}

/* Headbutts: the VrPlayer's own headbutt sites (0x9ec13f, 0x9ec426, an event of type 16) never
 * fired in play, nor did the level sensors' walk (0x916b70) or an object's own head-radius test
 * (0x419f90). What a headbutt does go through: a breakable's handlers (below) and, for a sign or
 * a crane, the level's rumble action fired by a Sensor aimed at the VR player (below). */

#ifndef RELEASE
/* The hunt (test.txt `mark`): a jump at a game function's entry (HEAD_BT_ENTRY, the site from
 * the injector) that logs who asked: the return address and five frames of callers above it,
 * walked by the game's frame pointers (its functions keep rbp frames), with the first two
 * arguments. The entry saves what the call may clobber, calls this, redoes the displaced
 * instructions and goes on. */
__attribute__((used)) void head_backtrace(u64 ret0, const u64 *fp, const float *xmm, u64 a0) {
  static u32 lines;
  if (!(g_test & TEST_MARK) || lines >= 300)
    return;
  u64 base = astro_hdr.game_base, r[6] = {ret0 - base, 0, 0, 0, 0, 0};
  /* xmm0, xmm1, xmm2 as saved by the entry (16 bytes apart): the rumble request's large, small
   * and seconds */
  u32 large = (u32)(xmm[0] * 100.0f), small = (u32)(xmm[4] * 100.0f), ms = (u32)(xmm[8] * 1000.0f);
  for (int i = 1; i < 6 && fp && !((u64)fp & 7); i++) {
    u64 ret = fp[1], next = fp[0];
    if (ret - base > 0x2000000)
      break; /* not the game's code: the chain ends */
    r[i] = ret - base;
    if (next <= (u64)fp || next - (u64)fp > 0x100000)
      break;
    fp = (const u64 *)next;
  }
  lines++;
  u64 now = now_us();
  LOG("head: rumble asked %u %u %% for %u ms (0x%lx) from 0x%lx < 0x%lx < 0x%lx < 0x%lx < 0x%lx < "
      "0x%lx at %lu.%03lu s",
      large, small, ms, a0, r[0], r[1], r[2], r[3], r[4], r[5], now / 1000000, now / 1000 % 1000);
}
/* at the entry rsp is 8 past 16-aligned; nine pushes and 128 bytes for xmm0-7 make it aligned
 * for the call; the saved rdi, rsi and the return address are read back off the stack */
#define HEAD_BT_ENTRY(name, back, displaced)                                                 \
  __attribute__((naked, used)) void name(void) {                                             \
    __asm__ volatile("pushq %rax\n pushq %rcx\n pushq %rdx\n pushq %rsi\n pushq %rdi\n"    \
                     "pushq %r8\n pushq %r9\n pushq %r10\n pushq %r11\n"                   \
                     "subq $128, %rsp\n"                                                     \
                     "vmovups %xmm0, (%rsp)\n vmovups %xmm1, 16(%rsp)\n"                     \
                     "vmovups %xmm2, 32(%rsp)\n vmovups %xmm3, 48(%rsp)\n"                   \
                     "vmovups %xmm4, 64(%rsp)\n vmovups %xmm5, 80(%rsp)\n"                   \
                     "vmovups %xmm6, 96(%rsp)\n vmovups %xmm7, 112(%rsp)\n"                  \
                     "movq 200(%rsp), %rdi\n" /* the return address */                       \
                     "movq %rbp, %rsi\n"      /* the caller's frame */                       \
                     "movq %rsp, %rdx\n"      /* the saved xmm0-7 */                         \
                     "movq 160(%rsp), %rcx\n" /* its rdi */                                  \
                     "callq " SYM(head_backtrace) "\n"                                       \
                     "vmovups (%rsp), %xmm0\n vmovups 16(%rsp), %xmm1\n"                     \
                     "vmovups 32(%rsp), %xmm2\n vmovups 48(%rsp), %xmm3\n"                   \
                     "vmovups 64(%rsp), %xmm4\n vmovups 80(%rsp), %xmm5\n"                   \
                     "vmovups 96(%rsp), %xmm6\n vmovups 112(%rsp), %xmm7\n"                  \
                     "addq $128, %rsp\n"                                                     \
                     "popq %r11\n popq %r10\n popq %r9\n popq %r8\n"                       \
                     "popq %rdi\n popq %rsi\n popq %rdx\n popq %rcx\n popq %rax\n"        \
                     displaced "jmpq *" SYM(back) "(%rip)\n");                               \
  }
/* The game's rumble request (0xba46e0: the input device, xmm0 large, xmm1 small, xmm2 seconds;
 * 89 callers, the visor on a sign among them): its first 16 bytes redone (push rbp; mov rbp,rsp;
 * push rbx; sub rsp,0x18; mov rbx,[the stack guard] which was rip-relative, so through the
 * injector's absolute address) */
__attribute__((used)) volatile u64 g_head_vib_back;  /* the injector: 0xba46e0 + 16 */
__attribute__((used)) volatile u64 g_head_vib_guard; /* the injector: the game's 0x1658e50 */
HEAD_BT_ENTRY(head_vib_entry, g_head_vib_back,
              "pushq %rbp\n movq %rsp, %rbp\n pushq %rbx\n subq $0x18, %rsp\n"
              "movq " SYM(g_head_vib_guard) "(%rip), %rbx\n movq (%rbx), %rbx\n")
#endif

/* The visor on a breakable (a sign, a breakable wall: MupBreakableObject, its ParameterSet at
 * +0x22f0: 0 common, 1 a treasure box, 2 a sign) goes through the object's own VR-head contact
 * handler (0x35da10, slot +0x2e0), apart from the paths a thrown star or a ball take: it returns
 * unless the object is VrHeroAttackable (+0x25e0), then notes the hit as the head's (+0x3214 =
 * 16) and breaks the object (+0x31e8 set, once). The injector puts a jump over the 18 bytes
 * after that check (movw $0,-0x90(%rbp); xorl %eax,%eax; leaq 0x3210(%rbx),%rcx; rax and rcx
 * are free there, the function sets both); the entry keeps the object (rbx) and its kind and
 * counts, once per object (not again once broken), redoes the three and goes on. */
__attribute__((used)) volatile u64 g_head_break_back; /* the injector: 0x35da54 + 18 */
__attribute__((used)) volatile u64 g_head_break_obj;  /* the breakable the visor hit */
__attribute__((used)) volatile u32 g_head_break_kind, g_head_break_seq;
__attribute__((naked, used)) void head_break_entry(void) {
  __asm__ volatile("cmpb $0, 0x31e8(%rbx)\n" /* broken already: not again */
                   "jne 1f\n"
                   "movl 0x22f0(%rbx), %eax\n"
                   "movl %eax, " SYM(g_head_break_kind) "(%rip)\n"
                   "movq %rbx, " SYM(g_head_break_obj) "(%rip)\n"
                   "incl " SYM(g_head_break_seq) "(%rip)\n"
                   "1: movw $0, -0x90(%rbp)\n"
                   "xorl %eax, %eax\n"
                   "leaq 0x3210(%rbx), %rcx\n"
                   "jmpq *" SYM(g_head_break_back) "(%rip)\n");
}
/* The head's other way in: the breakable's general attack handler (0x35be60, slot +0x208; the
 * attack's type at +4 of the info in r14: 6 a thrown star, 16 the VR hero's head, 18 the
 * soccer ball), which a sign hit by the visor goes through. Its break path (0x35bf1c, where
 * the type's attackable flag has passed) gets the jump: 20 bytes redone (xorl %eax,%eax; xchgw
 * %ax,0x3210(%rbx); leaq 0x3210(%rbx),%rax; movl 4(%r14),%ecx; rax and rcx are set by them),
 * the hit kept when the type is the head's. */
__attribute__((used)) volatile u64 g_head_break2_back; /* the injector: 0x35bf1c + 20 */
__attribute__((naked, used)) void head_break2_entry(void) {
  __asm__ volatile("cmpl $16, 4(%r14)\n" /* the VR hero's head? */
                   "jne 1f\n"
                   "movl 0x22f0(%rbx), %eax\n"
                   "movl %eax, " SYM(g_head_break_kind) "(%rip)\n"
                   "movq %rbx, " SYM(g_head_break_obj) "(%rip)\n"
                   "incl " SYM(g_head_break_seq) "(%rip)\n"
                   "1: xorl %eax, %eax\n"
                   "xchgw %ax, 0x3210(%rbx)\n"
                   "leaq 0x3210(%rbx), %rax\n"
                   "movl 4(%r14), %ecx\n"
                   "jmpq *" SYM(g_head_break2_back) "(%rip)\n");
}

/* The level's rumble action (0x941400, a scripted action object: its data holds the large and
 * small levels at +0x1e80 and +0x1f30 of the object at this+8, and the seconds at +0x1fe0; it
 * asks the rumble request for every player). A sign or a crane hit by the visor fires it from a
 * level Sensor aimed at the VR player (play 7: its source a Sensor-family object, +0x2990 = 1);
 * a ball's hit or a breakable's break fires it from the breakable itself. The injector puts a jump over its first 15 bytes
 * (push rbp; mov rbp,rsp; push r15, r14, r12, rbx; mov r12,[rdi+8]); the entry redoes them,
 * keeps the three values through rax (dead there: the call that follows sets it) and counts;
 * head_tick logs it. */
__attribute__((used)) volatile u64 g_head_act_back; /* the injector: 0x941400 + 15 */
__attribute__((used)) volatile u32 g_head_act_seq, g_head_act_large, g_head_act_small, g_head_act_secs;
/* the action's trigger: the first linked source (the Rumble entity's OnTrigger link vector at
 * +0x1da0, a handle whose +8 is the object) and its vtable; rcx is free at the entry too. A
 * Sensor's target type (+0x2990) is read by head_tick, once the vtable says it is a Sensor: other
 * classes may be smaller. */
__attribute__((used)) volatile u64 g_head_act_src, g_head_act_vt;
__attribute__((naked, used)) void head_act_entry(void) {
  __asm__ volatile("pushq %rbp\n movq %rsp, %rbp\n pushq %r15\n pushq %r14\n pushq %r12\n pushq %rbx\n"
                   "movq 8(%rdi), %r12\n"
                   "movl 0x1e80(%r12), %eax\n movl %eax, " SYM(g_head_act_large) "(%rip)\n"
                   "movl 0x1f30(%r12), %eax\n movl %eax, " SYM(g_head_act_small) "(%rip)\n"
                   "movl 0x1fe0(%r12), %eax\n movl %eax, " SYM(g_head_act_secs) "(%rip)\n"
                   "xorl %ecx, %ecx\n"
                   "movq %rcx, " SYM(g_head_act_src) "(%rip)\n"
                   "movq %rcx, " SYM(g_head_act_vt) "(%rip)\n"
                   "movq 0x1da0(%r12), %rax\n" /* the link vector's begin */
                   "testq %rax, %rax\n jz 1f\n"
                   "cmpq %rax, 0x1da8(%r12)\n jbe 1f\n" /* empty */
                   "movq (%rax), %rax\n" /* the handle */
                   "testq %rax, %rax\n jz 1f\n"
                   "movq 8(%rax), %rcx\n" /* the source object */
                   "testq %rcx, %rcx\n jz 1f\n"
                   "movq %rcx, " SYM(g_head_act_src) "(%rip)\n"
                   "movq (%rcx), %rax\n movq %rax, " SYM(g_head_act_vt) "(%rip)\n"
                   "1: incl " SYM(g_head_act_seq) "(%rip)\n"
                   "jmpq *" SYM(g_head_act_back) "(%rip)\n");
}

/* Other things the head hits, each at its VR-head contact handler (vtable slot +0x2e0), at the
 * place where the hit has counted (the injector's jump over whole instructions, none a branch
 * target; the entry keeps the object, counts, redoes them and goes back):
 *  0 a cannonball headed at an enemy (0x2064b3, the launch: an enemy was in range; r12 the ball)
 *  1 a balloon popped (0x283150, the handler's entry: contact speed over the game's 300.0 at
 *    0x111051c, not popped yet at +0x2230; it goes on at 0x28315f, the jump to the pop)
 *  2 a trigger the head trips (MupPhysicalTrigger, 0x58ddbb: idle, now set off; rbx it)
 *  3 the inflatable enemy headbutted (0x6696c9, its child takes the attack; r15 it)
 *  4 a soccer enemy headed fast enough (0x84c5f5, past its speed test; r15 it; the je redone
 *    through g_head_soccer_skip, 0x84c7b0)
 *  5 a TV touched (0x7682c6, its reaction 12 starting; r14 it, ebx the reaction): a soft bump
 *  6 the visor's attack on what it hits (the VR player's 0x9eb670 sends an attack of type 16,
 *    VrHeadbutt, through the object's slot +0x208 at 0x9ec17a; Astro Bot's own attacks have
 *    their own types and code): 0x9ec16a, 16 bytes redone (vmovups (%rax),%xmm0; vmovups
 *    %xmm0,-0xa0(%rbp); movq (%r13),%rax); r13 the object. Knocks for an enemy (a class whose
 *    VR-head contact slot is the enemies' shared 0x5bb620 or 0x2b43f0, which runs it), the bee
 *    among them, and for a breakable (0x35da10: walls, signs, boxes), at the hit: the break
 *    handlers' and the sign's sensor rumble knocks are only the fallback (butt_knock)
 *  7 a beach ball pushed by the head (its VR-head contact handler 0x721bf0, two classes, the
 *    mup_co_beach_ball's among them: every touch pushes it, no speed test), past its state-6
 *    check: 0x721c23, 16 bytes redone (movq 8(%rdi),%rax; leaq -0x58(%rbp),%rdi; leaq
 *    -0x38(%rbp),%rsi; movq 0x70(%rax),%rax); rdi it. The ball's knock, not a headbutt's
 * Some count on every frame of a contact: head_tick takes one per object and pause. */
#define HEAD_HITS 8
__attribute__((used)) volatile u32 g_head_hit_seq[HEAD_HITS];
__attribute__((used)) volatile u64 g_head_hit_obj[HEAD_HITS];
__attribute__((used)) volatile u64 g_head_ball_back, g_head_balloon_back, g_head_trig_back,
    g_head_inflate_back, g_head_soccer_back, g_head_tv_back, g_head_visor_back,
    g_head_beachball_back;
__attribute__((used)) volatile u64 g_head_balloon_thr;  /* the injector: the game's 0x111051c */
__attribute__((used)) volatile u64 g_head_soccer_skip; /* the injector: the game's 0x84c7b0 */
#define HIT(k, reg)                                                                        \
  "movq %" reg ", " SYM(g_head_hit_obj) "+" #k "*8(%rip)\n"                               \
  "incl " SYM(g_head_hit_seq) "+" #k "*4(%rip)\n"
__attribute__((naked, used)) void head_ball_entry(void) {
  __asm__ volatile(HIT(0, "r12") "leaq 0x8(%r12), %r14\n leaq -0xc8(%rbp), %rbx\n movq %rbx, %rdi\n"
                   "jmpq *" SYM(g_head_ball_back) "(%rip)\n");
}
__attribute__((naked, used)) void head_balloon_entry(void) {
  __asm__ volatile("vmovss 0x40(%rsi), %xmm0\n"
                   "movq " SYM(g_head_balloon_thr) "(%rip), %rax\n"
                   "vucomiss (%rax), %xmm0\n"
                   "jbe 1f\n"
                   "cmpb $0, 0x2230(%rdi)\n"
                   "jne 2f\n" HIT(1, "rdi") "2: jmpq *" SYM(g_head_balloon_back) "(%rip)\n"
                   "1: retq\n");
}
__attribute__((naked, used)) void head_trig_entry(void) {
  __asm__ volatile(HIT(2, "rbx") "vmovups %xmm0, 0x3250(%rbx)\n addq $0x2f70, %rbx\n"
                   "jmpq *" SYM(g_head_trig_back) "(%rip)\n");
}
__attribute__((naked, used)) void head_inflate_entry(void) {
  __asm__ volatile(HIT(3, "r15") "movq $0, -0x60(%rbp)\n movl $0, -0x58(%rbp)\n"
                   "jmpq *" SYM(g_head_inflate_back) "(%rip)\n");
}
__attribute__((naked, used)) void head_soccer_entry(void) {
  __asm__ volatile(HIT(4, "r15") "movq 0x2af8(%r15), %rax\n testq %rax, %rax\n je 1f\n"
                   "jmpq *" SYM(g_head_soccer_back) "(%rip)\n"
                   "1: jmpq *" SYM(g_head_soccer_skip) "(%rip)\n");
}
__attribute__((naked, used)) void head_tv_entry(void) {
  __asm__ volatile("cmpl $12, %ebx\n jne 1f\n" HIT(5, "r14")
                   "1: addq $0x1e30, %r14\n movl $2, %esi\n movq %r14, %rdi\n"
                   "jmpq *" SYM(g_head_tv_back) "(%rip)\n");
}
/* the object the visor's attack went to: its vtable, for head_tick (an enemy's knocks) */
__attribute__((used)) volatile u64 g_head_visor_vt;
__attribute__((naked, used)) void head_visor_entry(void) {
  __asm__ volatile("vmovups (%rax), %xmm0\n vmovups %xmm0, -0xa0(%rbp)\n"
                   "movq (%r13), %rax\n movq %rax, " SYM(g_head_visor_vt) "(%rip)\n"
                   HIT(6, "r13")
                   "jmpq *" SYM(g_head_visor_back) "(%rip)\n");
}
__attribute__((naked, used)) void head_beachball_entry(void) {
  __asm__ volatile(HIT(7, "rdi") "movq 0x8(%rdi), %rax\n leaq -0x58(%rbp), %rdi\n"
                   "leaq -0x38(%rbp), %rsi\n movq 0x70(%rax), %rax\n"
                   "jmpq *" SYM(g_head_beachball_back) "(%rip)\n");
}

/* Things put on the visor (the spitters' gum, saliva, the bird boss's poo) are effects the
 * game plays by name, through its general effect call (0x719fe0, the name a std::string in rdx:
 * its characters inline at +8 while its capacity at +0x20 is 15 or less, else pointed to from
 * +8). The injector puts a jump over its first 14 bytes; the entry keeps the names that start
 * with "ef_vr_sc" (ef_vr_screen_...) or "ef_hmd_" and counts them, redoes the 14 bytes (push
 * rbp; mov rbp,rsp; push r15, r14, r12, rbx; mov r15d,ecx) and goes on. Every name is read
 * where the game keeps it: 24 bytes, inside a string the size of these names. */
__attribute__((used)) volatile u64 g_head_fx_back; /* the injector: 0x719fe0 + 14 */
__attribute__((used)) volatile u32 g_head_fx_seq;
__attribute__((used)) volatile u64 g_head_fx_name[3]; /* the name's first 24 bytes */
/* Every effect goes to a ring (64 of the name's first 24 bytes and the caller's return
 * address), drained by head_tick: with a word in test.txt the log names each with its
 * caller, to find what a headbutt on a sign plays and from where. */
#define HEAD_FX_RING 64
struct head_fx {
  char name[24];
  u64 caller;
};
__attribute__((used)) volatile u32 g_head_anyfx_seq; /* effects so far: the next slot's index */
__attribute__((used)) volatile struct head_fx g_head_fx_ring[HEAD_FX_RING];
__attribute__((naked, used)) void head_fx_entry(void) {
  __asm__ volatile("pushq %rax\n"
                   "pushq %rcx\n"
                   "pushq %rdx\n"
                   "leaq 8(%rdx), %rcx\n"
                   "cmpq $15, 0x20(%rdx)\n"
                   "jbe 1f\n"
                   "movq 8(%rdx), %rcx\n"
                   "1:\n"
                   "movl " SYM(g_head_anyfx_seq) "(%rip), %eax\n" /* the slot: seq % 64, 32 bytes each */
                   "andl $63, %eax\n"
                   "shll $5, %eax\n"
                   "leaq " SYM(g_head_fx_ring) "(%rip), %rdx\n"
                   "addq %rax, %rdx\n"
                   "movq (%rcx), %rax\n"
                   "movq %rax, (%rdx)\n"
                   "movq 8(%rcx), %rax\n"
                   "movq %rax, 8(%rdx)\n"
                   "movq 16(%rcx), %rax\n"
                   "movq %rax, 16(%rdx)\n"
                   "movq 24(%rsp), %rax\n" /* the return address, above the three pushes */
                   "movq %rax, 24(%rdx)\n"
                   "incl " SYM(g_head_anyfx_seq) "(%rip)\n"
                   "movq (%rcx), %rax\n"
                   "movabsq $0x63735f72765f6665, %rdx\n" /* "ef_vr_sc" */
                   "cmpq %rdx, %rax\n"
                   "je 2f\n"
                   "shlq $8, %rax\n"                      /* the first 7 bytes only */
                   "movabsq $0x5f646d685f666500, %rdx\n" /* "ef_hmd_", shifted the same */
                   "cmpq %rdx, %rax\n"
                   "jne 3f\n"
                   "2:\n"
                   "movq (%rcx), %rax\n"
                   "movq %rax, " SYM(g_head_fx_name) "(%rip)\n"
                   "movq 8(%rcx), %rax\n"
                   "movq %rax, " SYM(g_head_fx_name) "+8(%rip)\n"
                   "movq 16(%rcx), %rax\n"
                   "movq %rax, " SYM(g_head_fx_name) "+16(%rip)\n"
                   "incl " SYM(g_head_fx_seq) "(%rip)\n"
                   "3:\n"
                   "popq %rdx\n"
                   "popq %rcx\n"
                   "popq %rax\n"
                   "pushq %rbp\n"
                   "movq %rsp, %rbp\n"
                   "pushq %r15\n"
                   "pushq %r14\n"
                   "pushq %r12\n"
                   "pushq %rbx\n"
                   "movl %ecx, %r15d\n"
                   "jmpq *" SYM(g_head_fx_back) "(%rip)\n");
}

/* The head's own visor effects (rain, water out, electricity) are requested through 0x9b4480
 * (the request in rdi, the name a std::string in rsi, the time in xmm0): three callers in the
 * VrPlayer. The injector puts a jump over its first 14 bytes; the entry keeps names starting
 * "ef_hmd_" and the time, redoes the first 17 bytes (push rbp; mov rbp,rsp; push r15, r14, rbx,
 * rax; lea rax,[0x1607a10], an address the injector gives as g_head_rq_vt) and goes on at +17. */
__attribute__((used)) volatile u64 g_head_hfx_back; /* the injector: 0x9b4480 + 17 */
__attribute__((used)) volatile u64 g_head_rq_vt;    /* the injector: the game's 0x1607a10 */
__attribute__((used)) volatile u32 g_head_hfx_seq;
__attribute__((used)) volatile u64 g_head_hfx_name[3];
__attribute__((used)) volatile float g_head_hfx_time;
__attribute__((naked, used)) void head_hfx_entry(void) {
  __asm__ volatile("pushq %rax\n"
                   "pushq %rcx\n"
                   "leaq 8(%rsi), %rcx\n"
                   "cmpq $15, 0x20(%rsi)\n"
                   "jbe 1f\n"
                   "movq 8(%rsi), %rcx\n"
                   "1:\n"
                   "movq (%rcx), %rax\n"
                   "shlq $8, %rax\n"
                   "pushq %rdx\n"
                   "movabsq $0x5f646d685f666500, %rdx\n" /* "ef_hmd_", shifted */
                   "cmpq %rdx, %rax\n"
                   "popq %rdx\n"
                   "jne 3f\n"
                   "movq (%rcx), %rax\n"
                   "movq %rax, " SYM(g_head_hfx_name) "(%rip)\n"
                   "movq 8(%rcx), %rax\n"
                   "movq %rax, " SYM(g_head_hfx_name) "+8(%rip)\n"
                   "movq 16(%rcx), %rax\n"
                   "movq %rax, " SYM(g_head_hfx_name) "+16(%rip)\n"
                   "movss %xmm0, " SYM(g_head_hfx_time) "(%rip)\n"
                   "incl " SYM(g_head_hfx_seq) "(%rip)\n"
                   "3:\n"
                   "popq %rcx\n"
                   "popq %rax\n"
                   "pushq %rbp\n"
                   "movq %rsp, %rbp\n"
                   "pushq %r15\n"
                   "pushq %r14\n"
                   "pushq %rbx\n"
                   "pushq %rax\n"
                   "movq " SYM(g_head_rq_vt) "(%rip), %rax\n"
                   "jmpq *" SYM(g_head_hfx_back) "(%rip)\n");
}

/* the head's turning speed, squared (rad/s), from the game's own tracker reads (hooks.c) */
static volatile float g_head_spin2;
void head_motion(const float w[3]) { g_head_spin2 = w[0] * w[0] + w[1] * w[1] + w[2] * w[2]; }

/* the game's damage types (its own enum, printed by its debug menu) */
static const char *const k_damage_names[] = {
    "None", "HeroPunch", "HeroSpinAttack", "HeroFlyKick", "HeroHover", "HeroWeapon", "Shuriken",
    "HookHit", "HookPull", "Fire", "MovingLava", "FirePillar", "Needle", "Light", "Flash",
    "DeathCollision", "VrHeadbutt", "ThrownObject", "SoccerBall", "Kill", "SpikeFloor", "Lava",
    "Electricity", "Water", "LaserTrap", "Enemy", "Oil", "OilArea", "InflatePush",
    "InflateSpawnPush", "BigSpikyPush", "PoleEnemyHammer", "BigTowerEnemyStomp",
    "BigTowerEnemyShockwave", "FlyingEnemyFall", "FlyingEnemyPush", "FireBatTouchExplosion",
    "FireBatAttachExplosion", "RopeBossTeeth", "RopeBossBite", "RopeBossToothPush",
    "RopeBossLastHookPush", "RopeBossGoalpointPush", "WaterBossTentacle", "WaterBossLavaSplash",
    "WaterBossLavaBullet", "BasicEnemyHeadbutt", "SpiderBossEgg", "SpiderBossMinionCharge",
    "SpiderBossArenaImpact", "SpiderBossArenaBreak", "SpiderBossArenaFallPushHeavy",
    "SpiderBossArenaFallPushLight", "SpiderBossVenom", "CaterpillarElectricity",
    "CaterpillarMouth", "KnockBack", "WaterStream", "MineCartImpact", "BirdBossMinionPush",
    "BirdBossMinionKill", "BirdBossBeakAttack", "BirdBossFeather", "BirdBossPlatformTile",
    "MiniBirdPush", "SharkBossBite", "SharkBossPush", "SharkBossSquid", "SharkBossSquidUp",
    "SharkBossResetWave", "FinalBossLaserDrop", "FinalBossShuriken", "FinalBossWaterStream",
    "FinalBossControllerSmash", "FinalBossControllerSpike", "FinalBossFireGlove",
    "FinalBossSword", "FinalBossPush", "FinalBossPushLight", "FinalBossToy",
    "FinalBossFinalLaser", "FinalBossLaserBullet", "Eat", "SpikyEnemy", "SpinnerAttack",
    "Ectoplasm", "ScaryGhost", "Bite", "EatenByBigFish"};
#define N_DAMAGE_NAMES (sizeof k_damage_names / sizeof k_damage_names[0])
static const char *damage_name(u32 t) { return t < N_DAMAGE_NAMES ? k_damage_names[t] : "?"; }

/* ---------------------------------------------------------------- watching the live object
 * Every 250 ms the object's first WATCH_WORDS words are compared with the last look; the words
 * that change all the time (positions, timers) are muted after the first 32 looks and listed
 * once; the rest are logged as they change, with the time, so each interaction can be matched
 * to its field. */
#define WATCH_WORDS 192
#define WATCH_EVERY_US 250000
#define WATCH_SETTLE 32
static struct {
  u64 at;
  u64 last[WATCH_WORDS];
  u16 changes[WATCH_WORDS];
  u32 looks;
  u8 muted[WATCH_WORDS];
} g_watch;

static void watch_once(u64 now) {
  u64 at = g_head_this, fresh_at = g_head_fresh_at;
  if (!at || !fresh_at || now - fresh_at > HEAD_FRESH_US)
    return; /* only while the object's update has run lately (a level reload frees the old one) */
  const volatile u64 *o = (const volatile u64 *)at;
  char line[640];
  int n = 0, w = 0;
  if (g_watch.at != at) {
    memset(&g_watch, 0, sizeof g_watch);
    g_watch.at = at;
    for (u32 k = 0; k < WATCH_WORDS; k++)
      g_watch.last[k] = o[k];
    LOG("head: the live VrPlayer is at 0x%lx (definition 0x%lx)", at,
        astro_hdr.game_base ? *(volatile u64 *)(astro_hdr.game_base + 0x2e053c8) : 0);
    for (u32 part = 0; part < WATCH_WORDS; part += 24) {
      w = agent_snprintf(line, sizeof line, "head: words %u..:", part);
      for (u32 k = part; k < part + 24 && k < WATCH_WORDS; k++)
        w += agent_snprintf(line + w, sizeof line - (size_t)w, " %lx", g_watch.last[k]);
      LOG("%s", line);
    }
    return;
  }
  g_watch.looks++;
  for (u32 k = 0; k < WATCH_WORDS; k++) {
    u64 v = o[k], was = g_watch.last[k];
    if (v == was)
      continue;
    g_watch.last[k] = v;
    if (g_watch.looks <= WATCH_SETTLE) {
      g_watch.changes[k]++;
      continue;
    }
    if (g_watch.muted[k])
      continue;
    if (n == 0)
      w = agent_snprintf(line, sizeof line, "head: at %lu.%03lu s:", now / 1000000,
                         now / 1000 % 1000);
    if (n < 16)
      w += agent_snprintf(line + w, sizeof line - (size_t)w, " [%u] %lx>%lx", k, was, v);
    n++;
  }
  if (g_watch.looks == WATCH_SETTLE) {
    w = agent_snprintf(line, sizeof line, "head: words changing all the time, muted:");
    for (u32 k = 0; k < WATCH_WORDS; k++)
      if (g_watch.changes[k] >= WATCH_SETTLE / 3) {
        g_watch.muted[k] = 1;
        w += agent_snprintf(line + w, sizeof line - (size_t)w, " %u", k);
      }
    LOG("%s", line);
  }
  if (n > 16)
    w += agent_snprintf(line + w, sizeof line - (size_t)w, " (+%d more)", n - 16);
  if (n)
    LOG("%s", line);
}

static void *watch_thread(void *arg) {
  (void)arg;
  while (g_shared.cmd != CMD_QUIT) {
    sceKernelUsleep(WATCH_EVERY_US);
    watch_once(now_us());
  }
  return 0;
}

void head_start(void) {
  LOG("head: the VrPlayer's update and damage handler hooks %s (0x9e90e0, 0x9ee310); the first "
      "update says when they are in",
      g_head_update_back && g_head_damage_back ? "asked of the injector" : "not asked");
  if (!(BUZZ_TEST(astro_hdr.pads)))
    return; /* the object's words are watched in a test only */
  u8 attr[64], thr[16];
  scePthreadAttrInit(attr);
  scePthreadAttrSetstacksize(attr, 64 * 1024);
  int rc = scePthreadCreate(thr, attr, watch_thread, 0, "AstroBotVR2 head");
  scePthreadAttrDestroy(attr);
  if (rc)
    LOG("head: watch thread -> 0x%x", rc);
}

/* ---------------------------------------------------------------- what the head feels
 * A pattern is a few steps of (level, ms); a new one replaces the one playing unless that one
 * is stronger and not done. First guesses, to be tuned by feel. */
struct step {
  u8 level;
  u16 ms;
};
#define MAX_STEPS 16
static struct {
  struct step s[MAX_STEPS];
  u32 n, i, prio;
  u64 next; /* when step i ends */
} g_pat;

static const struct step k_hit[] = {{25, 90}, {12, 160}};          /* damage */
static const struct step k_butt[] = {{25, 120}, {12, 100}};        /* a headbutt landed: a knock */
static const struct step k_bump[] = {{8, 60}};                     /* a touch: a soft bump */
static const struct step k_water[] = {{14, 120}, {6, 120}};         /* a splash of water */
static const struct step k_ball[] = {{20, 60}};                    /* the soccer ball */
static const struct step k_ghost[] = {{10, 300}};                  /* the ghosts */
static const struct step k_splat[] = {{20, 80}, {9, 250}, {5, 400}}; /* something on the visor */
static const struct step k_shake[] = {{10, 40}};                   /* shaking it off */
static const struct step k_rain[] = {{4, 45}};                     /* a raindrop */
static const struct step k_zap[] = {{18, 40}, {0, 40}, {18, 40}, {0, 40}, {18, 40},
                                    {0, 40}, {18, 40}, {0, 40}, {14, 40}, {0, 40},
                                    {10, 40}};                     /* electricity */

static void play(const struct step *s, u32 n, u32 prio, u64 now) {
  if (g_pat.n && g_pat.i < g_pat.n && g_pat.prio > prio)
    return;
  if (n > MAX_STEPS)
    n = MAX_STEPS;
  memcpy(g_pat.s, s, n * sizeof *s);
  g_pat.n = n, g_pat.i = 0, g_pat.prio = prio;
  g_pat.next = now + (u64)s[0].ms * 1000;
  head_buzz(s[0].level, s[0].ms + 50);
}
#define PLAY(p, prio, now) play(p, sizeof p / sizeof p[0], prio, now)

/* returns 1 while a pattern plays */
static int pattern_tick(u64 now) {
  if (g_pat_stop) {
    g_pat_stop = 0;
    g_pat.n = 0; /* head_off: the motor is off, the pattern ends here */
  }
  if (!g_pat.n || g_pat.i >= g_pat.n)
    return 0;
  if (now < g_pat.next)
    return 1;
  if (++g_pat.i >= g_pat.n) {
    head_buzz(0, 0);
    return 0;
  }
  const struct step *s = &g_pat.s[g_pat.i];
  g_pat.next = now + (u64)s->ms * 1000;
  head_buzz(s->level, s->ms + 50);
  return 1;
}

static void damage_felt(u32 t, u64 now) {
  switch (t) {
  case 22: /* Electricity */
  case 54: /* CaterpillarElectricity */
    PLAY(k_zap, 3, now);
    break;
  case 23: /* Water */
  case 57: /* WaterStream */
    PLAY(k_water, 2, now);
    break;
  case 18: /* SoccerBall */
    PLAY(k_ball, 2, now);
    break;
  case 85: /* Ectoplasm */
  case 86: /* ScaryGhost */
    PLAY(k_ghost, 2, now);
    break;
  default:
    PLAY(k_hit, 3, now);
  }
}

/* The live VrPlayer's fields (run 2, release/runs/buzz2.log): its fade state at +0x498 (0 at
 * rest; 1..4 a warp's fade out, black, fade in) and the darkness at +0x4a0 (0..1), which the
 * head inside the level's geometry raises (0x9ed3c0: +0x49c the time in it). Read only while
 * the update has run in the last 40 ms (the object is the game's current one). */
#define WALL_TRIAL 1
static u32 g_wall_on;
static u64 g_splat_at, g_rain_until;
#define WALL_OUT_US 100000   /* out of the wall once the darkness has read 0 this long */
#define WALL_LONGEST_US 5000000 /* a hum lasts this long at most, then rests until the next time */
static void wall_tick(u64 now, int fresh) {
  static u64 dark_at, since;
  static u32 n_in, n_out;
  float dark = 0;
  if (fresh) {
    const volatile u8 *o = (const volatile u8 *)g_head_this;
    u32 state = *(const volatile u32 *)(o + 0x498);
    float a = *(const volatile float *)(o + 0x4a0);
    if (state == 0 && a > 0.0f && a <= 1.0f)
      dark = a;
  }
  if (dark > 0.0f) {
    dark_at = now;
    if (!g_wall_on) {
      g_wall_on = 1, since = now;
      if (n_in++ < 60)
        LOG("head: in the wall at %lu.%03lu s", now / 1000000, now / 1000 % 1000);
    }
    if (WALL_TRIAL && now - since < WALL_LONGEST_US && !(g_pat.n && g_pat.i < g_pat.n))
      head_buzz(3 + (u32)(dark * 5.0f + 0.5f), 300);
  } else if (g_wall_on && now - dark_at >= WALL_OUT_US) {
    g_wall_on = 0;
    if (n_out++ < 60)
      LOG("head: out of the wall at %lu.%03lu s", now / 1000000, now / 1000 % 1000);
    if (!(g_pat.n && g_pat.i < g_pat.n))
      head_buzz(0, 0);
  }
}

/* ---------------------------------------------------------------- every pad read */
/* One headbutt, one knock: the visor's attack (at the hit) comes first; a wall's break handler
 * and a sign's sensor rumble (the game's, a little later) are the fallback for anything the
 * attack doesn't reach (in play it fired for the bee only, 2026-11-14: walls and signs come
 * only these ways). Whichever comes first knocks; the others within 400 ms don't. */
#define BUTT_ONCE_US 400000
static u64 g_butt_at;
static void butt_knock(u64 now) {
  if (g_butt_at && now - g_butt_at < BUTT_ONCE_US)
    return;
  g_butt_at = now;
  PLAY(k_butt, 2, now);
}

/* an effect's name as kept by an entry (its first 24 bytes), printable */
static void effect_name(char out[25], const volatile void *kept) {
  memcpy(out, (const void *)kept, 24);
  out[24] = 0;
  for (int i = 0; i < 24; i++)
    if (out[i] && (out[i] < 0x20 || out[i] > 0x7e))
      out[i] = '?';
}

void head_tick(u64 now) {
  static u32 seen, logged, updates, said;
  u32 seq = g_head_ev_seq;
  if (seq != seen) {
    u32 t = g_head_ev_type;
    seen = seq;
    if (logged++ < 200)
      LOG("head: damage %u (%s) at %lu.%03lu s (event %u)", t, damage_name(t), now / 1000000,
          now / 1000 % 1000, seq);
    damage_felt(t, now);
  }
  static u32 break_seen, break_lines;
  u32 brk = g_head_break_seq;
  if (brk != break_seen) { /* the visor broke a sign or a wall */
    break_seen = brk;
    u32 kind = g_head_break_kind;
    if (break_lines++ < 200)
      LOG("head: the visor broke %s (object 0x%lx) at %lu.%03lu s",
          kind == 2 ? "a sign" : kind == 1 ? "a treasure box" : "a breakable", g_head_break_obj,
          now / 1000000, now / 1000 % 1000);
    butt_knock(now); /* the wall's break: the fallback */
  }
  static u32 act_seen;
  u32 act = g_head_act_seq;
  if (act != act_seen) { /* the level's rumble action: a Sensor aimed at the VR player knocks */
    act_seen = act;
    static u64 sensor_src, sensor_at;
    u64 src = g_head_act_src, vt = g_head_act_vt ? g_head_act_vt - astro_hdr.game_base : 0;
    /* the Sensor family's vtables (their slot 0x200 the volume's walk 0x916b70); target 1 the VR
     * player; one knock a hit: the same Sensor fires a second action 2-4 s later */
    int sensor = src && (vt == 0x15da610 || vt == 0x15ece70 || vt == 0x15ed0f0 || vt == 0x161c720);
    u32 target = sensor ? *(const volatile u32 *)(src + 0x2990) : 0;
    if (sensor && target == 1 && (src != sensor_src || now - sensor_at > 6000000)) {
      static u32 sensor_lines;
      if (sensor_lines++ < 100)
        LOG("head: the visor hit a sensor's rumble (object 0x%lx) at %lu.%03lu s", src,
            now / 1000000, now / 1000 % 1000);
      butt_knock(now); /* the sign's sensor rumble: the fallback */
    }
    if (sensor && target == 1)
      sensor_src = src, sensor_at = now;
#ifndef RELEASE
    static u32 act_lines;
    u32 lb = g_head_act_large, sb = g_head_act_small, tb = g_head_act_secs;
    float large, small, secs;
    memcpy(&large, &lb, 4), memcpy(&small, &sb, 4), memcpy(&secs, &tb, 4);
    if ((g_test & TEST_MARK) && act_lines++ < 200)
      LOG("head: rumble action %u.%02u %u.%02u for %u.%03u s from object 0x%lx (vtable 0x%lx, a "
          "sensor's target %u) at %lu.%03lu s",
          (u32)(large * 100) / 100, (u32)(large * 100) % 100, (u32)(small * 100) / 100,
          (u32)(small * 100) % 100, (u32)(secs * 1000) / 1000, (u32)(secs * 1000) % 1000, src,
          vt, target, now / 1000000,
          now / 1000 % 1000);
#endif
  }
  { /* the other things the head hits: one knock per object, and again after a pause */
    static const char *const what[HEAD_HITS] = {
        "headed a cannonball", "popped a balloon", "tripped a trigger",
        "headbutted an inflatable", "headed a soccer enemy", "touched a TV",
        "headbutted an enemy or a breakable", "pushed a beach ball"};
    static const u32 pause_ms[HEAD_HITS] = {150, 300, 300, 400, 400, 1000, 400, 400};
    static u32 hit_seen[HEAD_HITS], hit_lines;
    static u64 hit_obj[HEAD_HITS], hit_at[HEAD_HITS];
    for (u32 k = 0; k < HEAD_HITS; k++) {
      u32 s = g_head_hit_seq[k];
      if (s == hit_seen[k])
        continue;
      hit_seen[k] = s;
      u64 obj = g_head_hit_obj[k];
      u64 vt = k == 6 ? g_head_visor_vt : 0; /* the visor's attack: the class it hit */
      vt = vt > astro_hdr.game_base ? vt - astro_hdr.game_base : 0;
      if (k == 6) { /* a knock for an enemy or a breakable only (see head_visor_entry) */
        u64 slot = vt ? *(const volatile u64 *)(astro_hdr.game_base + vt + 0x2e0) : 0;
        slot = slot ? slot - astro_hdr.game_base : 0; /* the class's VR-head contact handler */
        if (slot != 0x5bb620 && slot != 0x2b43f0 && slot != 0x35da10) {
          static u32 other_lines;
          if (obj != hit_obj[k] && other_lines++ < 100)
            LOG("head: the visor's attack hit something not an enemy or a breakable, no knock "
                "(object 0x%lx, vtable 0x%lx) at %lu.%03lu s",
                obj, vt, now / 1000000, now / 1000 % 1000);
          hit_obj[k] = obj, hit_at[k] = now;
          continue;
        }
      }
      if (obj != hit_obj[k] || now - hit_at[k] > (u64)pause_ms[k] * 1000) {
        if (hit_lines < 200) {
          hit_lines++;
          if (k == 6)
            LOG("head: the head %s (object 0x%lx, vtable 0x%lx) at %lu.%03lu s", what[k], obj, vt,
                now / 1000000, now / 1000 % 1000);
          else
            LOG("head: the head %s (object 0x%lx) at %lu.%03lu s", what[k], obj, now / 1000000,
                now / 1000 % 1000);
        }
        if (k == 5)
          PLAY(k_bump, 1, now);
        else if (k == 7)
          PLAY(k_ball, 2, now);
        else if (k == 6)
          butt_knock(now); /* one knock with the wall's break and the sign's sensor rumble */
        else
          PLAY(k_butt, 2, now);
      }
      hit_obj[k] = obj, hit_at[k] = now; /* a contact counted every frame stays one knock */
    }
  }
  static u32 fx_seen;
  u32 fx = g_head_fx_seq;
  if (fx != fx_seen) {
    fx_seen = fx;
    char name[25];
    effect_name(name, g_head_fx_name);
    if (logged++ < 200)
      LOG("head: effect %s at %lu.%03lu s", name, now / 1000000, now / 1000 % 1000);
    if (!memcmp(name, "ef_vr_screen_", 13)) {
      PLAY(k_splat, 3, now);
      g_splat_at = now;
    }
  }
  static u32 any_seen, any_logged;
#ifndef RELEASE
  static char any_last[25];
  /* the hunt (test.txt `mark`): the last 256 effects, every kind, with their callers and times,
   * written out at a mark (the 3 s before it: what a sign's break played, and from where) */
  static struct {
    char name[24];
    u64 caller, at;
  } hist[256];
  static u32 hist_n, marks_seen;
#endif
  u32 any = g_head_anyfx_seq;
  if (any - any_seen > HEAD_FX_RING) { /* more than the ring holds since the last look */
    if (any_logged++ < 1500)
      LOG("head: %u effects passed unseen", any - any_seen - HEAD_FX_RING);
    any_seen = any - HEAD_FX_RING;
  }
  for (; any_seen != any; any_seen++) {
    char name[25];
    const volatile struct head_fx *e = &g_head_fx_ring[any_seen % HEAD_FX_RING];
    effect_name(name, e->name);
    u64 by = e->caller - astro_hdr.game_base; /* the game's VA of the call's return */
    if (g_test & TEST_MARK) { /* the hunt: every effect but the model loads, with its caller */
#ifndef RELEASE
      memcpy(hist[hist_n % 256].name, name, 24);
      hist[hist_n % 256].caller = by, hist[hist_n % 256].at = now;
      hist_n++;
#endif
      if (memcmp(name, "mup_", 4) && any_logged++ < 5000)
        LOG("head: effect %s by 0x%lx at %lu.%03lu s", name, by, now / 1000000, now / 1000 % 1000);
    }
#ifndef RELEASE
    else if (memcmp(name, any_last, 25) && any_logged++ < 1500)
      LOG("head: any effect %s at %lu.%03lu s", name, now / 1000000, now / 1000 % 1000);
    memcpy(any_last, name, 25);
#endif
  }
#ifndef RELEASE
  if ((g_test & TEST_MARK) && g_mark_n != marks_seen) { /* a mark: the 3 s before it, all kinds */
    marks_seen = g_mark_n;
    u32 from = hist_n > 256 ? hist_n - 256 : 0, shown = 0;
    for (u32 i = from; i < hist_n; i++) {
      const char *nm = hist[i % 256].name;
      if (now - hist[i % 256].at > 3000000)
        continue;
      LOG("head: before mark #%u: %.24s by 0x%lx at %lu.%03lu s", marks_seen, nm, hist[i % 256].caller,
          hist[i % 256].at / 1000000, hist[i % 256].at / 1000 % 1000);
      shown++;
    }
    LOG("head: before mark #%u: %u effects in the 3 s", marks_seen, shown);
  }
#endif
  static u32 hfx_seen;
  u32 hfx = g_head_hfx_seq;
  if (hfx != hfx_seen) {
    hfx_seen = hfx;
    char name[25];
    effect_name(name, g_head_hfx_name);
    float t = g_head_hfx_time;
    u32 ms = t > 0.0f && t < 30.0f ? (u32)(t * 1000.0f) : 2000;
    if (logged++ < 200)
      LOG("head: visor effect %s for %u ms at %lu.%03lu s", name, ms, now / 1000000,
          now / 1000 % 1000);
    if (!memcmp(name, "ef_hmd_water_rain", 17))
      g_rain_until = now + (u64)(ms < 500 ? 500 : ms > 10000 ? 10000 : ms) * 1000;
  }
  /* rain: a light drop now and then while the game shows it on the visor */
  static u64 drop_at;
  if (g_rain_until && now < g_rain_until && now >= drop_at) {
    drop_at = now + 300000 + (now % 5) * 60000; /* 300..540 ms apart */
    PLAY(k_rain, 1, now);
  }
  /* shaking it off: a short tick per quick turn while a splat may still be on the visor */
  static u64 shake_at;
  if (g_splat_at && now - g_splat_at < 8000000 && g_head_spin2 > 16.0f && now >= shake_at) {
    shake_at = now + 150000;
    PLAY(k_shake, 1, now);
  }
  u32 u = g_head_updates;
  if (u != updates)
    updates = u, g_head_fresh_at = now;
  if (u && !said) {
    said = 1;
    LOG("head: the VrPlayer's update goes through the agent (its first at %lu.%03lu s)",
        now / 1000000, now / 1000 % 1000);
  }
  u64 fresh_at = g_head_fresh_at;
  int fresh = g_head_this && fresh_at && now - fresh_at < HEAD_FRESH_US;
  int playing = pattern_tick(now);
  (void)playing;
  wall_tick(now, fresh);
  test_tick(now);
  head_watchdog(now);
}
