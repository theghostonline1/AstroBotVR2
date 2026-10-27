/* agent/aniso.c on the host, x86-64 (an ARM Mac runs it under Rosetta):
 *   cc -arch x86_64 -O2 -o aniso_test aniso_test.c && ./aniso_test
 * A stand-in for the game's setSamplers, starting with the same 15 bytes, records what reaches it.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint32_t u32;
typedef uint64_t u64;
struct filter_cfg {
  float sharp, fxaa;
  u32 aniso, fxaa_q;
  u64 aniso_back;
};
struct filter_cfg g_filter_cfg;
#define LOG(...) (printf("  log: " __VA_ARGS__), printf("\n"))
#define ANISO_HOST
#include "../../agent/aniso.c"

u32 g_out[17][4];
u64 g_state, g_stage;
void fake_set(void);
int call_with_magic(void *fn, u64 state, u64 stage, u64 slot, u64 count, const void *s);

/* the game's setSamplers as far as aniso_entry cares: its first 15 bytes, then the S#s to
 * g_out[slot..], the state and the stage (from r9) kept */
__asm__(".text\n"
        ".globl " SYM(fake_set) "\n"
        SYM(fake_set) ":\n"
        "pushq %rbp\n pushq %r15\n pushq %r14\n pushq %r13\n pushq %r12\n pushq %rbx\n"
        "movslq %esi, %r9\n"
        "testl %ecx, %ecx\n"
        "je 2f\n"
        "leaq " SYM(g_out) "(%rip), %rax\n"
        "movl %edx, %edx\n"
        "shlq $4, %rdx\n"
        "addq %rdx, %rax\n"
        "1: movups (%r8), %xmm0\n movups %xmm0, (%rax)\n"
        "addq $16, %r8\n addq $16, %rax\n decl %ecx\n jnz 1b\n"
        "2: movq %rdi, " SYM(g_state) "(%rip)\n"
        "movq %r9, " SYM(g_stage) "(%rip)\n"
        /* what the game's routine may do: wreck every register it may */
        "movq $-1, %rax\n movq $-1, %rcx\n movq $-1, %rdx\n movq $-1, %rsi\n movq $-1, %rdi\n"
        "movq $-1, %r8\n movq $-1, %r10\n movq $-1, %r11\n"
        "popq %rbx\n popq %r12\n popq %r13\n popq %r14\n popq %r15\n popq %rbp\n ret\n"
        /* call fn(state, stage, slot, count, s) with known values in the callee-saved
         * registers: 0 if they and the stack pointer come back as they were */
        ".globl " SYM(call_with_magic) "\n"
        SYM(call_with_magic) ":\n"
        "pushq %rbp\n movq %rsp, %rbp\n"
        "pushq %rbx\n pushq %r12\n pushq %r13\n pushq %r14\n pushq %r15\n subq $8, %rsp\n"
        "movq %rdi, %rax\n"
        "movq %rsi, %rdi\n movq %rdx, %rsi\n movq %rcx, %rdx\n movq %r8, %rcx\n movq %r9, %r8\n"
        "movq $0x1111, %rbx\n movq $0x1212, %r12\n movq $0x1313, %r13\n"
        "movq $0x1414, %r14\n movq $0x1515, %r15\n"
        "movq %rsp, (%rsp)\n"
        "callq *%rax\n"
        "movl $1, %eax\n"
        "cmpq $0x1111, %rbx\n jne 3f\n cmpq $0x1212, %r12\n jne 3f\n"
        "cmpq $0x1313, %r13\n jne 3f\n cmpq $0x1414, %r14\n jne 3f\n"
        "cmpq $0x1515, %r15\n jne 3f\n cmpq %rsp, (%rsp)\n jne 3f\n"
        "leaq -48(%rbp), %rcx\n cmpq %rcx, %rsp\n jne 3f\n"
        "xorl %eax, %eax\n"
        "3: addq $8, %rsp\n"
        "popq %r15\n popq %r14\n popq %r13\n popq %r12\n popq %rbx\n popq %rbp\n ret\n");

static int bad;
static void expect(int ok, const char *what) {
  printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
  bad |= !ok;
}

