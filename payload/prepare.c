/* First run: build, from this console's own system files, what the PS4 game needs to drive
 * PS VR2 - nothing of Sony's ships with AstroBotVR2:
 *  - libSceAgcDriver, libSceAgc, libSceHmd2, libSceVrTracker2, decrypted with the self pager,
 *    marked ELF ABI version 3 (the loader refuses version 2, PS5-only, in a PS4 process), Hmd2's
 *    sceKernelGetProsperoCompiledSdkVersion stub answering for itself (it fails in a PS4
 *    process and Hmd2's start fails with it), and fake-signed;
 *  - Hmd2's reprojection shader translated from RDNA to GCN (the game is a gen1 GPU context).
 * Only the FW 13.60 builds are accepted (their SHA-256 is checked): the agent's offsets into
 * them, and into libSceVideoOut and the AV control service, are for those builds.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "prepare.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "fself.h"
#include "rdna2gcn.h"
#include "selfpager.h"

void say(const char *fmt, ...);

struct lib {
  const char *name;
  unsigned long size;
  const char *sha256; /* decrypted ELF, FW 13.60 */
};

static const struct lib k_libs[] = {
    {"libSceAgcDriver", 174736, "1e0d8e258364c715672a73955fca24c113d5019c0230be1b723084631b81b0cd"},
    {"libSceAgc", 383048, "586444df9ee65eed7b084cd665103bca12ad9eca7c08faa2ad17fa758f3c97c5"},
    {"libSceHmd2", 853624, "8279dd7bbb3b6ed1a328ab6db08a4d88eb6d428c237ba6834c109f57af5cfbcf"},
    {"libSceVrTracker2", 1411164, "dfa09f5177d510dba3fda2beb9c8ee0efcda29205bea02ea0d3fcd8e6ad9b611"},
};

#define HMD2_SDKVER_PLT 0x67a30 /* sceKernelGetProsperoCompiledSdkVersion's PLT stub */
#define HMD2_SHADER_VA 0x9cf00  /* the reprojection compute shader, in Hmd2's data */
#define PAID 0x3100000000000002ull

static void hex(const unsigned char *d, char *out) {
  for (int i = 0; i < 32; i++)
    sprintf(out + 2 * i, "%02x", d[i]);
}

static int write_file(const char *path, const void *data, size_t len) {
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0777);
  if (fd < 0)
    return -1;
  size_t done = 0;
  while (done < len) {
    ssize_t w = write(fd, (const char *)data + done, len - done);
    if (w <= 0) {
      close(fd);
      return -1;
    }
    done += (size_t)w;
  }
  close(fd);
  return 0;
}

/* file offset of a virtual address inside a loaded segment, and how much follows it there */
static long va_to_off(const unsigned char *elf, unsigned long va, unsigned long *avail) {
  unsigned long phoff = *(const unsigned long *)(elf + 0x20);
  unsigned short phnum = *(const unsigned short *)(elf + 0x38);
  for (unsigned i = 0; i < phnum; i++) {
    const unsigned char *ph = elf + phoff + i * 56;
    unsigned type = *(const unsigned *)ph;
    unsigned long off = *(const unsigned long *)(ph + 8), vaddr = *(const unsigned long *)(ph + 16),
                  fsz = *(const unsigned long *)(ph + 32);
    if (type == 1 && va >= vaddr && va < vaddr + fsz) {
      if (avail)
        *avail = vaddr + fsz - va;
      return (long)(off + va - vaddr);
    }
  }
  return -1;
}

static int build_shader(const unsigned char *hmd2, const char *dir) {
  unsigned long avail = 0;
  long off = va_to_off(hmd2, HMD2_SHADER_VA, &avail);
  if (off < 0)
    return say("prepare: Hmd2 shader not found"), -1;
  static unsigned code[GCN_MAX_DWORDS];
  struct rdna2gcn_info info;
  if (rdna2gcn((const unsigned *)(hmd2 + off), (unsigned)(avail / 4), code, GCN_MAX_DWORDS, &info)) {
    say("prepare: shader translation failed: %s at dword %u", info.error, info.error_at);
    return -1;
  }
  struct gcn_file h = {GCN_MAGIC, info.out_dwords, info.rsrc1_vgprs, info.rsrc1_sgprs};
  char path[256];
  snprintf(path, sizeof path, "%s/hmd2_gcn.bin", dir);
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0777);
  if (fd < 0 || write(fd, &h, sizeof h) != sizeof h ||
      write(fd, code, info.out_dwords * 4) != (ssize_t)(info.out_dwords * 4)) {
    if (fd >= 0)
      close(fd);
    return say("prepare: can't write %s (errno %d)", path, errno), -1;
  }
  close(fd);
  say("prepare: reprojection shader: %u RDNA dwords -> %u GCN dwords, %u VGPRs %u SGPRs",
      info.src_dwords, info.out_dwords, info.vgprs, info.sgprs);
  return 0;
}

