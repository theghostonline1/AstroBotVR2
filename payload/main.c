/* AstroBotVR2: puts the agent into Astro Bot Rescue Mission (the PS4 game) and stays resident
 * as its controller.
 *
 * 1. Builds, on the first run, the PS VR2 libraries and the GCN reprojection shader from this
 *    console's own firmware (prepare.c).
 * 2. Waits for the game, then maps the agent (agent/build/agent.elf, embedded) into it with
 *    ptrace, applies its R_X86_64_RELATIVE relocations and resolves its imports by NID in the
 *    game's own modules.
 * 3. Reads the eboot's import relocations from the kernel's dynlib object (dynsec +0x28 symtab,
 *    +0x38 strtab, +0x48 jmprel) and points the GOT slot of every hooked NID at the agent,
 *    saving the old value in the hook's orig.
 * 4. Detaches, then relays the agent's log to klog and /data/astrobotvr2/agent.log, serves the
 *    agent's requests, and re-points GOT slots that a module load re-bound.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <elf.h>
#include <stdarg.h>
#include <stddef.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/uio.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <dirent.h>
#include <time.h>
#include <machine/reg.h>
#include <errno.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

#include <ps5/kernel.h>

#include "pt.h"

#define OUT_DIR "/data/astrobotvr2"
#include "prepare.h"
static struct gcn_file g_gcn;
static unsigned g_gcn_code[GCN_MAX_DWORDS];
static const struct astro_firmware *g_fw;
#define PAGE 0x4000
#define LOG_SIZE (256 * 1024)
#define AGENT_MAGIC 0x32524f5254534100ull

extern const uint8_t agent_elf[];
extern const uint8_t agent_elf_end[];
__asm__(".section .rodata\n.global agent_elf\n.global agent_elf_end\n.balign 16\n"
        "agent_elf:\n.incbin \"../agent/build/agent.elf\"\nagent_elf_end:\n.previous\n");

/* Layouts as in agent/agent.h, with game pointers as u64. */
struct a_import {
  uint64_t module, nid, slot;
};
struct a_hook {
  uint64_t nid, hook, orig, slot;
};
struct a_header {
  uint64_t magic;
  uint64_t imports;
  uint32_t nimports, pad0;
  uint64_t hooks;
  uint32_t nhooks, pad1;
  uint64_t shared;
  uint64_t boot;
  uint64_t vr_state; /* AGENT_MAGIC (2) and later */
  uint32_t vr_persist, pad2;
  uint64_t unbound_stub;
  uint64_t gcn; /* struct agent_gcn: the GCN reprojection shader goes here */
  uint32_t ipd_um, firmware;
};
struct a_shared_head {
  uint64_t log_wpos;
  uint32_t log_lock, boot_done, cmd, cmd_seq;
  uint64_t cmd_arg[4];
  uint32_t cmd_ack, repatch;
};
_Static_assert(sizeof(struct a_header) == 96, "agent header ABI");
_Static_assert(offsetof(struct a_header, firmware) == 92, "agent firmware field ABI");

static uint64_t g_base;    /* agent base in the game */
static uint8_t *g_mirror;  /* local copy of the agent image */
static size_t g_size;
static FILE *g_logf;
static uint64_t g_hdroff;

#define G2M(a) (g_mirror + ((uint64_t)(a) - g_base))

void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void say(const char *fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  printf("astrobotvr2: %s\n", buf);
  if (g_logf) {
    fprintf(g_logf, "astrobotvr2: %s\n", buf);
    fflush(g_logf);
  }
}

/* A PS5 notification, so a problem shows on screen and not only in agent.log. */
typedef struct {
  char unused[45];
  char message[3075];
} notify_request_t;
int sceKernelSendNotificationRequest(int device, notify_request_t *req, size_t size, int blocking);