int main(void) {
  /* the game's 15 bytes (its je after them is the near form; the stand-in's may be short) */
  static const unsigned char stock[15] = {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41,
                                          0x54, 0x53, 0x4c, 0x63, 0xce, 0x85, 0xc9};
  expect(memcmp((void *)fake_set, stock, 15) == 0, "the stand-in starts as the game's routine");
  g_filter_cfg.aniso_back = (u64)fake_set + 15;
  g_filter_cfg.aniso = 4; /* 16x */
  /* the game's trilinear default (clamp bits, depth compare 7, max LOD, filters 0x0a5), bilinear
   * with no mipmaps, point, a shadow map's (compare 3), unnormalized, already 2x, mip point,
   * min/max filter mode */
  u32 src[8][4] = {
      {0x7000 | 0x92, 0xfff000, 0x0a500000, 0},      {0x7000, 0xfff000, 0x00500000, 0},
      {0x7000, 0xfff000, 0x00000000, 0},             {0x3000, 0xfff000, 0x0a500000, 0x40000000},
      {0x7000 | 0x8000, 0xfff000, 0x0a500000, 0},    {0x7200, 0xfff000, 0x0a500123, 7},
      {0x0000, 0xfff000, 0x05500000, 0},             {0x7000 | (1u << 29), 0xfff000, 0x0a500000, 0}};
  u32 want[8][4];
  memcpy(want, src, sizeof src);
  want[0][0] = 0x7892, want[0][2] = 0x0af00000;
  want[5][0] = 0x7800, want[5][2] = 0x0af00123;
  want[6][0] = 0x0800, want[6][2] = 0x05f00000;
  u32 keep[8][4];
  memcpy(keep, src, sizeof src);
  memset(g_out, 0xee, sizeof g_out);
  int rc = call_with_magic((void *)aniso_entry, 0xabcdef, 2, 3, 8, src);
  expect(rc == 0, "registers the caller keeps, and the stack, as they were");
  expect(memcmp(g_out + 3, want, sizeof want) == 0, "8 samplers: 3 made 16x anisotropic, 5 not");
  for (int i = 0; i < 8; i++)
    if (memcmp(g_out[3 + i], want[i], 16))
      printf("    slot %d: %08x %08x %08x %08x, want %08x %08x %08x %08x\n", 3 + i, g_out[3 + i][0],
             g_out[3 + i][1], g_out[3 + i][2], g_out[3 + i][3], want[i][0], want[i][1],
             want[i][2], want[i][3]);
  expect(g_out[2][0] == 0xeeeeeeee && g_out[11][0] == 0xeeeeeeee, "only slots 3 to 10 written");
  expect(memcmp(src, keep, sizeof src) == 0, "the game's own S#s unchanged");
  expect(g_state == 0xabcdef && g_stage == 2, "the state and the stage passed on");
  expect(g_aniso_calls == 1 && g_aniso_samplers == 8 && g_aniso_changed == 3, "counted");

  /* stage -1 (sign-extended by the routine's movslq), count 0: straight to the routine */
  g_state = g_stage = 0;
  rc = call_with_magic((void *)aniso_entry, 1, (u32)-1, 0, 0, src);
  expect(rc == 0 && g_state == 1 && g_stage == (u64)-1 && g_aniso_calls == 1,
         "no samplers: the routine as it is");
  /* 17 at once: more than the copy holds, to the routine unchanged */
  u32 many[17][4];
  for (int i = 0; i < 17; i++)
    memcpy(many[i], src[0], 16);
  rc = call_with_magic((void *)aniso_entry, 1, 0, 0, 17, many);
  expect(rc == 0 && g_out[16][2] == 0x0a500000 && g_aniso_calls == 1,
         "17 samplers: passed on as they are");
  /* 4x: the 2x one goes up, no lower */
  g_filter_cfg.aniso = 2;
  rc = call_with_magic((void *)aniso_entry, 1, 0, 0, 8, src);
  expect(rc == 0 && g_out[0][0] == 0x7492 && g_out[5][0] == 0x7400, "4x");
  g_filter_cfg.aniso = 1;
  rc = call_with_magic((void *)aniso_entry, 1, 0, 0, 8, src);
  expect(rc == 0 && g_out[5][0] == 0x7200 && g_out[5][2] == 0x0a500123,
         "2x: a sampler already at 2x left as it is");
  aniso_report(0);
  printf(bad ? "FAILED\n" : "ok\n");
  return bad;
}