int prepare(const char *dir) {
  char libdir[256], path[256], gcn[256];
  snprintf(libdir, sizeof libdir, "%s/libs", dir);
  snprintf(gcn, sizeof gcn, "%s/hmd2_gcn.bin", dir);
  mkdir(dir, 0777);
  mkdir(libdir, 0777);
  int have = access(gcn, R_OK) == 0;
  for (unsigned i = 0; i < 4 && have; i++) {
    snprintf(path, sizeof path, "%s/%s.sprx", libdir, k_libs[i].name);
    have = access(path, R_OK) == 0;
  }
  if (have)
    return 0;
  say("prepare: building the PS VR2 libraries and shader from this console's firmware");
  for (unsigned i = 0; i < 4; i++) {
    const struct lib *l = &k_libs[i];
    snprintf(path, sizeof path, "/system/common/lib/%s.sprx", l->name);
    int fd = open(path, O_RDONLY);
    if (fd < 0)
      return say("prepare: can't open %s (errno %d)", path, errno), -1;
    char *elf = 0;
    uint64_t size = 0;
    int rc = decrypt_self(fd, &elf, &size);
    close(fd);
    if (rc != 0 || !elf)
      return say("prepare: can't decrypt %s (%d)", path, rc), -1;
    unsigned char digest[32];
    char hx[65];
    fself_sha256(elf, size, digest);
    hex(digest, hx);
    if (size != l->size || strcmp(hx, l->sha256) != 0) {
      say("prepare: %s is not the FW 13.60 build (size %lu, sha256 %s): unsupported firmware",
          l->name, (unsigned long)size, hx);
      munmap(elf, size);
      return -1;
    }
    unsigned char *e = (unsigned char *)elf;
    e[8] = 3; /* EI_ABIVERSION */
    if (!strcmp(l->name, "libSceHmd2")) {
      long at = va_to_off(e, HMD2_SDKVER_PLT, 0);
      static const unsigned char want[6] = {0xff, 0x25, 0x82, 0xc8, 0x02, 0x00};
      /* mov dword [rdi], 0x08050001 ; xor eax, eax ; ret */
      static const unsigned char stub[16] = {0xc7, 0x07, 0x01, 0x00, 0x05, 0x08, 0x31, 0xc0,
                                             0xc3, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc};
      if (at < 0 || memcmp(e + at, want, 6) != 0) {
        munmap(elf, size);
        return say("prepare: Hmd2's SDK version stub is not where expected"), -1;
      }
      memcpy(e + at, stub, 16);
      if (build_shader(e, dir)) {
        munmap(elf, size);
        return -1;
      }
    }
    size_t need = fself_make(e, size, PAID, FSELF_PTYPE_FAKE, 0, 0);
    unsigned char *out = malloc(need);
    size_t got = out ? fself_make(e, size, PAID, FSELF_PTYPE_FAKE, out, need) : 0;
    munmap(elf, size);
    snprintf(path, sizeof path, "%s/%s.sprx", libdir, l->name);
    if (!got || write_file(path, out, got) != 0) {
      free(out);
      return say("prepare: can't write %s (errno %d)", path, errno), -1;
    }
    free(out);
    say("prepare: %s ready (%lu bytes)", path, (unsigned long)got);
  }
  return 0;
}

int load_gcn(const char *dir, struct gcn_file *h, unsigned *code, unsigned cap) {
  char path[256];
  snprintf(path, sizeof path, "%s/hmd2_gcn.bin", dir);
  int fd = open(path, O_RDONLY);
  if (fd < 0)
    return -1;
  int ok = read(fd, h, sizeof *h) == sizeof *h && h->magic == GCN_MAGIC && h->dwords <= cap &&
           read(fd, code, h->dwords * 4) == (ssize_t)(h->dwords * 4);
  close(fd);
  return ok ? 0 : -1;
}