static void notify(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void notify(const char *fmt, ...) {
  static notify_request_t req;
  memset(&req, 0, sizeof req);
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(req.message, sizeof req.message, fmt, ap);
  va_end(ap);
  say("notify: %s", req.message);
  sceKernelSendNotificationRequest(0, &req, sizeof req, 0);
}

/* The agent loads the PS5 libraries from inside the game's sandbox (/astrobotvr2/... there):
 * the game can't see /data, and giving it the real root let its level loader fail /app0 reads.
 * OUT_DIR/libs is mounted there read-only (nullfs) while they load. 1.0.0 and 1.0.1 copied them
 * into the sandbox and deleted them after: that writes into the /mnt tmpfs every sandbox shares,
 * and loading from it could panic the kernel ("recursing on non recursive lockmgr tmpfs"). */
static const char *const g_libs[] = {"libSceAgcDriver.sprx", "libSceAgc.sprx", "libSceHmd2.sprx",
                                     "libSceVrTracker2.sprx", "libSceVrHand.sprx"};
/* The game's sandbox is /mnt/sandbox/CUSA12392_NNN, usually _000; the newest one is the
 * running game's. */
static char g_sandbox_libs[96] = "/mnt/sandbox/CUSA12392_000/astrobotvr2";

static void find_sandbox(void) {
  DIR *d = opendir("/mnt/sandbox");
  struct dirent *e;
  time_t best = 0;
  if (!d)
    return;
  while ((e = readdir(d)) != NULL) {
    char path[96];
    struct stat st;
    if (strncmp(e->d_name, "CUSA12392_", 10) != 0 || strlen(e->d_name) != 13)
      continue;
    snprintf(path, sizeof path, "/mnt/sandbox/%s", e->d_name);
    if (stat(path, &st) == 0 && st.st_mtime >= best) {
      best = st.st_mtime;
      snprintf(g_sandbox_libs, sizeof g_sandbox_libs, "%s/astrobotvr2", path);
    }
  }
  closedir(d);
}
#define SANDBOX_LIBS g_sandbox_libs

static int g_libs_mounted;

static int mount_libs(void) {
  if (g_libs_mounted)
    return 0;
  if (mkdir(SANDBOX_LIBS, 0755) != 0 && errno != EEXIST) {
    say("libs: mkdir %s: errno %d", SANDBOX_LIBS, errno);
    return -1;
  }
  const char *target = OUT_DIR "/libs";
  struct iovec iov[] = {
      {(void *)"fstype", 7},  {(void *)"nullfs", 7},
      {(void *)"fspath", 7},  {(void *)SANDBOX_LIBS, strlen(SANDBOX_LIBS) + 1},
      {(void *)"target", 7},  {(void *)target, strlen(target) + 1},
  };
  if (nmount(iov, 6, MNT_RDONLY) != 0) {
    say("libs: nullfs mount of %s on %s failed: errno %d", target, SANDBOX_LIBS, errno);
    return -1;
  }
  g_libs_mounted = 1;
  say("libs: %s mounted read-only on %s", target, SANDBOX_LIBS);
  return 0;
}

/* force: the game is gone (nothing maps the libraries any more) */
static void unmount_libs(int force) {
  if (!g_libs_mounted)
    return;
  if (unmount(SANDBOX_LIBS, force ? MNT_FORCE : 0) == 0) {
    g_libs_mounted = 0;
    rmdir(SANDBOX_LIBS);
    say("libs: unmounted from %s", SANDBOX_LIBS);
  } else {
    say("libs: unmount %s%s: errno %d (kept)", SANDBOX_LIBS, force ? " (forced)" : "", errno);
  }
}

/* the agent's stage request: the library is there already through the mount (delete: nothing to
 * do) */
static void stage_lib(uint64_t i, uint64_t del) {
  if (i >= sizeof g_libs / sizeof g_libs[0] || del)
    return;
  if (mount_libs() != 0)
    return;
  char path[160];
  struct stat st;
  snprintf(path, sizeof path, "%s/%s", SANDBOX_LIBS, g_libs[i]);
  if (stat(path, &st) == 0)
    say("stage: %s (%ld bytes, through the mount)", path, (long)st.st_size);
  else
    say("stage: %s not visible: errno %d", path, errno);
}

/* ---- the eboot's import table, from the kernel's dynlib object ---- */
struct import_slot {
  char nid[16];
  uint64_t slot;
};
static struct import_slot *g_slots;
static int g_nslots;

/* eboot is handle 0. Some launch environments randomize its image base (observed
 * at 0x43be8000 on 11.60); use the loader's mapbase for code, GOT and entry alike. */
static uint64_t eboot_mapbase(pid_t pid) {
  intptr_t proc = kernel_get_proc(pid);
  uint64_t obj = 0;
  if (!proc || kernel_copyout(proc + 0x3e8, &obj, 8) != 0)
    return 0;
  for (int i = 0; obj && i < 300; ++i) {
    uint64_t o[8];
    if (kernel_copyout(obj, o, sizeof o) != 0)
      return 0;
    if (o[0x28 / 8] == 0) {
      uint64_t base = o[0x30 / 8];
      return base >= 0x10000 && (base >> 47) == 0 ? base : 0;
    }
    obj = o[0];
  }
  return 0;
}

static int read_eboot_imports(pid_t pid) {
  intptr_t proc = kernel_get_proc(pid);
  uint64_t obj = 0;
  if (!proc || kernel_copyout(proc + 0x3e8, &obj, 8) != 0)
    return -1;
  for (int i = 0; obj && i < 300; i++) {
    uint8_t o[0x180];
    if (kernel_copyout(obj, o, sizeof o) != 0)
      return -1;
    if (*(uint64_t *)&o[0x28] == 0) { /* handle 0: eboot */
      uint64_t dynsec = *(uint64_t *)&o[0x148];
      uint64_t s[0x60 / 8];
      if (kernel_copyout(dynsec, s, sizeof s) != 0)
        return -1;
      uint64_t symtab = s[5], symsz = s[6], strtab = s[7], strsz = s[8], jmprel = s[9],
               jmpsz = s[10];
      uint8_t *sym = malloc(symsz), *str = malloc(strsz + 1), *jr = malloc(jmpsz);
      if (!sym || !str || !jr || kernel_copyout(symtab, sym, symsz) ||
          kernel_copyout(strtab, str, strsz) || kernel_copyout(jmprel, jr, jmpsz))
        return -1;
      str[strsz] = 0;
      g_nslots = (int)(jmpsz / 24);
      free(g_slots);
      g_slots = calloc(g_nslots, sizeof *g_slots);
      for (int k = 0; k < g_nslots; k++) {
        Elf64_Rela *r = (Elf64_Rela *)(jr + k * 24);
        Elf64_Sym *sy = (Elf64_Sym *)(sym + ELF64_R_SYM(r->r_info) * 24);
        const char *name = (const char *)str + sy->st_name;
        size_t n = strcspn(name, "#");
        if (n > 15)
          n = 15;
        memcpy(g_slots[k].nid, name, n);
        g_slots[k].slot = *(uint64_t *)&o[0x30] + r->r_offset;
      }
      free(sym);
      free(str);
      free(jr);
      return 0;
    }
    obj = *(uint64_t *)&o[0];
  }
  return -1;
}

static uint64_t slot_of(const char *nid) {
  for (int k = 0; k < g_nslots; k++)
    if (strcmp(g_slots[k].nid, nid) == 0)
      return g_slots[k].slot;
  return 0;
}

/* ---- an agent already in the game (this payload was sent again) ----
 * /data/astrobotvr2/agent_state: "<pid> <base> <header offset> <size>". The agent keeps running
 * and this payload takes over serving it, from a copy of its image. */
static int adopt_agent(pid_t pid) {
  FILE *f = fopen(OUT_DIR "/agent_state", "r");
  if (!f)
    return -1;
  int ppid = -1;
  unsigned long base = 0, hdroff = 0, size = 0;
  int n = fscanf(f, "%d %lx %lx %lx", &ppid, &base, &hdroff, &size);
  fclose(f);
  if (n < 4 || ppid != pid || !size || size > 64 << 20 || hdroff >= size)
    return -1;
  uint64_t magic = 0;
  if (kernel_proc_copyout(pid, base + hdroff, &magic, 8) != 0 || magic != AGENT_MAGIC)
    return -1;
  g_mirror = malloc(size);
  if (!g_mirror || kernel_proc_copyout(pid, base, g_mirror, size) != 0) {
    free(g_mirror);
    g_mirror = NULL;
    return -1;
  }
  g_base = base, g_size = size, g_hdroff = hdroff;
  say("the agent is already in the game (at 0x%lx): serving it", base);
  return 0;
}

/* Import slots the trap fallback (inject_by_trap, below) points at unmapped pages. */
#define TRAP_BASE 0x2a0000ull
static const char *const k_trap_nids[] = {
    "Ud7j3+RDIBg", /* sceHmdSetupDialogUpdateStatus */
    "6lVRHMV5LY0", /* sceHmdSetupDialogGetResult */
    "q1cHNfGycLI", /* scePadRead */
    "4J2sUJmuHZQ", /* sceKernelGetProcessTime */
    "1jfXLRVzisc", /* sceKernelUsleep */
    "s-J66ar9g50", /* sceHmdInitialize315 */
    "NB1Y2kA2jCY", /* sceHmdSetupDialogInitialize */
    "NNgiV4T+akU", /* sceHmdSetupDialogOpen */
    "d2g5Ij7EUzo", /* sceHmdOpen */
    "K4KnH0QkT2c", /* sceHmdInitialize */
    "thDt9upZlp8", /* sceHmdGetDeviceInformation */
    "YndgXqQVV7c", /* scePadReadState */
};
#define NTRAPS (sizeof k_trap_nids / sizeof k_trap_nids[0])

/* see find_unresolved */
static uint64_t g_unresolved;

static int trap_index(uint64_t rip) {
  if (rip < TRAP_BASE || (rip - TRAP_BASE) % 0x1000 || (rip - TRAP_BASE) / 0x1000 >= NTRAPS)
    return -1;
  return (int)((rip - TRAP_BASE) / 0x1000);
}

/* Call fn(a0) on the stopped thread: a fresh stack 1 KiB below the red zone, returning to
 * address 0, where the fault stops it again; then the thread's registers are put back. */
static long call_in_game(pid_t pid, uint64_t fn, uint64_t a0) {
  struct reg bak, r;
  if (pt_getregs(pid, &bak) != 0)
    return -1;
  r = bak;
  uint64_t sp = ((bak.r_rsp - 1024) & ~(uint64_t)0xf) - 8, zero = 0;
  if (pt_copyin(pid, &zero, sp, 8) != 0)
    return -1;
  r.r_rsp = sp;
  r.r_rip = fn;
  r.r_rdi = a0;
  if (pt_setregs(pid, &r) != 0)
    return -1;
  long ret = -1;
  for (int i = 0; i < 50; i++) {
    if (pt_continue(pid, 0) != 0)
      break;
    int st = 0, waited = 0;
    for (; waited < 3000; waited++) {
      pid_t w = waitpid(pid, &st, WNOHANG);
      if (w == pid)
        break;
      usleep(1000);
    }
    if (waited >= 3000) {
      say("call_in_game: no return after 3 s");
      kill(pid, SIGSTOP);
      waitpid(pid, &st, 0);
      break;
    }
    if (!WIFSTOPPED(st))
      break;
    pt_getregs(pid, &r);
    if (r.r_rip == 0) {
      ret = r.r_rax;
      break;
    }
    say("call_in_game: stop with signal %d at 0x%lx, continuing", WSTOPSIG(st), (long)r.r_rip);
  }
  pt_setregs(pid, &bak);
  return ret;
}

/* ---- loading ---- */
static int load_agent(pid_t pid) {
  const Elf64_Ehdr *eh = (const Elf64_Ehdr *)agent_elf;
  const Elf64_Phdr *ph = (const Elf64_Phdr *)(agent_elf + eh->e_phoff);
  const Elf64_Shdr *sh = (const Elf64_Shdr *)(agent_elf + eh->e_shoff);
  uint64_t lo = ~0ull, hi = 0;
  for (int i = 0; i < eh->e_phnum; i++) {
    if (ph[i].p_type != PT_LOAD)
      continue;
    if (ph[i].p_vaddr < lo)
      lo = ph[i].p_vaddr;
    if (ph[i].p_vaddr + ph[i].p_memsz > hi)
      hi = ph[i].p_vaddr + ph[i].p_memsz;
  }
  lo &= ~(uint64_t)(PAGE - 1);
  g_size = (hi - lo + PAGE - 1) & ~(uint64_t)(PAGE - 1);
  g_mirror = calloc(1, g_size);
  if (!g_mirror)
    return -1;
  intptr_t base = pt_mmap(pid, 0, g_size, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
  if (base == -1 || base == 0) {
    pt_perror(pid, "pt_mmap");
    return -1;
  }
  g_base = base;
  say("agent: %zu bytes at 0x%lx in pid %d", g_size, (long)g_base, pid);
  for (int i = 0; i < eh->e_phnum; i++)
    if (ph[i].p_type == PT_LOAD && ph[i].p_filesz)
      memcpy(g_mirror + ph[i].p_vaddr - lo, agent_elf + ph[i].p_offset, ph[i].p_filesz);
  int nrel = 0;
  for (int i = 0; i < eh->e_shnum; i++) {
    if (sh[i].sh_type != SHT_RELA)
      continue;
    const Elf64_Rela *r = (const Elf64_Rela *)(agent_elf + sh[i].sh_offset);
    for (size_t j = 0; j < sh[i].sh_size / sizeof *r; j++) {
      if (ELF64_R_TYPE(r[j].r_info) != R_X86_64_RELATIVE) {
        say("agent: unsupported relocation type %lu", (unsigned long)ELF64_R_TYPE(r[j].r_info));
        return -1;
      }
      *(uint64_t *)(g_mirror + r[j].r_offset - lo) = g_base + r[j].r_addend;
      nrel++;
    }
  }
  /* astro_hdr from the symbol table */
  uint64_t hdr_va = 0;
  for (int i = 0; i < eh->e_shnum && !hdr_va; i++) {
    if (sh[i].sh_type != SHT_SYMTAB)
      continue;
    const Elf64_Sym *sy = (const Elf64_Sym *)(agent_elf + sh[i].sh_offset);
    const char *str = (const char *)(agent_elf + sh[sh[i].sh_link].sh_offset);
    for (size_t j = 0; j < sh[i].sh_size / sizeof *sy; j++)
      if (strcmp(str + sy[j].st_name, "astro_hdr") == 0)
        hdr_va = sy[j].st_value;
  }
  struct a_header *hdr = (struct a_header *)(g_mirror + hdr_va - lo);
  g_hdroff = hdr_va - lo;
  if (!hdr_va || hdr->magic != AGENT_MAGIC) {
    say("agent: no header");
    return -1;
  }
  hdr->firmware = g_fw->version;
  say("agent: %d relocations, header at +0x%lx, %u imports", nrel, (long)hdr_va, hdr->nimports);
  FILE *ipd = fopen(OUT_DIR "/ipd", "r");
  if (ipd) {
    unsigned um = 0;
    if (fscanf(ipd, "%u", &um) == 1 && um >= 50000 && um <= 80000)
      hdr->ipd_um = um;
    fclose(ipd);
  }
  if (hdr->gcn && g_gcn.magic == GCN_MAGIC) {
    uint32_t *dst = (uint32_t *)G2M(hdr->gcn);
    dst[0] = g_gcn.magic, dst[1] = g_gcn.dwords, dst[2] = g_gcn.rsrc1_vgprs,
    dst[3] = g_gcn.rsrc1_sgprs;
    memcpy(dst + 4, g_gcn_code, g_gcn.dwords * 4);
  }

  /* imports */
  struct a_import *imp = (struct a_import *)G2M(hdr->imports);
  int bad = 0, late = 0;
  for (uint32_t i = 0; i < hdr->nimports; i++) {
    const char *mod = (const char *)G2M(imp[i].module);
    const char *nid = (const char *)G2M(imp[i].nid);
    uint32_t h;
    uint64_t addr = 0;
    if (kernel_dynlib_handle(pid, mod, &h) != 0) {
      late++; /* a PS5 library the agent loads later (CMD_RESOLVE) */
    } else if (!(addr = kernel_dynlib_resolve(pid, h, nid))) {
      say("agent: import %s %s not found", mod, nid);
      bad++;
    }
    *(uint64_t *)G2M(imp[i].slot) = addr;
  }

  /* hooks */
  if (read_eboot_imports(pid) != 0) {
    say("agent: can't read the eboot's imports");
    return -1;
  }
  struct a_hook *hk = (struct a_hook *)G2M(hdr->hooks);
  int nhooks = 0, nfound = 0;
  for (; hk[nhooks].nid; nhooks++) {
    const char *nid = (const char *)G2M(hk[nhooks].nid);
    uint64_t slot = slot_of(nid);
    hk[nhooks].slot = slot;
    if (!slot) {
      say("agent: hook %s: not imported by the game", nid);
      continue;
    }
    uint64_t cur = 0;
    pt_copyout(pid, slot, &cur, 8);
    *(uint64_t *)G2M(hk[nhooks].orig) = cur;
    nfound++;
  }
  say("agent: %d of %d hooks found in %d import slots; %d imports missing, %d resolved later",
      nfound, nhooks, g_nslots, bad, late);

  /* copy in, protect, patch */
  if (pt_copyin(pid, g_mirror, g_base, g_size) != 0) {
    say("agent: copyin failed");
    return -1;
  }
  /* Same order as hbldr's elfldr: kernel_mprotect sets a whole VM map entry, so every
   * segment is (re)protected in turn, and pt_mprotect on the others splits the entry. */
  for (int i = 0; i < eh->e_phnum; i++) {
    if (ph[i].p_type != PT_LOAD || ph[i].p_memsz == 0)
      continue;
    uint64_t a = (g_base + ph[i].p_vaddr - lo) & ~(uint64_t)(PAGE - 1);
    uint64_t e = (g_base + ph[i].p_vaddr - lo + ph[i].p_memsz + PAGE - 1) & ~(uint64_t)(PAGE - 1);
    int prot = ((ph[i].p_flags & PF_R) ? PROT_READ : 0) | ((ph[i].p_flags & PF_W) ? PROT_WRITE : 0) |
               ((ph[i].p_flags & PF_X) ? PROT_EXEC : 0);
    int r = (ph[i].p_flags & PF_X) ? kernel_mprotect(pid, a, e - a, prot)
                                   : pt_mprotect(pid, a, e - a, prot);
    if (r != 0) {
      say("agent: protect 0x%lx-0x%lx 0x%x failed", (long)a, (long)e, prot);
      return -1;
    }
  }
  for (int i = 0; i < nhooks; i++) {
    if (!hk[i].slot)
      continue;
    if (pt_copyin(pid, &hk[i].hook, hk[i].slot, 8) != 0)
      say("agent: patching slot 0x%lx failed", (long)hk[i].slot);
  }
  if (hdr->boot) {
    long r = call_in_game(pid, hdr->boot, 0);
    say("agent: boot() -> %ld", r);
  }
  return 0;
}

/* Resolve every import slot that is still zero whose module is loaded now (modules the agent
 * loaded itself, and the game's own loaded later). */
static int resolve_missing(pid_t pid) {
  struct a_header *hdr = NULL;
  for (uint64_t off = 0; off + sizeof *hdr <= g_size; off += 8)
    if (*(uint64_t *)(g_mirror + off) == AGENT_MAGIC) {
      hdr = (struct a_header *)(g_mirror + off);
      break;
    }
  if (!hdr)
    return -1;
  struct a_import *imp = (struct a_import *)G2M(hdr->imports);
  int n = 0;
  for (uint32_t i = 0; i < hdr->nimports; i++) {
    uint64_t cur = 0;
    kernel_proc_copyout(pid, imp[i].slot, &cur, 8);
    if (cur)
      continue;
    const char *mod = (const char *)G2M(imp[i].module);
    const char *nid = (const char *)G2M(imp[i].nid);
    uint32_t h;
    uint64_t addr = 0;
    if (kernel_dynlib_handle(pid, mod, &h) != 0)
      continue; /* its module isn't loaded yet: a later request gets it */
    if (!(addr = kernel_dynlib_resolve(pid, h, nid))) {
      say("late import %s %s not found", mod, nid);
      continue;
    }
    kernel_proc_copyin(pid, &addr, imp[i].slot, 8);
    n++;
  }
  return n;
}

/* ---- imports of the modules the agent loaded ---- */
static int stub_unbound(pid_t pid, const uint64_t handles[4], uint64_t stub) {
  intptr_t proc = kernel_get_proc(pid);
  uint64_t obj = 0;
  int patched = 0;
  kernel_copyout(proc + 0x3e8, &obj, 8);
  for (int n = 0; obj && n < 400; n++) {
    uint8_t o[0x180];
    if (kernel_copyout(obj, o, sizeof o) != 0)
      break;
    uint64_t next = *(uint64_t *)&o[0], handle = *(uint64_t *)&o[0x28],
             mapbase = *(uint64_t *)&o[0x30], dynsec = *(uint64_t *)&o[0x148];
    int want = 0;
    for (int i = 0; i < 4; i++)
      want |= handles[i] && handles[i] == handle;
    uint64_t s[0x60 / 8];
    if (want && (dynsec >> 48) == 0xffff && kernel_copyout(dynsec, s, sizeof s) == 0) {
      uint64_t symsz = s[6], strsz = s[8], jmpsz = s[10];
      uint8_t *sym = malloc(symsz), *str = malloc(strsz + 1), *jr = malloc(jmpsz);
      if (sym && str && jr && !kernel_copyout(s[5], sym, symsz) &&
          !kernel_copyout(s[7], str, strsz) && !kernel_copyout(s[9], jr, jmpsz)) {
        str[strsz] = 0;
        for (uint64_t k = 0; k + 24 <= jmpsz; k += 24) {
          uint64_t off = *(uint64_t *)(jr + k), info = *(uint64_t *)(jr + k + 8), cur = 0;
          uint64_t slot = mapbase + off;
          if (kernel_proc_copyout(pid, slot, &cur, 8) != 0)
            continue;
          if (cur >= 0x10000 && (cur >> 47) == 0)
            continue;
          const char *name = (const char *)str + *(uint32_t *)(sym + (info >> 32) * 24);
          kernel_proc_copyin(pid, &stub, slot, 8);
          if (patched++ < 40)
            say("stub: module %lu import %s (was 0x%lx)", (unsigned long)handle, name,
                (unsigned long)cur);
        }
      }
      free(sym);
      free(str);
      free(jr);
    }
    obj = next;
  }
  return patched;
}

/* Point module `handle`'s import slot(s) for `nid` at `value`. */
static int override_import(pid_t pid, uint64_t handle, const char *nid, uint64_t value) {
  intptr_t proc = kernel_get_proc(pid);
  uint64_t obj = 0;
  int patched = 0;
  kernel_copyout(proc + 0x3e8, &obj, 8);
  for (int n = 0; obj && n < 400; n++) {
    uint8_t o[0x180];
    if (kernel_copyout(obj, o, sizeof o) != 0)
      break;
    uint64_t next = *(uint64_t *)&o[0], dynsec = *(uint64_t *)&o[0x148];
    uint64_t s[0x60 / 8];
    if (*(uint64_t *)&o[0x28] == handle && (dynsec >> 48) == 0xffff &&
        kernel_copyout(dynsec, s, sizeof s) == 0) {
      uint64_t mapbase = *(uint64_t *)&o[0x30], symsz = s[6], strsz = s[8], jmpsz = s[10];
      uint8_t *sym = malloc(symsz), *str = malloc(strsz + 1), *jr = malloc(jmpsz);
      if (sym && str && jr && !kernel_copyout(s[5], sym, symsz) &&
          !kernel_copyout(s[7], str, strsz) && !kernel_copyout(s[9], jr, jmpsz)) {
        str[strsz] = 0;
        size_t nl = strlen(nid);
        for (uint64_t k = 0; k + 24 <= jmpsz; k += 24) {
          uint64_t off = *(uint64_t *)(jr + k), info = *(uint64_t *)(jr + k + 8);
          const char *name = (const char *)str + *(uint32_t *)(sym + (info >> 32) * 24);
          if (strncmp(name, nid, nl) != 0 || (name[nl] && name[nl] != '#'))
            continue;
          kernel_proc_copyin(pid, &value, mapbase + off, 8);
          patched++;
        }
      }
      free(sym);
      free(str);
      free(jr);
    }
    obj = next;
  }
  say("override: module %lu import %s -> 0x%lx (%d slots)", (unsigned long)handle, nid,
      (unsigned long)value, patched);
  return patched;
}

static struct a_header *mirror_header(void) {
  for (uint64_t off = 0; off + sizeof(struct a_header) <= g_size; off += 8)
    if (*(uint64_t *)(g_mirror + off) == AGENT_MAGIC)
      return (struct a_header *)(g_mirror + off);
  return NULL;
}

/* Re-point slots that something re-bound (a module load). */
static void repatch(pid_t pid) {
  struct a_header *hdr = NULL;
  /* the header address in the mirror never moves */
  for (uint64_t off = 0; off + sizeof *hdr <= g_size; off += 8) {
    if (*(uint64_t *)(g_mirror + off) == AGENT_MAGIC) {
      hdr = (struct a_header *)(g_mirror + off);
      break;
    }
  }
  if (!hdr)
    return;
  struct a_hook *hk = (struct a_hook *)G2M(hdr->hooks);
  for (int i = 0; hk[i].nid; i++) {
    if (!hk[i].slot)
      continue;
    uint64_t cur = 0;
    if (kernel_proc_copyout(pid, hk[i].slot, &cur, 8) != 0 || cur == hk[i].hook)
      continue;
    /* keep the newly bound function as the original (orig is a game address) */
    kernel_proc_copyin(pid, &cur, hk[i].orig, 8);
    *(uint64_t *)G2M(hk[i].orig) = cur;
    kernel_proc_copyin(pid, &hk[i].hook, hk[i].slot, 8);
    say("repatched %s (was 0x%lx)", (const char *)G2M(hk[i].nid), (long)cur);
  }
}

/* ---- one instance at a time: a newer injector asks the running one to leave ---- */
#define CTL_PORT 9087
static int g_ctl = -1;

static int ctl_open(void) {
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_port = htons(CTL_PORT);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  for (int i = 0; i < 100; i++) {
    int s = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind(s, (struct sockaddr *)&a, sizeof a) == 0 && listen(s, 4) == 0) {
      fcntl(s, F_SETFL, O_NONBLOCK);
      return s;
    }
    close(s);
    if (i == 0) { /* an older injector holds the port: ask it to quit */
      int c = socket(AF_INET, SOCK_STREAM, 0);
      if (connect(c, (struct sockaddr *)&a, sizeof a) == 0)
        write(c, "quit\n", 5);
      close(c);
    }
    usleep(100000);
  }
  return -1;
}

/* A newer injector wants the console: only asked where leaving is safe (not ptrace-attached). */
static int ctl_quit_requested(void) {
  if (g_ctl < 0)
    return 0;
  int c = accept(g_ctl, NULL, NULL);
  if (c < 0)
    return 0;
  close(c);
  return 1;
}

static const uint8_t k_recentre_100[9] = {0x40, 0x0f, 0xb6, 0xc6, 0xff, 0xc0, 0x89, 0x07, 0xc3};

int sceKernelGetAppInfo(int pid, void *info);

/* A value from a param.sfo (string entries only). */
static int sfo_get(const uint8_t *sfo, size_t size, const char *key, char *out, size_t outsz) {
  if (size < 20 || memcmp(sfo, "\0PSF", 4) != 0)
    return -1;
  uint32_t keys = *(const uint32_t *)(sfo + 8), data = *(const uint32_t *)(sfo + 12);
  uint32_t n = *(const uint32_t *)(sfo + 16);
  for (uint32_t i = 0; i < n && 20 + i * 16 + 16 <= size; i++) {
    const uint8_t *e = sfo + 20 + i * 16;
    uint32_t koff = keys + *(const uint16_t *)e, len = *(const uint32_t *)(e + 4);
    uint32_t doff = data + *(const uint32_t *)(e + 12);
    if (koff >= size || doff + len > size || strncmp((const char *)sfo + koff, key, size - koff))
      continue;
    if (len >= outsz)
      len = outsz - 1;
    memcpy(out, sfo + doff, len);
    out[len] = 0;
    return 0;
  }
  return -1;
}

/* Another Astro Bot Rescue Mission (another region or version) is told about on screen once,
 * as the payload otherwise just waits. Checked a few seconds after it starts, when its image is
 * certainly in place. */
static void check_other_astro(pid_t pid) {
  static pid_t seen[8];
  static time_t first[8];
  static unsigned next;
  time_t now = time(NULL);
  unsigned k;
  for (k = 0; k < 8 && seen[k] != pid; k++)
    ;
  if (k == 8) {
    k = next++ % 8;
    seen[k] = pid, first[k] = now;
    return;
  }
  if (first[k] == 0 || now - first[k] < 3)
    return;
  first[k] = 0; /* checked */
  uint8_t info[0x80];
  memset(info, 0, sizeof info);
  if (sceKernelGetAppInfo(pid, info) != 0)
    return;
  char tid[10], path[96], title[128] = "", ver[16] = "?";
  memcpy(tid, info + 0x10, 9);
  tid[9] = 0;
  snprintf(path, sizeof path, "/system_data/priv/appmeta/%s/param.sfo", tid);
  static uint8_t sfo[16384];
  FILE *f = fopen(path, "rb");
  size_t n = f ? fread(sfo, 1, sizeof sfo, f) : 0;
  if (f)
    fclose(f);
  sfo_get(sfo, n, "TITLE", title, sizeof title);
  sfo_get(sfo, n, "APP_VER", ver, sizeof ver);
  if (!strcasestr(title, "astro bot"))
    return;
  uint8_t code[9] = {0};
  uint64_t base = eboot_mapbase(pid);
  if (!base || kernel_proc_copyout(pid, base + 0xc48320, code, sizeof code) != 0)
    return;
  say("%s (%s, version %s) is not the build this payload knows: code %02x %02x %02x %02x", title,
      tid, ver, code[0], code[1], code[2], code[3]);
  const char *v = ver[0] == '0' && ver[1] ? ver + 1 : ver; /* "01.00" -> "1.00" */
  if (strcmp(tid, "CUSA12392") != 0)
    notify("AstroBotVR2: this Astro Bot is %s version %s. Only CUSA12392 (EU) version 1.00 "
           "works for now.", tid, v);
  else if (strcmp(v, "1.00") != 0)
    notify("AstroBotVR2: this Astro Bot is version %s. Only version 1.00 works for now.", v);
  else
    notify("AstroBotVR2: this copy of Astro Bot 1.00 is a build it doesn't know. Please report "
           "it with " OUT_DIR "/agent.log.");
}

/* Astro Bot 1.00: an eboot.bin whose image holds the tracking manager's SetRecentre code at
 * offset 0xc48320 (AstroQuest's build check). Nothing else of the game is needed yet, so this
 * matches from the first instructions on, before the game can open its setup dialog. */
static pid_t find_astro(pid_t skip) {
  int mib[4] = {1, 14, 8, 0};
  size_t size = 0;
  pid_t found = -1;
  if (sysctl(mib, 4, NULL, &size, NULL, 0) != 0)
    return -1;
  uint8_t *buf = malloc(size);
  if (!buf || sysctl(mib, 4, buf, &size, NULL, 0) != 0) {
    free(buf);
    return -1;
  }
  for (uint8_t *p = buf; p < buf + size;) {
    int structsize = *(int *)p;
    pid_t pid = *(pid_t *)&p[72];
    const char *name = (const char *)&p[447];
    if (structsize <= 0)
      break;
    p += structsize;
    uint8_t code[9];
    if (pid == skip || strcmp(name, "eboot.bin") != 0)
      continue;
    uint64_t base = eboot_mapbase(pid);
    if (base && kernel_proc_copyout(pid, base + 0xc48320, code, sizeof code) == 0 &&
        memcmp(code, k_recentre_100, sizeof code) == 0)
      found = pid;
    else
      check_other_astro(pid);
  }
  free(buf);
  return found;
}

/* The system's AV control service lets an app switch the output to VR only when its app info
 * carries attribute3 bit 0x400 (PS VR2), which a PS4 title never has. The kernel keeps the app
 * info in the process record (proc+0x460 on FW 13.60): it is found by its contents and the bit
 * is set there, so the service sees a PS VR2 app. */
static void mark_vr2_app(pid_t pid) {
  uint8_t info[0x80];
  static uint8_t pr[0x1000];
  memset(info, 0, sizeof info);
  if (sceKernelGetAppInfo(pid, info) != 0) {
    say("appinfo: GetAppInfo failed");
    return;
  }
  intptr_t proc = kernel_get_proc(pid);
  if (!proc || kernel_copyout(proc, pr, sizeof pr) != 0)
    return;
  int at = -1, hits = 0;
  for (int off = 0x20; off + 0x30 <= (int)sizeof pr; off += 4)
    if (!memcmp(pr + off, info + 0x20, 0x30))
      at = off - 0x20, hits++;
  if (hits != 1) {
    say("appinfo: %d matches in the process record, not marked", hits);
    return;
  }
  uint32_t attr3 = *(uint32_t *)(pr + at + 0x4c), want = attr3 | 0x400;
  if (want != attr3)
    kernel_copyin(&want, proc + at + 0x4c, 4);
  memset(info, 0, sizeof info);
  sceKernelGetAppInfo(pid, info);
  say("appinfo: at proc+0x%x, attribute3 0x%x -> 0x%x", at, attr3, *(uint32_t *)(info + 0x4c));
}

static int game_alive(pid_t pid, intptr_t proc) {
  return kill(pid, 0) == 0 && kernel_get_proc(pid) == proc;
}

/* The AV control service (SceSysAvControl.elf, image at VA 0x400000) refuses the PS VR2 output
 * for a PS4 (BC) title in two places. Both are patched while Astro Bot runs and restored when the
 * game ends or this injector exits. Addresses below are FW 13.60's; each firmware profile
 * (common/firmware.h) carries its own sites and original bytes, checked before patching.
 * 1. Its layout handler rejects the VR layout ("param.json does not have flags") by one branch,
 *    `je 0x41749e` at 0x41739b: replaced by a 6-byte NOP so it falls through to the accept path.
 * 2. checkVideoModeForChangeOutput (0x431e70) then refuses the VR video mode (res 0xe1ffffff,
 *    2040p 119.88 Hz) against the app's capability flags (AvManager:5387, 0x802a000e). After its
 *    "is this mode valid at all" check, `xor eax,eax; jmp 0x431f64` at 0x431ed8 returns 0. */
#define k_av_sites (g_fw->av)
#define AV_NSITES 2u
static pid_t g_av_pid = -1;
static int g_av_patched;

static pid_t find_proc(const char *name) {
  int mib[4] = {1, 14, 8, 0};
  size_t size = 0;
  pid_t found = -1;
  if (sysctl(mib, 4, NULL, &size, NULL, 0) != 0)
    return -1;
  uint8_t *buf = malloc(size);
  if (!buf || sysctl(mib, 4, buf, &size, NULL, 0) != 0) {
    free(buf);
    return -1;
  }
  for (uint8_t *p = buf; p < buf + size;) {
    int structsize = *(int *)p;
    pid_t pid = *(pid_t *)&p[72];
    const char *n = (const char *)&p[447];
    if (structsize <= 0)
      break;
    p += structsize;
    if (strcmp(n, name) == 0)
      found = pid;
  }
  free(buf);
  return found;
}

static void patch_av_service(void) {
  if (g_av_patched)
    return;
  g_av_pid = find_proc("SceSysAvControl.elf");
  if (g_av_pid < 0) {
    say("avservice: not found");
    return;
  }
  /* all sites must hold the expected bytes (or our patch, after a crash) before any is written */
  for (unsigned i = 0; i < AV_NSITES; i++) {
    const struct av_site *t = &k_av_sites[i];
    uint8_t cur[8];
    if (kernel_proc_copyout(g_av_pid, t->va, cur, t->len) != 0) {
      say("avservice: read 0x%lx failed", (unsigned long)t->va);
      return;
    }
    if (memcmp(cur, t->orig, t->len) != 0 && memcmp(cur, t->patch, t->len) != 0) {
      say("avservice: 0x%lx holds unexpected bytes (%02x %02x %02x ...) - not patching",
          (unsigned long)t->va, cur[0], cur[1], cur[2]);
      return;
    }
  }
  for (unsigned i = 0; i < AV_NSITES; i++)
    kernel_proc_copyin(g_av_pid, k_av_sites[i].patch, k_av_sites[i].va, k_av_sites[i].len);
  g_av_patched = 1;
  say("avservice: pid %d VR layout and output-mode gates opened", g_av_pid);
}

/* FW 11.40/11.60 (av_record): the AV service builds its per-app record (pid, appid, flags; 12 bytes) once, at
 * launch, before attribute3 is marked above, so it sees a PS VR1 title (flag 0x200000, no 0x10)
 * and keeps the headset in the cinematic USB layout. Once the game runs, the record for its pid
 * is found in the service's writable memory and changed to a PS VR2 title: 0x200000 cleared,
 * 0x10 set (the two bits that differ from a native PS VR2 title's record, besides an unrelated
 * SDK-version bit). Only that one record is touched and it disappears with the app. The service
 * is not patched for this and nothing is persisted. Returns 1 once a record was changed. */
#define AVREC_VR1 0x200000u
#define AVREC_VR2 0x10u
static int g_avrec_done;

#define AVREC_MAX 2 /* the service keeps two copies of the record (its data and its heap) */

static int av_mark_vr2_record(pid_t game) {
  /* On FW 13.60 marking attribute3 is enough, so its record is left alone. */
  if (g_avrec_done || g_av_pid < 0 || !g_fw->av_record)
    return g_avrec_done;
  struct {
    uint64_t va;
    uint32_t appid, flags;
  } cand[AVREC_MAX + 1];
  int mib[4] = {1, 14, 32, g_av_pid}; /* KERN_PROC_VMMAP */
  size_t size = 0;
  if (sysctl(mib, 4, NULL, &size, NULL, 0) != 0 || !size) {
    say("avrecord: vmmap query failed (errno %d)", errno);
    return 0;
  }
  size += size / 4;
  uint8_t *map = malloc(size);
  static uint8_t chunk[0x100000 + 16];
  if (!map || sysctl(mib, 4, map, &size, NULL, 0) != 0) {
    free(map);
    say("avrecord: vmmap read failed (errno %d)", errno);
    return 0;
  }
  int hits = 0;
  unsigned long scanned = 0;
  for (uint8_t *e = map; e + 64 <= map + size;) {
    int es = *(int *)e;
    if (es <= 0)
      break;
    uint64_t start = *(uint64_t *)(e + 8), end = *(uint64_t *)(e + 16);
    int prot = *(int *)(e + 56);
    e += es;
    if ((prot & 3) != 3 || end <= start || end - start > 0x10000000 || scanned > 0x20000000)
      continue;
    for (uint64_t a = start; a < end; a += 0x100000) {
      size_t n = end - a > 0x100000 ? 0x100000 : (size_t)(end - a);
      size_t rd = n + 16 < end - a ? n + 16 : (size_t)(end - a);
      if (kernel_proc_copyout(g_av_pid, a, chunk, rd) != 0)
        continue;
      scanned += n;
      for (size_t o = 0; o + 12 <= rd && o < n; o += 4) {
        uint32_t pid = *(uint32_t *)(chunk + o), fl = *(uint32_t *)(chunk + o + 8);
        if (pid != (uint32_t)game || (fl & 0x2e0000) != 0x2e0000 || !(fl & AVREC_VR1) ||
            (fl & AVREC_VR2))
          continue;
        if (hits <= AVREC_MAX)
          cand[hits].va = a + o + 8, cand[hits].appid = *(uint32_t *)(chunk + o + 4),
          cand[hits].flags = fl;
        hits++;
      }
    }
  }
  free(map);
  if (!hits) {
    say("avrecord: no record for pid %d in %lu bytes", game, scanned);
    return 0;
  }
  /* Nothing is written unless every match is the same app's record: a stray match elsewhere in
   * the service would otherwise be corrupted. */
  int same = hits <= AVREC_MAX;
  for (int i = 1; same && i < hits; i++)
    same = cand[i].appid == cand[0].appid && cand[i].flags == cand[0].flags;
  if (!same) {
    say("avrecord: %d candidate records for pid %d disagree or are too many, not changed", hits,
        game);
    g_avrec_done = 1; /* don't rescan: the result would be the same */
    return 0;
  }
  for (int i = 0; i < hits; i++) {
    uint32_t want = (cand[i].flags & ~AVREC_VR1) | AVREC_VR2, back = 0;
    kernel_proc_copyin(g_av_pid, &want, cand[i].va, 4);
    kernel_proc_copyout(g_av_pid, cand[i].va, &back, 4);
    say("avrecord: pid %d record at 0x%lx (appid 0x%x): flags 0x%x -> 0x%x", game,
        (unsigned long)(cand[i].va - 8), cand[i].appid, cand[i].flags, back);
  }
  g_avrec_done = 1;
  return 1;
}

static void restore_av_service(void) {
  g_avrec_done = 0;
  if (!g_av_patched || g_av_pid < 0)
    return;
  if (kill(g_av_pid, 0) != 0) {
    g_av_patched = 0;
    return;
  }
  for (unsigned i = 0; i < AV_NSITES; i++)
    kernel_proc_copyin(g_av_pid, k_av_sites[i].orig, k_av_sites[i].va, k_av_sites[i].len);
  say("avservice: gates restored");
  g_av_patched = 0;
}

static void reset_game_state(void) {
  free(g_mirror);
  g_mirror = NULL;
  free(g_slots);
  g_slots = NULL;
  g_nslots = 0;
  g_base = g_size = g_hdroff = 0;
  pt_tid = 0;
}

/* ---- when no thread is in game code: traps ----
 * Once the game has opened the PS VR setup dialog (if the agent wasn't in yet), its threads wait
 * in system calls and an attach doesn't catch one in game code. The eboot's import slots of
 * functions the game calls every frame, and of its first PS VR calls, are then pointed at
 * unmapped addresses and the game runs on: the first such call faults on its trap, which stops
 * that thread in user mode at a call boundary in game code, as the agent's mapping and boot
 * call need. Then every slot is put back, and each thread at a trap goes on to what its slot
 * now holds (the agent's hook, or the original function). */
static void move_off_traps(pid_t pid, const uint64_t *slot, const uint64_t *orig) {
  lwpid_t lwps[512];
  int n = pt_lwps(pid, lwps, 512);
  pid_t keep = pt_tid;
  for (int i = 0; i < n; i++) {
    struct reg r;
    int k;
    pt_tid = lwps[i];
    if (pt_getregs(pid, &r) == 0 && (k = trap_index(r.r_rip)) >= 0 && slot[k]) {
      /* on to what the slot holds now: the agent's hook once the agent is in, so the call that
       * fired (often the game's first PS VR call) is answered by the agent */
      uint64_t now = 0;
      if (pt_copyout(pid, slot[k], &now, 8) != 0 || trap_index(now) >= 0 || !now)
        now = orig[k];
      r.r_rip = now;
      pt_setregs(pid, &r);
    }
  }
  pt_tid = keep;
}

/* A thread that took a trap at the same time as the one that fired still has its SIGSEGV
 * queued; delivered after the detach, it would kill the game (rel4: the fault address a trap,
 * the thread long since moved on). Let the game run traced for a moment and drop every fault on
 * a trap page; other signals go through. Returns with the game stopped, ready to detach. */
static void drop_trap_faults(pid_t pid, const uint64_t *slot, const uint64_t *orig) {
  int pass = 0, stopping = 0;
  for (int round = 0; round < 64; round++) {
    pt_tid = 0;
    if (pt_continue(pid, pass) != 0)
      return;
    pass = 0;
    int st = 0;
    pid_t w = 0;
    for (int t = 0; !stopping && t < 200 && (w = waitpid(pid, &st, WNOHANG)) == 0; t++)
      usleep(1000);
    if (w == 0) { /* quiet for 200 ms: stop it to detach */
      kill(pid, SIGSTOP);
      stopping = 1;
      w = waitpid(pid, &st, 0);
    }
    if (w != pid || !WIFSTOPPED(st))
      return;
    int sig = WSTOPSIG(st);
    uint64_t addr = 0;
    if (sig == SIGSEGV && pt_event_siginfo(pid, &addr) == SIGSEGV && trap_index(addr) >= 0) {
      say("trap: dropped a queued fault on the %s trap", k_trap_nids[trap_index(addr)]);
      move_off_traps(pid, slot, orig);
      continue;
    }
    if (sig == SIGSTOP) {
      if (stopping)
        return;
      continue; /* the system's own stops */
    }
    pass = sig;
  }
}

/* Puts back the slots that still hold their trap. One the dynamic linker filled in meanwhile (its
 * module loaded while the traps were armed) is left as it is: the value saved when arming is the
 * "not resolved" stub then, and writing it back crashes the game (PRX_NOT_RESOLVED_FUNCTION). */
static void put_slots_back(pid_t pid, const uint64_t *slot, const uint64_t *orig, int stopped) {
  for (unsigned i = 0; i < NTRAPS; i++) {
    uint64_t now = 0, trap = TRAP_BASE + i * 0x1000;
    if (!slot[i])
      continue;
    if (stopped ? pt_copyout(pid, slot[i], &now, 8) != 0
                : kernel_proc_copyout(pid, slot[i], &now, 8) != 0)
      continue;
    if (now != trap)
      continue;
    if (stopped)
      pt_copyin(pid, &orig[i], slot[i], 8);
    else
      kernel_proc_copyin(pid, &orig[i], slot[i], 8);
  }
}

/* The game is attached and stopped. 0 = agent loaded, -1 = no trap fired in 20 s or the load
 * failed, -3 = the game ended. Leaves the game stopped (unless it ended). */
static int inject_by_trap(pid_t pid) {
  uint64_t slot[NTRAPS], orig[NTRAPS];
  int armed = 0;
  for (unsigned i = 0; i < NTRAPS; i++) {
    uint64_t trap = TRAP_BASE + i * 0x1000;
    slot[i] = slot_of(k_trap_nids[i]);
    orig[i] = 0;
    if (!slot[i] || pt_copyout(pid, slot[i], &orig[i], 8) != 0 ||
        (g_unresolved && orig[i] == g_unresolved) || /* its module isn't loaded yet */
        pt_copyin(pid, &trap, slot[i], 8) != 0) {
      slot[i] = 0;
      continue;
    }
    armed++;
  }
  say("trap: %d import slots armed (unresolved stub 0x%lx)", armed, (long)g_unresolved);
  int sig = 0, hit = -1, st = 0;
  for (int waited = 0; hit < 0;) {
    pt_tid = 0;
    if (pt_continue(pid, sig) != 0)
      break;
    pid_t w = 0;
    for (; waited < 20000; waited++) {
      if ((w = waitpid(pid, &st, WNOHANG)) == -1 && errno == EINTR)
        w = 0; /* a signal to this payload, not the game's news */
      if (w != 0)
        break;
      usleep(1000);
    }
    if (w == 0) { /* nothing fired: stop the game again to put the slots back */
      int still = 0;
      for (unsigned i = 0; i < NTRAPS; i++) {
        uint64_t now = 0;
        still += slot[i] && kernel_proc_copyout(pid, slot[i], &now, 8) == 0 &&
                 now == TRAP_BASE + i * 0x1000;
      }
      say("trap: nothing fired in 20 s (%d of %d traps still in place)", still, armed);
      kill(pid, SIGSTOP);
      for (int t = 0; t < 3000 && (w = waitpid(pid, &st, WNOHANG)) == 0; t++)
        usleep(1000);
      if (w == 0) { /* it can't be stopped: put the slots back without stopping it */
        put_slots_back(pid, slot, orig, 0);
        say("trap: the game didn't stop, slots put back");
        return -2;
      }
      break;
    }
    if (w != pid || !WIFSTOPPED(st)) {
      if (w == pid)
        say("trap: game ended (status 0x%x)", st);
      else
        say("trap: game lost (wait errno %d)", errno);
      return -3;
    }
    sig = WSTOPSIG(st);
    pt_tid = pt_event_lwp(pid);
    struct reg r;
    if (pt_tid > 0 && pt_getregs(pid, &r) == 0 && (hit = trap_index(r.r_rip)) >= 0) {
      say("trap: thread %d called %s", pt_tid, k_trap_nids[hit]);
      break;
    }
    if (sig == SIGSTOP) /* the system's own stops while the game starts */
      sig = 0;
  }
  put_slots_back(pid, slot, orig, 1);
  /* Every thread at a trap goes on to the real function before anything runs: left there, one
   * the agent's boot call lets run would fault again and again. */
  move_off_traps(pid, slot, orig);
  int rc = hit >= 0 ? load_agent(pid) : -1;
  move_off_traps(pid, slot, orig);
  drop_trap_faults(pid, slot, orig);
  pt_tid = 0;
  return rc;
}

/* inject: the agent goes in at the eboot's entry point (inject_at_entry). When that has passed
 * (this payload was sent with the game running), it goes in through the traps (inject_by_trap):
 * the import slots of the game's first PS VR calls and of calls it makes all the time point at
 * unmapped pages, and the first thread that makes one stops in game code at a call boundary,
 * where the agent is mapped and booted, and that call goes on into the agent's hook. If the
 * game's dialog is up by then, the agent's dialog hooks close it. 0 = in, -2 = the game can't be
 * stopped (too late), -1 = failed. */
/* The value an import slot holds while its module isn't loaded yet (g_unresolved): the "not
 * resolved" stub, the one value many slots share (a bound slot holds its own function). */

static int cmp_u64(const void *a, const void *b) {
  uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
  return x < y ? -1 : x > y;
}

static void find_unresolved(pid_t pid) {
  g_unresolved = 0;
  uint64_t *v = calloc(g_nslots ? g_nslots : 1, 8);
  int n = 0;
  if (!v)
    return;
  for (int k = 0; k < g_nslots; k++)
    if (kernel_proc_copyout(pid, g_slots[k].slot, &v[n], 8) == 0)
      n++;
  qsort(v, n, 8, cmp_u64);
  int best = 0;
  for (int i = 0, j; i < n; i = j) {
    for (j = i; j < n && v[j] == v[i]; j++)
      ;
    if (j - i > best && v[i])
      best = j - i, g_unresolved = v[i];
  }
  if (best < 4)
    g_unresolved = 0;
  free(v);
}

/* the game's own calls are bound: sceKernelUsleep's slot no longer holds the stub */
static int slots_bound(pid_t pid) {
  uint64_t v = 0, s = slot_of("1jfXLRVzisc"); /* sceKernelUsleep */
  if (!s)
    s = slot_of("4J2sUJmuHZQ"); /* sceKernelGetProcessTime */
  if (!s || pt_copyout(pid, s, &v, 8) != 0 || v < 0x100000000ull)
    return 0;
  find_unresolved(pid);
  return v != g_unresolved;
}

/* ---- at the entry point ----
 * The first attach comes while the game is still in libkernel's start code, with its modules
 * already linked. Traps armed there never fired in 1.0.2 (on two consoles): the game reached its
 * "connect PS VR" dialog first, and the agent only got in 20 s later on the re-armed traps, with
 * ShellUI's dialog on screen. A breakpoint on the eboot's entry point is code, not an import
 * slot: the main thread stops there before any of the game's own code has run, the agent goes in
 * on it, and its dialog hooks answer the game's first dialog call, so no real dialog opens. */
static uint64_t eboot_entry(pid_t pid) {
  uint8_t info[0x80], b[0x1000];
  char tid[10], path[96];
  memset(info, 0, sizeof info);
  if (sceKernelGetAppInfo(pid, info) != 0)
    return 0;
  memcpy(tid, info + 0x10, 9);
  tid[9] = 0;
  snprintf(path, sizeof path, "/mnt/sandbox/pfsmnt/%s-app0/eboot.bin", tid);
  int fd = open(path, O_RDONLY);
  if (fd < 0)
    return 0;
  ssize_t n = read(fd, b, sizeof b);
  close(fd);
  size_t eo = 0;
  if (n >= 0x20 && *(uint32_t *)b == 0x1D3D154F) /* SELF: the ELF header follows its segment table */
    eo = 0x20 + 32 * (size_t) * (uint16_t *)&b[0x18];
  if (n < 0 || eo + 0x40 > (size_t)n || memcmp(b + eo, "\x7f" "ELF", 4) != 0)
    return 0;
  const Elf64_Ehdr *eh = (const Elf64_Ehdr *)(b + eo);
  uint64_t lo = ~0ull;
  for (int i = 0; i < eh->e_phnum; i++) {
    size_t po = eo + eh->e_phoff + (size_t)i * sizeof(Elf64_Phdr);
    if (po + sizeof(Elf64_Phdr) > (size_t)n)
      return 0;
    const Elf64_Phdr *ph = (const Elf64_Phdr *)(b + po);
    if (ph->p_type == PT_LOAD && ph->p_vaddr < lo)
      lo = ph->p_vaddr;
  }
  uint64_t base = eboot_mapbase(pid);
  return !base || lo == ~0ull ? 0 : base + eh->e_entry - lo;
}

/* ---- the eyes' resolution (resolution.txt) ----
 * Astro Bot draws each eye's scene at one of four sizes (816x870, 960x1080, 1200x1280, 1440x1536;
 * its variable resolution moves between them) and hands six 1440x1536 eye textures over. PS VR2's
 * panels are 2000x2040, so the picture is stretched. With OUT_DIR/resolution.txt giving a width
 * above 1440 ("1728", or "1728x1840": the height follows), every one of those sizes grows by the
 * same factor (rounded to eighths), the eye textures with the largest, and the memory they take
 * with them: the render targets' pool (200 MB), the smaller one beside it (10 MB) and the
 * graphics heap both come out of (872 MB), the pools by their pixels and a tenth more, the heap
 * by what they grow and 200 MB a factor of pixels more. "off" leaves the stock sizes; without the
 * file RES_DEFAULT_WIDTH. Where each size is kept (a table of widths, one of heights, the switch
 * that makes the scene's targets, a table of pixel counts the game's own choice goes by, the eye
 * textures), the pools and the heap, and the sizing, are AstroQuest's (bigmak94, GPL-2.0-or-later:
 * src/core/known_title_builds.h, known_title.cpp), checked here in this build. Written only while
 * the game is stopped at its entry point, before it makes a render target, and only if every place
 * holds what the stock build has there. */
#define RES_DEFAULT_WIDTH 2000
#define RES_MAX_WIDTH 2880 /* what the game's spare memory on PS5 takes (4x the pixels) */
static const uint32_t k_res_sizes[7][2] = {{640, 360},  {1280, 720}, {1920, 1080}, {816, 870},
                                           {960, 1080}, {1200, 1280}, {1440, 1536}};
#define RES_WIDTHS 0x12da900   /* u32 [7] */
#define RES_HEIGHTS 0x12da920  /* u32 [7] */
#define RES_PIXELS 0x1645048   /* u64, 32 bytes apart */
static const uint32_t k_res_switch[4][2] = {/* levels 3..6: height, then width (u32 immediates) */
                                            {0xf2242f, 0xf22435},
                                            {0xf2240d, 0xf22413},
                                            {0xf22551, 0xf22557},
                                            {0xf2255f, 0xf22565}};
static const uint32_t k_res_eye[4] = {0xc3fad0, 0xc3fad5, 0xc3fb5c, 0xc3fb61}; /* w, h, w, h */
static const uint32_t k_res_target_pool[2] = {0xef8bf7, 0xef8c4d};             /* 200 MB */
static const uint32_t k_res_small_pool[3] = {0xf22194, 0xf221be, 0xf221dd};    /* 10 MB */
#define RES_HEAP 0x1269708 /* u64: 872 MB */
#define RES_TARGET_POOL 0xc800000u
#define RES_SMALL_POOL 0xa00000u
#define RES_HEAP_SIZE 0x36800000ull

struct res_change {
  uint32_t at;
  uint8_t bytes;
  uint64_t was, now;
};

static uint32_t res_eighths(double v) { return (uint32_t)(v / 8.0 + 0.5) * 8; }

/* every place the sizes are kept, with the stock build's value and the one for `factor` */
static int res_changes(double factor, struct res_change *c, uint64_t *pools) {
  const uint64_t MB = 1ull << 20;
  int n = 0;
  uint32_t now[7][2];
  for (int l = 3; l <= 6; l++) {
    now[l][0] = res_eighths(k_res_sizes[l][0] * factor);
    now[l][1] = res_eighths(k_res_sizes[l][1] * factor);
    const uint32_t *was = k_res_sizes[l];
    c[n++] = (struct res_change){RES_WIDTHS + 4 * l, 4, was[0], now[l][0]};
    c[n++] = (struct res_change){RES_HEIGHTS + 4 * l, 4, was[1], now[l][1]};
    c[n++] = (struct res_change){k_res_switch[l - 3][0], 4, was[1], now[l][1]};
    c[n++] = (struct res_change){k_res_switch[l - 3][1], 4, was[0], now[l][0]};
    c[n++] = (struct res_change){RES_PIXELS + 32 * l, 8, (uint64_t)was[0] * was[1],
                                 (uint64_t)now[l][0] * now[l][1]};
  }
  for (int i = 0; i < 4; i++)
    c[n++] = (struct res_change){k_res_eye[i], 4, k_res_sizes[6][i % 2], now[6][i % 2]};
  /* what they take grows with their pixels, and some room besides */
  double px = factor * factor;
  uint64_t tp = ((uint64_t)(RES_TARGET_POOL * px * 1.1) + MB - 1) / MB * MB;
  uint64_t sp = ((uint64_t)(RES_SMALL_POOL * px * 1.1) + MB - 1) / MB * MB;
  uint64_t heap = RES_HEAP_SIZE + (tp - RES_TARGET_POOL) + (sp - RES_SMALL_POOL) +
                  (uint64_t)(200.0 * MB * (px - 1.0));
  heap = (heap + MB - 1) / MB * MB;
  for (int i = 0; i < 2; i++)
    c[n++] = (struct res_change){k_res_target_pool[i], 4, RES_TARGET_POOL, tp};
  for (int i = 0; i < 3; i++)
    c[n++] = (struct res_change){k_res_small_pool[i], 4, RES_SMALL_POOL, sp};
  c[n++] = (struct res_change){RES_HEAP, 8, RES_HEAP_SIZE, heap};
  pools[0] = tp, pools[1] = sp, pools[2] = heap;
  pools[3] = now[6][0], pools[4] = now[6][1], pools[5] = now[3][0], pools[6] = now[3][1];
  return n;
}

static void patch_resolution(pid_t pid) {
  unsigned w = RES_DEFAULT_WIDTH;
  FILE *f = fopen(OUT_DIR "/resolution.txt", "r");
  if (f) {
    char line[64] = {0};
    unsigned a = 0;
    if (fgets(line, sizeof line, f)) {
      if (!strncmp(line, "off", 3) || !strncmp(line, "OFF", 3)) {
        fclose(f);
        say("resolution: stock, 1440x1536 (resolution.txt says off)");
        return;
      }
      if (sscanf(line, "%u", &a) == 1 && a >= 1440 && a <= RES_MAX_WIDTH)
        w = a;
      else
        say("resolution: resolution.txt is not a width from 1440 to %u; using %u", RES_MAX_WIDTH,
            w);
    }
    fclose(f);
  }
  if (w <= 1440) {
    say("resolution: stock, 1440x1536");
    return;
  }
  uint64_t base = eboot_mapbase(pid);
  if (!base)
    return;
  struct res_change c[48];
  uint64_t got[7];
  int n = res_changes(w / 1440.0, c, got);
  for (int i = 0; i < n; i++) {
    uint64_t cur = 0;
    if (kernel_proc_copyout(pid, base + c[i].at, &cur, c[i].bytes) != 0 || cur != c[i].was) {
      say("resolution: 0x%x holds 0x%lx, not the stock build's 0x%lx: stock 1440x1536", c[i].at,
          (unsigned long)cur, (unsigned long)c[i].was);
      return;
    }
  }
  for (int i = 0; i < n; i++)
    kernel_proc_copyin(pid, &c[i].now, base + c[i].at, c[i].bytes);
  say("resolution: eyes at %lux%lu (stock 1440x1536), the smallest step %lux%lu; render targets "
      "%lu MB, the small pool %lu MB, the graphics heap %lu MB (stock 200, 10, 872)",
      (unsigned long)got[3], (unsigned long)got[4], (unsigned long)got[5], (unsigned long)got[6],
      (unsigned long)(got[0] >> 20), (unsigned long)(got[1] >> 20),
      (unsigned long)(got[2] >> 20));
}

/* The game is attached and stopped. 0 = the agent is in (the game stays stopped), 1 = the entry
 * point didn't come in wait_ms (the game had started: use the traps), -1 = the load failed,
 * -3 = the game ended. */
static int inject_at_entry(pid_t pid, int wait_ms) {
  uint64_t entry = eboot_entry(pid);
  uint8_t orig = 0, bp = 0xcc;
  if (!entry || pt_copyout(pid, entry, &orig, 1) != 0 || pt_copyin(pid, &bp, entry, 1) != 0) {
    say("entry: no breakpoint possible (entry 0x%lx)", (long)entry);
    return 1;
  }
  say("entry: breakpoint at 0x%lx", (long)entry);
  int sig = 0, st = 0, hit = 0;
  for (int waited = 0; !hit;) {
    pt_tid = 0;
    if (pt_continue(pid, sig) != 0)
      break;
    pid_t w = 0;
    for (; waited < wait_ms; waited++) {
      if ((w = waitpid(pid, &st, WNOHANG)) == -1 && errno == EINTR)
        w = 0;
      if (w != 0)
        break;
      usleep(1000);
    }
    if (w == 0) {
      say("entry: not reached in %d ms (the game had started)", wait_ms);
      kill(pid, SIGSTOP);
      while ((w = waitpid(pid, &st, 0)) == -1 && errno == EINTR)
        ;
      break;
    }
    if (w != pid || !WIFSTOPPED(st)) {
      say("entry: game ended (status 0x%x)", st);
      return -3;
    }
    sig = WSTOPSIG(st);
    pt_tid = pt_event_lwp(pid);
    struct reg r;
    if (sig == SIGTRAP && pt_tid > 0 && pt_getregs(pid, &r) == 0 && r.r_rip == entry + 1) {
      r.r_rip = entry;
      hit = pt_setregs(pid, &r) == 0;
      if (hit)
        say("entry: thread %d at the entry point", pt_tid);
    }
    if (hit || sig == SIGSTOP || sig == SIGTRAP) /* the system's own stops while it starts */
      sig = 0;
  }
  pt_copyin(pid, &orig, entry, 1);
  if (!hit)
    return 1;
  if (read_eboot_imports(pid) != 0 || !slots_bound(pid)) {
    say("entry: imports not bound yet");
    return 1;
  }
  int rc = load_agent(pid);
  pt_tid = 0;
  return rc == 0 ? 0 : -1;
}

static int inject(pid_t pid) {
  int unstoppable = 0, entry_tried = 0;
  struct stat fst;
  if (stat(OUT_DIR "/trap_only", &fst) == 0) { /* testing the late path */
    say("entry: skipped (" OUT_DIR "/trap_only)");
    entry_tried = 1;
  }
  for (int tries = 0; tries < 400; tries++) {
    int st = 0;
    int a = pt_attach_timed(pid, 300, &st);
    if (a == -1) { /* not attachable yet (exec in progress) */
      usleep(5000);
      continue;
    }
    if (a == -2) { /* attached but it never stopped */
      pt_detach(pid, 0);
      if (++unstoppable >= 20) {
        say("attach: game %d can't be stopped (its PS VR dialog is up?)", pid);
        return -2;
      }
      usleep(20000);
      continue;
    }
    if (a == -3) {
      say("attach: game %d ended (status 0x%x)", pid, st);
      return -1;
    }
    int bound = read_eboot_imports(pid) == 0 && slots_bound(pid);
    if (!entry_tried) {
      entry_tried = 1;
      /* bound: the kernel has linked it and the entry point is moments away (or long past,
       * when this payload was sent with the game running) */
      int er = inject_at_entry(pid, bound ? 5000 : 30000);
      if (er == -3)
        return -1;
      if (er == 0) {
        patch_resolution(pid); /* before the game makes a render target */
        pt_detach(pid, 0);
        pt_tid = 0;
        say("agent in at the entry point");
        return 0;
      }
      if (er == -1)
        return -1;
      bound = read_eboot_imports(pid) == 0 && slots_bound(pid);
    }
    if (!bound) { /* still loading its modules */
      pt_detach(pid, 0);
      usleep(10000);
      continue;
    }
    int rc = inject_by_trap(pid);
    if (rc == -3)
      return -1;
    if (rc == -2) /* it stopped once but not again: the dialog came up */
      return -2;
    pt_detach(pid, 0);
    pt_tid = 0;
    if (rc == 0) {
      say("agent in through the traps (try %d)", tries);
      say("resolution: stock, 1440x1536 (the game had started: its render targets are made)");
      return 0;
    }
    usleep(20000);
  }
  say("no trap fired");
  return -1;
}

/* ---- hand tracking (libSceVrHand in the game) ---- */
/* CMD_MODEL: libSceVrHand's model id cmd_arg[0] (1 = handCenter_00, 2/6 = handPose_00/_02) read
 * from the system's own copy into the game's buffer (cmd_arg[1], cmd_arg[2] bytes); the game's
 * sandbox has no /system/priv. Answer in cmd_arg[3]: bytes, -1 = not read, -2 = buffer too small. */
static void serve_model(pid_t pid, uint64_t shared, const volatile uint64_t *arg) {
  uint64_t id = arg[0], buf = arg[1], size = arg[2];
  int64_t got = -1;
  char path[96] = "";
  if (id >= 1 && id <= 6 && ((0x46 >> id) & 1) && buf && size) {
    snprintf(path, sizeof path, "/system/priv/vr_hand_ro/%s_%02d.bin",
             (id & 1) ? "handCenter" : "handPose", (int)((id & 1) ? (id - 1) / 2 : (id - 2) / 2));
    int fd = open(path, O_RDONLY);
    static uint8_t chunk[1 << 20];
    if (fd >= 0) {
      got = 0;
      for (;;) {
        uint64_t left = size - (uint64_t)got, want = left < sizeof chunk ? left : sizeof chunk;
        ssize_t n = want ? read(fd, chunk, want) : 0;
        if (n <= 0)
          break;
        if (kernel_proc_copyin(pid, chunk, buf + (uint64_t)got, (size_t)n) != 0) {
          got = -1;
          break;
        }
        got += n;
      }
      uint8_t more;
      if (got == (int64_t)size && read(fd, &more, 1) == 1)
        got = -2;
      close(fd);
    }
  }
  say("hand model %lu <- %s: %ld (buffer %lu bytes)", (unsigned long)id, path, (long)got,
      (unsigned long)size);
  kernel_proc_copyin(pid, &got, shared + offsetof(struct a_shared_head, cmd_arg) + 24, 8);
}

/* CMD_CAMERA: libSceHmd2 opens the headset cameras (/dev/hmd2_image, /dev/hmd2_leddet) for
 * libSceVrHand, and an app's credentials are refused them (0x8a721003). The game gets this
 * payload's capabilities (its authid and attributes stay its own), as PS5VR's helper does for
 * PS5VR ("elevate <pid> 1"). Only asked for while hand tracking starts: cmd_arg[0] = 1 raises
 * them, 0 gives the game its own back (once the cameras are open). Answer in cmd_arg[0]. */
static uint8_t g_game_caps[16];
static pid_t g_game_caps_pid = -1;

static void open_cameras(pid_t pid, uint64_t shared, uint64_t raise) {
  uint8_t caps[16] = {0}, mine[16] = {0};
  int64_t rc = -1;
  if (!raise) {
    if (g_game_caps_pid == pid)
      rc = kernel_set_ucred_caps(pid, g_game_caps);
    if (rc == 0)
      g_game_caps_pid = -1;
    say("cameras: the game's own capabilities back (%ld)", (long)rc);
  } else if (kernel_get_ucred_caps(pid, caps) == 0 && kernel_get_ucred_caps(getpid(), mine) == 0) {
    if (g_game_caps_pid != pid) {
      memcpy(g_game_caps, caps, sizeof caps);
      g_game_caps_pid = pid;
    }
    rc = kernel_set_ucred_caps(pid, mine);
    say("cameras: game capabilities %016lx%016lx -> the payload's (%ld)",
        *(unsigned long *)(caps + 8), *(unsigned long *)caps, (long)rc);
  }
  kernel_proc_copyin(pid, &rc, shared + offsetof(struct a_shared_head, cmd_arg), 8);
}

/* Relay the agent's log and serve its requests until the game ends (0) or a newer injector
 * asks this one to leave (1). */
static int serve(pid_t pid, intptr_t proc, int adopted) {
  uint64_t shared = mirror_header()->shared;
  uint64_t rpos = 0;
  if (adopted) /* the previous payload already relayed its log */
    kernel_proc_copyout(pid, shared, &rpos, 8);
  static char ring[LOG_SIZE];
  for (int ticks = 0;; ticks++) {
    struct a_shared_head sh;
    if (!game_alive(pid, proc) || kernel_proc_copyout(pid, shared, &sh, sizeof sh) != 0) {
      say("game gone");
      return 0;
    }
    if (sh.log_wpos != rpos) {
      if (sh.log_wpos - rpos > LOG_SIZE)
        rpos = sh.log_wpos - LOG_SIZE;
      uint64_t n = sh.log_wpos - rpos;
      /* struct agent_shared: log[] follows the 0x40-byte head */
      uint64_t start = rpos % LOG_SIZE, first = n < LOG_SIZE - start ? n : LOG_SIZE - start;
      kernel_proc_copyout(pid, shared + 0x40 + start, ring, first);
      if (n > first)
        kernel_proc_copyout(pid, shared + 0x40, ring + first, n - first);
      fwrite(ring, 1, n, stdout);
      fflush(stdout);
      if (g_logf) {
        fwrite(ring, 1, n, g_logf);
        fflush(g_logf);
      }
      rpos = sh.log_wpos;
    }
    if (sh.cmd >= 2 && sh.cmd <= 11 && sh.cmd_seq != sh.cmd_ack) {
      if (sh.cmd == 2)
        say("resolved %d late imports", resolve_missing(pid));
      else if (sh.cmd == 5) {
        say("pointed %d unbound imports at the agent's stub",
            stub_unbound(pid, sh.cmd_arg, mirror_header()->unbound_stub));
        unmount_libs(0); /* the libraries are loaded */
      }
      else if (sh.cmd == 7)
        stage_lib(sh.cmd_arg[0], sh.cmd_arg[1]);
      else if (sh.cmd == 8) {
        FILE *f = fopen(OUT_DIR "/ipd", "w");
        if (f) {
          fprintf(f, "%u\n", (unsigned)sh.cmd_arg[0]);
          fclose(f);
        }
      }
      else if (sh.cmd == 9) {
        char msg[200] = {0};
        kernel_proc_copyout(pid, sh.cmd_arg[0], msg, sizeof msg - 1);
        notify("%s", msg);
      }
      else if (sh.cmd == 6) {
        char nid[16] = {0};
        kernel_proc_copyout(pid, sh.cmd_arg[1], nid, 15);
        override_import(pid, sh.cmd_arg[0], nid, sh.cmd_arg[2]);
      }
      else if (sh.cmd == 10)
        serve_model(pid, shared, sh.cmd_arg);
      else if (sh.cmd == 11)
        open_cameras(pid, shared, sh.cmd_arg[0]);
      kernel_proc_copyin(pid, &sh.cmd_seq, shared + offsetof(struct a_shared_head, cmd_ack), 4);
    }
    if (sh.repatch) {
      uint32_t zero = 0;
      repatch(pid);
      kernel_proc_copyin(pid, &zero, shared + offsetof(struct a_shared_head, repatch), 4);
    }
    if (ticks % 25 == 24) {
      if (!g_avrec_done && g_av_patched && ticks < 25 * 20)
        av_mark_vr2_record(pid);
      repatch(pid); /* the loader may bind the game's imports after the hooks went in */
      if (ctl_quit_requested()) {
        say("a newer injector took over");
        return 1;
      }
    }
    usleep(sh.repatch ? 1000 : 20000);
  }
}

/* Resident: waits for Astro Bot (launched from the home screen or anywhere else), puts the
 * agent in as the game starts, serves it until the game ends, then waits for the next start. */
int main(void) {
  mkdir(OUT_DIR, 0777);
  g_logf = fopen(OUT_DIR "/agent.log", "a");
  unsigned fw = kernel_get_fw_version() >> 16;
  g_fw = astro_firmware(fw);
  if (!g_fw || !g_fw->av[0].va) {
    /* Not supported yet, or the AV control service of this firmware is still missing: save
     * what a profile is made from, decrypted, so the user can send it over. */
    char dir[64];
    snprintf(dir, sizeof dir, OUT_DIR "/firmware-%x.%02x", fw >> 8, fw & 0xff);
    if (dump_firmware(dir) == 6)
      notify("AstroBotVR2 doesn't support firmware %x.%02x yet. Send the files in %s to theghostonline to get it added.",
             fw >> 8, fw & 0xff, dir);
    else
      notify("AstroBotVR2 doesn't support firmware %x.%02x yet, and its files couldn't all be saved. Details in " OUT_DIR "/agent.log.",
             fw >> 8, fw & 0xff);
    return 1;
  }
  say("firmware %s", g_fw->name);
  if (prepare(OUT_DIR, g_fw) != 0 || load_gcn(OUT_DIR, &g_gcn, g_gcn_code, GCN_MAX_DWORDS) != 0) {
    notify("AstroBotVR2: the PS VR2 files couldn't be built. Details in " OUT_DIR "/agent.log.");
    return 1;
  }
  g_ctl = ctl_open();
  say("resident, agent %ld bytes%s", (long)(agent_elf_end - agent_elf),
      g_ctl < 0 ? " (control port busy)" : "");
  if (find_astro(-1) < 0) /* a re-send with the game open says nothing */
    notify("AstroBotVR2 is ready. Start Astro Bot.");
  pid_t done = -1;
  for (;;) {
    pid_t pid = find_astro(done);
    if (pid < 0) {
      if (ctl_quit_requested()) {
        say("a newer injector took over");
        return 0;
      }
      usleep(5000);
      continue;
    }
    intptr_t proc = kernel_get_proc(pid);
    if (g_logf)
      fclose(g_logf);
    g_logf = fopen(OUT_DIR "/agent.log", "a");
    say("game pid %d (Astro Bot 1.00)", pid);
    int adopted = adopt_agent(pid) == 0;
    if (!adopted) {
      find_sandbox();
      mark_vr2_app(pid);
      /* The game opens its "Connect PS VR" setup dialog early and polls it from its main loop,
       * so a thread passes through game code now and then; the agent's dialog hooks close it. */
      int ir = inject(pid);
      if (ir != 0) {
        if (game_alive(pid, proc))
          notify(ir == -2 ? "AstroBotVR2 came too late: the game's PS VR screen was already up. "
                            "Close Astro Bot and start it again (AstroBotVR2 stays ready)."
                          : "AstroBotVR2 couldn't get into the game. Close Astro Bot and start it again.");
        say("load failed");
        done = pid;
        reset_game_state();
        continue;
      }
      say("hooks live");
      FILE *st = fopen(OUT_DIR "/agent_state", "w");
      if (st) {
        fprintf(st, "%d 0x%lx 0x%lx 0x%lx\n", pid, (long)g_base, (long)g_hdroff, (long)g_size);
        fclose(st);
      }
    }
    patch_av_service();
    int quit = serve(pid, proc, adopted);
    restore_av_service();
    unmount_libs(1);
    done = pid;
    reset_game_state();
    if (quit)
      return 0;
  }
}
