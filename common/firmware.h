/* Firmware-specific addresses, one profile per supported firmware. The payload picks the
 * profile for the running firmware and refuses any other. See docs/FIRMWARE-11.60.md.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdint.h>

struct astro_lib {
  const char *name;
  unsigned long size;
  const char *sha256;
};
struct av_site {
  uint64_t va; /* 0: not known for this firmware yet */
  uint8_t len;
  uint8_t orig[8], patch[8];
};
struct astro_firmware {
  unsigned version;
  const char *name;
  struct astro_lib libs[5]; /* last entry validates the unmodified VideoOut */
  struct astro_lib hand;    /* libSceVrHand for hand tracking (optional: name 0 = none) */
  unsigned hmd_sdk_plt, hmd_shader_va;
  uint8_t hmd_sdk_orig[6];
  unsigned shader_src_dwords, shader_out_dwords;
  unsigned vo_layout, vo_lookup, vo_release;
  unsigned vo_flags[5]; /* 0: EnhancedAttribute sets no globals on this firmware */
  struct av_site av[2];
  int av_record; /* the AV service records the app as PS VR1 at launch: fix its record (main.c) */
};

static inline const struct astro_firmware *astro_firmware(unsigned version) {
  static const struct astro_firmware profiles[] = {
    {
      /* From HeadsetHero5.50's dumps. Before 9.00 sceVideoOutEnhancedAttribute sets only the
       * port's own fields, so there are no globals to put back (vo_flags 0). The AV service
       * here builds its checks differently: its layout gate is a short je made a jmp, and
       * the video-mode check returns 0 through the function's own stack-guard exit. */
      .version = 0x550, .name = "5.50",
      .libs = {
        {"libSceAgcDriver",139680,"2765597643c1bc6bac755b33c2fb00926b24057660521bd2bdb6510caeb18212"},
        {"libSceAgc",274792,"3e3f0c93d9958dc5b24b74801eb6bdde163ef352c1069d89be44f0360562264f"},
        {"libSceHmd2",1658520,"8cd7c8bdd1956e35b10b9aa4526f448c27942ba56ea46a16c41b98ad28ff58df"},
        {"libSceVrTracker2",1225420,"76b81e8baadbfd28b042d847484e8b2149b651c396c1b43c73bf5fe04abbb8f3"},
        {"libSceVideoOut",224524,"d77c0063198fd5ad74e3733852fa7a5c27c57f560b39cee110b9d1651ee6afaa"},
      },
      .hmd_sdk_plt = 0xf4f20, .hmd_shader_va = 0x16cf00,
      .hmd_sdk_orig = {0xff,0x25,0xa2,0x17,0x07,0},
      .shader_src_dwords = 4524, .shader_out_dwords = 4943,
      .vo_layout = 0x314e4, .vo_lookup = 0xe620, .vo_release = 0xe5e0,
      .av = {
        {0x40d959,2,{0x74,0x54},{0xeb,0x54}},
        {0x429744,5,{0x48,0x89,0xdf,0x4c,0x89},{0x45,0x31,0xe4,0xeb,0x1b}},
      },
      .av_record = 1,
    },
    {
      /* From tvk-source's dumps. The AV control service came encrypted, so av is empty and the
       * payload saves the firmware files instead of starting (main.c). */
      .version = 0x761, .name = "7.61",
      .libs = {
        {"libSceAgcDriver",140432,"22783082a1b322273e080bd1a0aed45d27fa658956d25dc3a07fcdee4029aa38"},
        {"libSceAgc",308376,"615bfad2eb70b6b31d4fae144999215bad899d4de932d2b2bf0cc19185f6a2ee"},
        {"libSceHmd2",1794280,"587b6038c0b511b2cefe037a2ac1789e9206aa63dd5387440c5cb1b3c5869226"},
        {"libSceVrTracker2",1350876,"d0f35daf457be5071a7a9d9bbfc5acffc57e50d5d0c36762abc0604b762d4cc6"},
        {"libSceVideoOut",242812,"97a82a7053d900f5c7fa2303c0503fd4a10607ce1ae91fce2e6ff0bf0c347b0e"},
      },
      .hmd_sdk_plt = 0x10d8a0, .hmd_shader_va = 0x189000,
      .hmd_sdk_orig = {0xff,0x25,0xb2,0x4c,0x07,0},
      .shader_src_dwords = 3616, .shader_out_dwords = 3861,
      .vo_layout = 0x35624, .vo_lookup = 0xf990, .vo_release = 0xf950,
      .av_record = 1,
    },
    {
      /* From Vorenu5's dumps; AV control service encrypted as for 7.61. */
      .version = 0x840, .name = "8.40",
      .libs = {
        {"libSceAgcDriver",140720,"fbb27d5a6bf1e8f29d5e511d1a64ddfbe466c0b40ca2ea380aa60a2abaac3297"},
        {"libSceAgc",306472,"8964b11acc6133d4c7d103706162fce59d47d7593346bc9e5f1bf4f41bde4793"},
        {"libSceHmd2",1854040,"4c33beea9b4d67cb9a908f1c475a1ebb8a78235bf1f1770129f79196b67004ca"},
        {"libSceVrTracker2",1351916,"b2b54ec55a633b824c65b3b2c02245c83f28e2ed86e1752c3bd92cb3dd6e400b"},
        {"libSceVideoOut",243068,"43aa871aae64f46dfe13fda001ab36f8f50e00ed992a226e629e25a3a670561a"},
      },
      .hmd_sdk_plt = 0x117460, .hmd_shader_va = 0x195000,
      .hmd_sdk_orig = {0xff,0x25,0xf2,0x70,0x07,0},
      .shader_src_dwords = 3526, .shader_out_dwords = 3878,
      .vo_layout = 0x35664, .vo_lookup = 0xfb50, .vo_release = 0xfb10,
      .av_record = 1,
    },
    {
      /* Same layout as 11.60 (every offset below checked in 11.40 dumps from scrdcow), only
       * the library builds differ. */
      .version = 0x1140, .name = "11.40",
      .libs = {
        {"libSceAgcDriver",174016,"bf34d63ead8c61f4ec999bd0ccebe83de6d242a86ee78ac9e8886ea135229dd4"},
        {"libSceAgc",366552,"17b03d5c5c103fd5d6734e727b353f0c8fa6f2d35eb576a9e23720ad7a4e90ad"},
        {"libSceHmd2",1870808,"c058b0e006a7da39e656cfdc8539f4f3e4ee6e02569a06fff88171453f4d86ef"},
        {"libSceVrTracker2",1378556,"4584bafd9a68d46024c9b0130be45ff3ba5d9c81a66bd3f36f9194bcc4334096"},
        {"libSceVideoOut",244964,"c6cb87eccbe0ed14ca9ef40870fe690036f9122ce395c4385bd86f496817397d"},
      },
      .hmd_sdk_plt = 0x112e00, .hmd_shader_va = 0x190f00,
      .hmd_sdk_orig = {0xff,0x25,0xba,0x75,0x07,0},
      .shader_src_dwords = 3526, .shader_out_dwords = 3878,
      .vo_layout = 0x358d4, .vo_lookup = 0x10170, .vo_release = 0x10130,
      .vo_flags = {0x3007c,0x30018,0x30080,0x30084,0x30088},
      .av = {
        {0x41733b,6,{0x0f,0x84,0xfd,0,0,0},{0x66,0x0f,0x1f,0x44,0,0}},
        {0x431f68,7,{0x4c,0x89,0xe7,0x4c,0x89,0xfe,0xe8},{0x31,0xc0,0xe9,0x85,0,0,0}},
      },
      .av_record = 1,
    },
    {
      .version = 0x1160, .name = "11.60",
      .libs = {
        {"libSceAgcDriver",174016,"8314b5d388445a3b9a23f787c1b752f84fd35887b9bb2af4def4d49c77bfab3c"},
        {"libSceAgc",366552,"39a64567eb79fc2006fbb58ba9c218fbfbb790630b8183c77caf7ff6508a3d44"},
        {"libSceHmd2",1870808,"67d16fd692cc19200bb37ed1aca8f76e1a55d4030d23d550c268fb63540f47cc"},
        {"libSceVrTracker2",1378556,"32417df5c8712769a0250a2d051e4720eb8863c3a9a8a81ee494875d590b1bf1"},
        {"libSceVideoOut",244964,"7d8628957d087962f851d779a0a58ee7149691bcbe00f3884cf1b0a67dd6f7a3"},
      },
      .hmd_sdk_plt = 0x112e00, .hmd_shader_va = 0x190f00,
      .hmd_sdk_orig = {0xff,0x25,0xba,0x75,0x07,0},
      .shader_src_dwords = 3526, .shader_out_dwords = 3878,
      .vo_layout = 0x358d4, .vo_lookup = 0x10170, .vo_release = 0x10130,
      .vo_flags = {0x3007c,0x30018,0x30080,0x30084,0x30088},
      .av = {
        {0x41733b,6,{0x0f,0x84,0xfd,0,0,0},{0x66,0x0f,0x1f,0x44,0,0}},
        {0x431f68,7,{0x4c,0x89,0xe7,0x4c,0x89,0xfe,0xe8},{0x31,0xc0,0xe9,0x85,0,0,0}},
      },
      .av_record = 1,
    },
    {
      /* Hmd2 has 13.60's layout but 11.60's reprojection shader; the SDK stub (found through
       * its JMP_SLOT, same GOT slot 0x942b8 as 13.60), VideoOut's port lookup/release (from
       * the enhanced-attribute export) and both AV sites (each found by its log string) moved.
       * The AV service records the game as PS VR1, as on 11.60, so av_record is set. */
      .version = 0x1240, .name = "12.40",
      .libs = {
        {"libSceAgcDriver",174688,"b942a5d9c9100a6d8c009b75792d60ec410c98b0d8f37afcf337376ade3008f3"},
        {"libSceAgc",366600,"2b9a2503287ebc3d1a9b4cdfe3371168e4ebc31bdd85b5e60e4cd6ced08f2867"},
        {"libSceHmd2",853624,"50da7251eb3e566218139bd3a2554fc51c1aff4c82e2c5cf6e54c64e4e0c50fa"},
        {"libSceVrTracker2",1411164,"58d9303ed39faf9b559cd31e4d61337ac13eb1e6db22919037f02a23d71a841c"},
        {"libSceVideoOut",244964,"73fe9115eb261422fff8c72b4649e4ace3d7952e8bbf39d2a8de1075f9f8ff50"},
      },
      /* 13.60's size, its own build: the five sceVrHand exports and every import hand.c and
       * ps5compat.c hook are there, and its shaders and models' are version 0x18 */
      .hand = {"libSceVrHand",1169572,"02aa859dc7c91d1433f2b44e8bc248f0839774c90a36c950fb80f2ae60e55e4f"},
      .hmd_sdk_plt = 0x67420, .hmd_shader_va = 0x9cf00,
      .hmd_sdk_orig = {0xff,0x25,0x92,0xce,0x02,0},
      .shader_src_dwords = 3526, .shader_out_dwords = 3878,
      .vo_layout = 0x358d4, .vo_lookup = 0x10470, .vo_release = 0x10430,
      .vo_flags = {0x3007c,0x30018,0x30080,0x30084,0x30088},
      .av = {
        {0x41735b,6,{0x0f,0x84,0xfd,0,0,0},{0x66,0x0f,0x1f,0x44,0,0}},
        {0x431eb8,7,{0x4c,0x89,0xe7,0x4c,0x89,0xfe,0xe8},{0x31,0xc0,0xe9,0x85,0,0,0}},
      },
      .av_record = 1,
    },
    {
      .version = 0x1360, .name = "13.60",
      .libs = {
        {"libSceAgcDriver",174736,"1e0d8e258364c715672a73955fca24c113d5019c0230be1b723084631b81b0cd"},
        {"libSceAgc",383048,"586444df9ee65eed7b084cd665103bca12ad9eca7c08faa2ad17fa758f3c97c5"},
        {"libSceHmd2",853624,"8279dd7bbb3b6ed1a328ab6db08a4d88eb6d428c237ba6834c109f57af5cfbcf"},
        {"libSceVrTracker2",1411164,"dfa09f5177d510dba3fda2beb9c8ee0efcda29205bea02ea0d3fcd8e6ad9b611"},
        {0,0,0}, /* upstream did not record VideoOut's hash */
      },
      .hand = {"libSceVrHand",1169572,"948fe5defe51eabd053e40e82abcee48ebdc3eb700dd961e247b03af4efae395"},
      .hmd_sdk_plt = 0x67a30, .hmd_shader_va = 0x9cf00,
      .hmd_sdk_orig = {0xff,0x25,0x82,0xc8,0x02,0},
      .shader_src_dwords = 3501, .shader_out_dwords = 3853,
      .vo_layout = 0x358d4, .vo_lookup = 0x10400, .vo_release = 0x103c0,
      .vo_flags = {0x3007c,0x30018,0x30080,0x30084,0x30088},
      .av = {
        {0x41739b,6,{0x0f,0x84,0xfd,0,0,0},{0x66,0x0f,0x1f,0x44,0,0}},
        {0x431ed8,7,{0x4c,0x89,0xe7,0x4c,0x89,0xfe,0xe8},{0x31,0xc0,0xe9,0x85,0,0,0}},
      },
    },
  };
  for (unsigned i = 0; i < sizeof profiles / sizeof profiles[0]; ++i)
    if (profiles[i].version == version)
      return &profiles[i];
  return 0;
}
