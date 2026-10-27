/* Anisotropic filtering of the game's textures (aniso.txt): the game's samplers on their way to
 * the GPU.
 *
 * The game sets its textures' samplers (GCN S#, 4 words each) through one routine, its constant
 * update engine's setSamplers (0xef08c0: the state, the shader stage, the first slot, the count,
 * the S#s), which copies them on for the GPU. Its samplers filter bilinear (or trilinear) at most.
 * The injector puts a jump to aniso_entry over the routine's first 15 bytes (six pushes,
 * movslq %esi,%r9, test %ecx,%ecx; aniso_back is the je after them). aniso_entry copies the S#s
 * to its stack with the mipmapped bilinear ones made anisotropic, and calls the routine with the
 * copy: the game's own sampler state is left as it is (some of it may be read-only). Their mipmap
 * filter is left as it is too: blended between two where they took the nearest, the console went
 * down as the game loaded (the next level of a texture still being streamed in, read?).
 * tools/gpu/aniso_test.c runs this file on the host (x86-64, under Rosetta on an ARM Mac).
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ANISO_HOST
#include "vr2.h"
#endif

/* a C symbol in the assembly below (Mach-O, for the host test, puts _ before them) */
#define SYM_(p, x) #p #x
#define SYM2(p, x) SYM_(p, x)
#define SYM(x) SYM2(__USER_LABEL_PREFIX__, x)
_Static_assert(__builtin_offsetof(struct filter_cfg, aniso_back) == 16, "aniso_entry's jump");
_Static_assert(sizeof(struct filter_cfg) == 24, "the injector's filter settings");
_Static_assert(__builtin_offsetof(struct filter_cfg, aniso) == 8, "the injector's filter settings");
_Static_assert(__builtin_offsetof(struct filter_cfg, fxaa_q) == 12, "the injector's settings");

static volatile u32 g_aniso_calls, g_aniso_samplers, g_aniso_changed;

__attribute__((used)) void aniso_copy(u32 *dst, const u32 *src, u32 n) {
  u32 r = g_filter_cfg.aniso, changed = 0;
  for (u32 i = 0; i < n; i++, dst += 4, src += 4) {
    u32 w0 = src[0], w2 = src[2];
    /* XY_MAG_FILTER and XY_MIN_FILTER bilinear (w2[23:20] = 5), MIP_FILTER point or linear
     * (w2[27:26]), normalized coordinates (w0[15]), no depth compare other than the game's
     * default (w0[14:12] 0 or 7: not a shadow map's), FILTER_MODE blend (w0[30:29]) */
    u32 depth = (w0 >> 12) & 7;
    if (((w2 >> 20) & 0xf) == 5 && ((w2 >> 26) & 3) != 0 && !(w0 & (1u << 15)) &&
        (depth == 0 || depth == 7) && !(w0 & (3u << 29)) && ((w0 >> 9) & 7) < r) {
      w2 |= 0xfu << 20;                     /* aniso bilinear, magnified and minified */
      w0 = (w0 & ~(7u << 9)) | (r << 9);    /* MAX_ANISO_RATIO */
      changed++;
    }
    dst[0] = w0, dst[1] = src[1], dst[2] = w2, dst[3] = src[3];
  }
  g_aniso_calls++, g_aniso_samplers += n, g_aniso_changed += changed;
}

/* rdi state, esi stage, edx first slot, ecx count, r8 the S#s; at most 16 at a time (the
 * routine's slots): any other count goes to the routine as it is */
__attribute__((naked, used)) void aniso_entry(void) {
  __asm__ volatile(
      "testl %ecx, %ecx\n"
      "jz aniso_orig\n"
      "cmpl $16, %ecx\n"
      "ja aniso_orig\n"
      "pushq %rbp\n"
      "movq %rsp, %rbp\n"
      "pushq %rdi\n"
      "pushq %rsi\n"
      "pushq %rdx\n"
      "pushq %rcx\n"
      "subq $256, %rsp\n"
      "andq $-16, %rsp\n"
      "movq %rsp, %rdi\n"
      "movq %r8, %rsi\n"
      "movl %ecx, %edx\n"
      "call " SYM(aniso_copy) "\n"
      "movq %rsp, %r8\n"
      "movq -8(%rbp), %rdi\n"
      "movq -16(%rbp), %rsi\n"
      "movq -24(%rbp), %rdx\n"
      "movq -32(%rbp), %rcx\n"
      "call aniso_orig\n"
      "leave\n"
      "ret\n"
      /* the routine as it starts, then on in the game's code */
      "aniso_orig:\n"
      "pushq %rbp\n"
      "pushq %r15\n"
      "pushq %r14\n"
      "pushq %r13\n"
      "pushq %r12\n"
      "pushq %rbx\n"
      "movslq %esi, %r9\n"
      "testl %ecx, %ecx\n"
      "jmpq *" SYM(g_filter_cfg) "+16(%rip)\n");
}

void aniso_report(u64 now) {
  static u64 at;
  if (!g_filter_cfg.aniso || now < at)
    return;
  if (at)
    LOG("aniso: %u sampler sets in the last 10 s, %u samplers, %u made %ux anisotropic",
        g_aniso_calls, g_aniso_samplers, g_aniso_changed, 1u << g_filter_cfg.aniso);
  else
    LOG("aniso: the game's samplers %ux anisotropic (aniso.txt)", 1u << g_filter_cfg.aniso);
  g_aniso_calls = g_aniso_samplers = g_aniso_changed = 0;
  at = now + 10000000;
}
