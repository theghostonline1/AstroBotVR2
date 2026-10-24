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
  uint64_t va;
  uint8_t len;
  uint8_t orig[8], patch[8];
};
struct astro_firmware {
  unsigned version;
  const char *name;
  struct astro_lib libs[5]; /* last entry validates the unmodified VideoOut */
  unsigned hmd_sdk_plt, hmd_shader_va;
  uint8_t hmd_sdk_orig[6];
  unsigned shader_src_dwords, shader_out_dwords;
  unsigned vo_layout, vo_lookup, vo_release;
  unsigned vo_flags[5];
  struct av_site av[2];
  int av_record; /* the AV service records the app as PS VR1 at launch: fix its record (main.c) */
};

static inline const struct astro_firmware *astro_firmware(unsigned version) {
  static const struct astro_firmware profiles[] = {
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
