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
  unsigned hand_work; /* the work memory libSceVrHand asks for at least (0: 60 MB, the 10.x-13.x builds); the
                       * 7.6 MB build of 9.x checks for 80 MB in sceVrHandInitialize (InitializeParam +0x28) */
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
      /* From Vincenzo's dumps (TGOVR's firmware-7.20 folder, Discord 11-24). Every offset, the
       * Hmd2 shader (byte for byte) and the code at both AV sites match 7.40 and 7.61; only the
       * library builds differ. The dump has no libSceVrHand: no hand tracking. */
      .version = 0x720, .name = "7.20",
      .libs = {
        {"libSceAgcDriver",140432,"0698e5a01fa974f39a9aa41e9aecb100f8a7bc68733bc1b34ab0316294f9fa64"},
        {"libSceAgc",308376,"44279aad88241551fec83128a5830aa4d21d36bac9b117edb1548feb0c588df7"},
        {"libSceHmd2",1794280,"8e9b1d5bfd8e282e7dfa5032d183c21d99e160023277c0bed82695d56d91a68a"},
        {"libSceVrTracker2",1350876,"7cc69e8e66cf7ffd058ab576b3cfa9d49b0c37079c12f76936e5b860aba88b97"},
        {"libSceVideoOut",242812,"c2f4d7fa5f2ba011f0f56bd087568407c8f2fec23e4f9d5cfa36eca3803a67c6"},
      },
      .hmd_sdk_plt = 0x10d8a0, .hmd_shader_va = 0x189000,
      .hmd_sdk_orig = {0xff,0x25,0xb2,0x4c,0x07,0},
      .shader_src_dwords = 3616, .shader_out_dwords = 3861,
      .vo_layout = 0x35624, .vo_lookup = 0xf990, .vo_release = 0xf950,
      .av = {
        {0x415129,2,{0x74,0x26},{0xeb,0x26}},
        {0x42c0c4,5,{0x48,0x89,0xdf,0x4c,0x89},{0x45,0x31,0xe4,0xeb,0x19}},
      },
      .av_record = 1,
    },
    {
      /* From PRINC3 ALI's dumps (Discord, 11-07). Every offset, the Hmd2 shader (3616 dwords) and
       * both AV sites match 7.61 byte for byte; only the library builds differ. No libSceVrHand
       * dump: no hand tracking. */
      .version = 0x740, .name = "7.40",
      .libs = {
        {"libSceAgcDriver",140432,"9351e6eaef301dfbd6b7fe6ba929858cd84b3dae67133729e760f9b02f5a1e1e"},
        {"libSceAgc",308376,"a52a0a1e243bcfba71c662aee7fad5f6b258dd5af9cfd0df66a52be5c5be8b5a"},
        {"libSceHmd2",1794280,"a2b7bced8f5563284d54d0632b325e0dd7ead449616dd2a1a71219803053cf47"},
        {"libSceVrTracker2",1350876,"2644591a8ab7cf5a7166bbd4bee20a26b81d6fb79b29631642c0f234f75afcf2"},
        {"libSceVideoOut",242812,"e5ba0efe56146b1d23d62b7a92d9d9c7162cf38b3eb47040ce1a1f050950864d"},
      },
      .hmd_sdk_plt = 0x10d8a0, .hmd_shader_va = 0x189000,
      .hmd_sdk_orig = {0xff,0x25,0xb2,0x4c,0x07,0},
      .shader_src_dwords = 3616, .shader_out_dwords = 3861,
      .vo_layout = 0x35624, .vo_lookup = 0xf990, .vo_release = 0xf950,
      .av = {
        {0x415129,2,{0x74,0x26},{0xeb,0x26}},
        {0x42c0c4,5,{0x48,0x89,0xdf,0x4c,0x89},{0x45,0x31,0xe4,0xeb,0x19}},
      },
      .av_record = 1,
    },
    {
      /* From tvk-source's dumps (the AV control service from the payload's own dump). Its AV
       * service is built like 5.50's: the layout gate is a short je made a jmp, and the
       * video-mode check clears its result (r12d) and leaves through the error path that loads
       * the stack-guard pointer (r14) its exit reads. */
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
      .av = {
        {0x415129,2,{0x74,0x26},{0xeb,0x26}},
        {0x42c0c4,5,{0x48,0x89,0xdf,0x4c,0x89},{0x45,0x31,0xe4,0xeb,0x19}},
      },
      .av_record = 1,
    },
    {
      /* From Vorenu5's dumps (the AV control service from a second, decrypted dump). Its AV
       * service's checks are built as on 9.00: the layout gate is a short je made a jmp, and the
       * video-mode check clears its result (r15d) and leaves through an error path that loads the
       * stack-guard pointer (rbx) its exit reads. */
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
      .av = {
        {0x4156cd,2,{0x74,0x2e},{0xeb,0x2e}},
        {0x42c6e4,5,{0x4c,0x89,0xef,0x4c,0x89},{0x45,0x31,0xff,0xeb,0x16}},
      },
      .av_record = 1,
    },
    {
      /* From Slim Jack's dumps. Every library is 8.40's size and every site, shader and patch
       * matches 8.40's byte for byte (only the build ids differ). */
      .version = 0x860, .name = "8.60",
      .libs = {
        {"libSceAgcDriver",140720,"784d08251c1cd532f5fa16bcb4e807d785d5d094f7df344ad46ac623bfe97f6c"},
        {"libSceAgc",306472,"975f425109885fa20e12272984835093911132c2f722e066109e8d0101e9af85"},
        {"libSceHmd2",1854040,"d0fde03649d3df10f48f81cb8b1f85da4cd174811c88605d29d8e60e161c2e5c"},
        {"libSceVrTracker2",1351916,"f7cdc90fe6f0822135bb0ea8a1fc38e10b3fe651f6e85237cf0fc4ddbe17029d"},
        {"libSceVideoOut",243068,"c068fef14bdd18553197c672970ea8f7605edd71394fc408dd0d6ad1086505df"},
      },
      .hmd_sdk_plt = 0x117460, .hmd_shader_va = 0x195000,
      .hmd_sdk_orig = {0xff,0x25,0xf2,0x70,0x07,0},
      .shader_src_dwords = 3526, .shader_out_dwords = 3878,
      .vo_layout = 0x35664, .vo_lookup = 0xfb50, .vo_release = 0xfb10,
      .av = {
        {0x4156cd,2,{0x74,0x2e},{0xeb,0x2e}},
        {0x42c6e4,5,{0x4c,0x89,0xef,0x4c,0x89},{0x45,0x31,0xff,0xeb,0x16}},
      },
      .av_record = 1,
    },
    {
      /* From HAKIM's dumps. Hmd2 loads the same reprojection shader as 8.40 and 11.x (same
       * lengths). sceVideoOutEnhancedAttribute sets three globals here, two dwords and a byte, so
       * the byte is listed for all three byte slots. The AV service's checks are built as on 5.50:
       * the layout gate is a short je made a jmp, and the video-mode check clears its result
       * (r15d) and leaves through an error path that loads the stack-guard pointer (rbx) its exit
       * reads. */
      .version = 0x900, .name = "9.00",
      .libs = {
        {"libSceAgcDriver",141248,"03990b838c42e8963b1af126f358a70f3277ddefc5c55dec30e367e2b56a2f03"},
        {"libSceAgc",366488,"b6dd6cb84a3d0f86d38102fbc13d149086be4344e08b887c60769c822ea11782"},
        {"libSceHmd2",1891240,"699a65b251c760fdb088987922e1700cb9f088da677f4ea6e42bb655b15fd357"},
        {"libSceVrTracker2",1352844,"2e939520bcc8238408a6cbf8c49cf2a1134d3805c6aa2a66f2dbfd1f7463764c"},
        {"libSceVideoOut",244484,"155c462473dff342ee1aa8eabf1ea51017cda3133c30acc1f03cbf1970456ad2"},
      },
      .hand = {"libSceVrHand",7637412,"959b2da77a06c6df555bbbbf5e13a11a687e86996c02d8b6d5525670f69747f6"},
      .hand_work = 0x5000000,
      .hmd_sdk_plt = 0x118490, .hmd_shader_va = 0x194f00,
      .hmd_sdk_orig = {0xff,0x25,0xc2,0x60,0x07,0},
      .shader_src_dwords = 3526, .shader_out_dwords = 3878,
      .vo_layout = 0x358c4, .vo_lookup = 0x102b0, .vo_release = 0x10270,
      .vo_flags = {0x30018,0x3001c,0x30078,0x30078,0x30078},
      .av = {
        {0x4167dd,2,{0x74,0x2e},{0xeb,0x2e}},
        {0x430964,5,{0x4c,0x89,0xef,0x4c,0x89},{0x45,0x31,0xff,0xeb,0x16}},
      },
      .av_record = 1,
    },
    {
      /* From ivmreg's dumps (Discord, 11-11, TGOVR's own dump mode). Every library has
       * 9.00's size and 9.00's code: the 27-28 bytes that differ per library are all outside the
       * executable segments (build/version bytes). Its libSceVrHand is the 7.6 MB build of 9.x: hand tracking
       * with 80 MB of work memory (hand_work; see 9.60). */
      .version = 0x905, .name = "9.05",
      .libs = {
        {"libSceAgcDriver",141248,"650e9c585deb1d5bcba353a6d331e1d76bf5ee421d46b0d95d6e7e2ace9033ca"},
        {"libSceAgc",366488,"d75cdd12bfd2588a702c96fefe224ceb7c0e8ca8ad77e1227d14af20315137ee"},
        {"libSceHmd2",1891240,"b04ae793d911b6accffc0c569fc5a02edd0841f6708ef5870e6d3bdd811d9dc8"},
        {"libSceVrTracker2",1352844,"81ad818ae30b23fa417108e6d542294708410803bfc8618c80c4e6315d347261"},
        {"libSceVideoOut",244484,"eac4b62a226e1a82fc545571e019fcce66507d952cd54582d46cc5ba98f5162f"},
      },
      .hand = {"libSceVrHand",7637412,"e65c87c2a45156d1af59c8113b70dfb5ad618ed173b8e94eca38273fa888cab4"},
      .hand_work = 0x5000000,
      .hmd_sdk_plt = 0x118490, .hmd_shader_va = 0x194f00,
      .hmd_sdk_orig = {0xff,0x25,0xc2,0x60,0x07,0},
      .shader_src_dwords = 3526, .shader_out_dwords = 3878,
      .vo_layout = 0x358c4, .vo_lookup = 0x102b0, .vo_release = 0x10270,
      .vo_flags = {0x30018,0x3001c,0x30078,0x30078,0x30078},
      .av = {
        {0x4167dd,2,{0x74,0x2e},{0xeb,0x2e}},
        {0x430964,5,{0x4c,0x89,0xef,0x4c,0x89},{0x45,0x31,0xff,0xeb,0x16}},
      },
      .av_record = 1,
    },
    {
      /* From salshaikh's dumps (Discord #ghost-vr, 11-22, TGOVR's own dump mode). Every VR library has
       * 9.05's code byte for byte (the ~30 bytes that differ per library are outside the executable
       * segments). The AV service is another build, but the code around both sites is 9.05's
       * instruction for instruction (only rip-relative data addresses moved), at the same addresses,
       * with the same original bytes. Its libSceVrHand is the 7.6 MB build of 9.x: hand tracking with 80
       * MB of work memory (hand_work; see 9.60). */
      .version = 0x940, .name = "9.40",
      .libs = {
        {"libSceAgcDriver",141248,"093611ed3aa5c60aaa95476916d19d603b22fb7d3165f018c26a026473022033"},
        {"libSceAgc",366488,"d903c243c312ec851f345ffd2a40f7beafe4e97412c7dd92eaba094d3f5f290b"},
        {"libSceHmd2",1891240,"45ade5005a28ef1f0b62967a022ab7399193ceb0538fea8af5dcf90ddf11ecbc"},
        {"libSceVrTracker2",1352844,"426ef6203e61039cb435752bc5eac86a4b09be3504530fafecbfb03ba92fe075"},
        {"libSceVideoOut",244484,"4752aed45b0371bda4aa4ad8e2ff78998c999fb7ff98c32b0f1840eb213b67ae"},
      },
      .hand = {"libSceVrHand",7637412,"c55930fb55b8b9173c0d1cea402973747ea9cde5dbb5d2ecd4c4910ca27069a4"},
      .hand_work = 0x5000000,
      .hmd_sdk_plt = 0x118490, .hmd_shader_va = 0x194f00,
      .hmd_sdk_orig = {0xff,0x25,0xc2,0x60,0x07,0},
      .shader_src_dwords = 3526, .shader_out_dwords = 3878,
      .vo_layout = 0x358c4, .vo_lookup = 0x102b0, .vo_release = 0x10270,
      .vo_flags = {0x30018,0x3001c,0x30078,0x30078,0x30078},
      .av = {
        {0x4167dd,2,{0x74,0x2e},{0xeb,0x2e}},
        {0x430964,5,{0x4c,0x89,0xef,0x4c,0x89},{0x45,0x31,0xff,0xeb,0x16}},
      },
      .av_record = 1,
    },
    {
      /* From marrinerwolverine's dumps. Every library has 9.00's size; every offset and both AV
       * sites match 9.00 byte for byte; only the library builds differ. Its libSceVrHand is
       * the 7.6 MB build of 9.x (9.00's from vnall, 9.05, 9.40 and 9.60 the same code): the same API as the
       * 10.x-13.x builds (InitializeParam 0x40 bytes, GetResultParam 0x30, a result with the state at +0xc
       * and 26 joints of 0x60 bytes from +0x10, Start ignores its argument as on 10.x/11.x) except that
       * sceVrHandInitialize refuses less than 80 MB of work memory (+0x28 checked against 0x5000000), so
       * hand_work. Its shaders come from the system's model files, as on 12.x+, not from the library. */
      .version = 0x960, .name = "9.60",
      .libs = {
        {"libSceAgcDriver",141248,"d452049f96dfb1a267e3ed4c5f6790dd386304efaf440e77240dfeb2cfe43bae"},
        {"libSceAgc",366488,"df486f18acaadaacebf8cee5c4fed7a94dcc8261be569659ba7c4a3992901a3b"},
        {"libSceHmd2",1891240,"846cd8b686457f4631e44c716a47e1d13d5edcf430b4db2ba3ec15e522ddbc87"},
        {"libSceVrTracker2",1352844,"1c5448a9f319123dab31ab4ece6ad6a4002f2a7d34d98360e5d17373297d17bc"},
        {"libSceVideoOut",244484,"d2c69d7ea0cc9a3c819264c51a5c9e09118e83103b1deb5b45eb34db91ba888f"},
      },
      .hand = {"libSceVrHand",7637412,"7dc32618309397ff9ef7c744218fd95c353f86185beb76b6369414b9465c8e5d"},
      .hand_work = 0x5000000,
      .hmd_sdk_plt = 0x118490, .hmd_shader_va = 0x194f00,
      .hmd_sdk_orig = {0xff,0x25,0xc2,0x60,0x07,0},
      .shader_src_dwords = 3526, .shader_out_dwords = 3878,
      .vo_layout = 0x358c4, .vo_lookup = 0x102b0, .vo_release = 0x10270,
      .vo_flags = {0x30018,0x3001c,0x30078,0x30078,0x30078},
      .av = {
        {0x4167dd,2,{0x74,0x2e},{0xeb,0x2e}},
        {0x430964,5,{0x4c,0x89,0xef,0x4c,0x89},{0x45,0x31,0xff,0xeb,0x16}},
      },
      .av_record = 1,
    },
    {
      /* From starman's dumps (PS5 Pro). Hmd2 has 11.x's shader at 11.x's address; VideoOut's
       * enhanced attribute sets the same three globals as 9.00. The AV service's layout gate is
       * the short je of 9.00 (made a jmp) and its video-mode check is 11.x's (xor eax and a jump
       * to the exit). */
      .version = 0x1001, .name = "10.01",
      .libs = {
        {"libSceAgcDriver",174096,"7aa8b6ebf6cc981bc850ebe58e17b7cb95e16a3d98814d75b8409a717ae03cdf"},
        {"libSceAgc",366584,"6ac34d65e003e8b9d1c0dbf921fe205a42f566480fbee3d5b30061f5cbcbbf47"},
        {"libSceHmd2",1870744,"140604a0ea5483a688511c3796389fd72285e1ca0fb2b6a98b81ca053c721912"},
        {"libSceVrTracker2",1378332,"1cf3c43512126ef2bd1bfb0da848af24a82e045743cba0696696509ca546cb2b"},
        {"libSceVideoOut",244500,"2b21600219b829d98f2346c428ec60d48352d34c59b10f5ac9e9834971625b3a"},
      },
      /* starman's dump: an older build than 12.x's and 13.x's. Its 28 shaders are inside it (they
       * translate like 13.60's, with one more instruction), it reads its two models by the same ids
       * and checks the app's hand tracking flag through the unsized app info call. */
      .hand = {"libSceVrHand",2596788,"2eda662cfee68880d514595664f591d54b892409ffb96bbd2566f9d4e9b9556b"},
      .hmd_sdk_plt = 0x112fe0, .hmd_shader_va = 0x190f00,
      .hmd_sdk_orig = {0xff,0x25,0xda,0x73,0x07,0},
      .shader_src_dwords = 3526, .shader_out_dwords = 3878,
      .vo_layout = 0x358c4, .vo_lookup = 0x10450, .vo_release = 0x10410,
      .vo_flags = {0x30018,0x3001c,0x30078,0x30078,0x30078},
      .av = {
        {0x417532,2,{0x74,0x2e},{0xeb,0x2e}},
        {0x431b98,7,{0x4c,0x89,0xe7,0x4c,0x89,0xfe,0xe8},{0x31,0xc0,0xe9,0x85,0,0,0}},
      },
      .av_record = 1,
    },
    {
      /* From GametimeUK's dumps. Every offset and both AV sites match 10.01 byte for byte; only
       * the library builds differ. */
      .version = 0x1020, .name = "10.20",
      .libs = {
        {"libSceAgcDriver",174096,"fc032762c63dea429771a9d50b28136328fb73b32a9f2d0fd430e19c766eda4f"},
        {"libSceAgc",366584,"4a8e237cfb418a4046603c5ef327f6e4ecf18ef82932c01f1e58bb782f233aab"},
        {"libSceHmd2",1870744,"6ffd3e348b77985a5c086d0231c76ae69c04f1ac962bfa19267582590d5d4989"},
        {"libSceVrTracker2",1378332,"d89cf984b3a1f0481d7a0992d7230900f0825be8b96b5414ee98f8b230f6c4b1"},
        {"libSceVideoOut",244500,"ec49cbb715c7b3a8abbdf0167ae3fb4c65968d411bb9c59206db2c768c7a3034"},
      },
      /* GametimeUK's and PerfectKiki's dumps: 10.01's build, only its strings moved */
      .hand = {"libSceVrHand",2596788,"bb9fdde4e03314be2dcc9a64d3ededafb42ef84083792bef0d430bf3df8fecf5"},
      .hmd_sdk_plt = 0x112fe0, .hmd_shader_va = 0x190f00,
      .hmd_sdk_orig = {0xff,0x25,0xda,0x73,0x07,0},
      .shader_src_dwords = 3526, .shader_out_dwords = 3878,
      .vo_layout = 0x358c4, .vo_lookup = 0x10450, .vo_release = 0x10410,
      .vo_flags = {0x30018,0x3001c,0x30078,0x30078,0x30078},
      .av = {
        {0x417532,2,{0x74,0x2e},{0xeb,0x2e}},
        {0x431b98,7,{0x4c,0x89,0xe7,0x4c,0x89,0xfe,0xe8},{0x31,0xc0,0xe9,0x85,0,0,0}},
      },
      .av_record = 1,
    },
    {
      /* From astrobot's dumps (Ghost-VR issue 3, TGOVR's own dump mode). Every VR library has 10.20's code
       * byte for byte, and the AV service 10.20's instruction for instruction (179272 compared: only
       * rip-relative data addresses moved), so every offset and both AV sites are 10.20's. */
      .version = 0x1040, .name = "10.40",
      .libs = {
        {"libSceAgcDriver",174096,"107f22000c368b7a4f7236b62ef0ba06fcad6d3a7916868e86ef0671cf4de90e"},
        {"libSceAgc",366584,"5db269809b628ada9978713327285162e84db8ba362bda5c255fff8b9ef62044"},
        {"libSceHmd2",1870744,"41568164f7b1a6ea1b51c6c83537f4d8968c3eca2e6ef57f074dc4c758b914de"},
        {"libSceVrTracker2",1378332,"0014c4c200b109b6089645922158455688bb6f617f181dc44406db265c570319"},
        {"libSceVideoOut",244500,"3e2943e9be6d8fc73360e413d1711256d26a7f6d7f806cf03060dbee2f8731fe"},
      },
      /* 10.20's build with its data moved (311890 instructions compared) */
      .hand = {"libSceVrHand",2596788,"9fbc592b1addd2537812518b67a6859fff331b1e82283086b3051de5266a1deb"},
      .hmd_sdk_plt = 0x112fe0, .hmd_shader_va = 0x190f00,
      .hmd_sdk_orig = {0xff,0x25,0xda,0x73,0x07,0},
      .shader_src_dwords = 3526, .shader_out_dwords = 3878,
      .vo_layout = 0x358c4, .vo_lookup = 0x10450, .vo_release = 0x10410,
      .vo_flags = {0x30018,0x3001c,0x30078,0x30078,0x30078},
      .av = {
        {0x417532,2,{0x74,0x2e},{0xeb,0x2e}},
        {0x431b98,7,{0x4c,0x89,0xe7,0x4c,0x89,0xfe,0xe8},{0x31,0xc0,0xe9,0x85,0,0,0}},
      },
      .av_record = 1,
    },
    {
      /* From Micael Azevedo's dumps. Same layout as 10.01 and 10.20 (every offset and both AV
       * sites checked); only the library builds differ. */
      .version = 0x1060, .name = "10.60",
      .libs = {
        {"libSceAgcDriver",174096,"985b4f7910e806defcb13966c783ce2abe347b1453d17d3076a3d215dd2d8e45"},
        {"libSceAgc",366584,"72c5367fbf73f46a593cc15a8f308f5b1334af35c840d4232e6cd44b38d43587"},
        {"libSceHmd2",1870744,"db68ffb98905b08534ffeb927d9317cc9cd46ba920c5cc61edd69e5b2222b64a"},
        {"libSceVrTracker2",1378332,"828a8201e40124e89a9cb0574f4b2b118982168d37bdf0218d93904d6e48ca91"},
        {"libSceVideoOut",244500,"8564bebf184a96e009dac0eadd628f8bce6973fd3203d6dcdefcb75e6b44b9a6"},
      },
      .hmd_sdk_plt = 0x112fe0, .hmd_shader_va = 0x190f00,
      .hmd_sdk_orig = {0xff,0x25,0xda,0x73,0x07,0},
      .shader_src_dwords = 3526, .shader_out_dwords = 3878,
      .vo_layout = 0x358c4, .vo_lookup = 0x10450, .vo_release = 0x10410,
      .vo_flags = {0x30018,0x3001c,0x30078,0x30078,0x30078},
      .av = {
        {0x417532,2,{0x74,0x2e},{0xeb,0x2e}},
        {0x431b98,7,{0x4c,0x89,0xe7,0x4c,0x89,0xfe,0xe8},{0x31,0xc0,0xe9,0x85,0,0,0}},
      },
      .av_record = 1,
    },
    {
      /* From Cosmo099's dumps (Discord, 11-11, TGOVR's own dump mode). Every library has
       * 11.40's size; derived from these files with astrovr/tools/fwprofile (sdkplt, shader, volayout,
       * voexport, checked first against 9.05/9.00): SDK stub, shader, VideoOut layout, lookup, release and
       * flag globals are 11.40's; the AV sites are checked by tests/fw. Its libSceVrHand (2.1 MB, the same build as 11.40's from
       * impurfect) has the API of the 10.x and 12.x builds (InitializeParam 0x40 with 60 MB of work, a
       * result of 26 joints of 0x60 from +0x10 with the state at +0xc): hand tracking on. */
      .version = 0x1100, .name = "11.00",
      .libs = {
        {"libSceAgcDriver",174016,"2e1d586a77d17133fc2bae0ca1701c7fdb333ef96381bdcb01f1a16e6265d5f8"},
        {"libSceAgc",366552,"a6428a0ef58afc9b53d46ae9d4bdc33d2b99dad8518c4f93a1e07df1c6c3b4dc"},
        {"libSceHmd2",1870808,"82009ee232d3866ed5abac0af4508c4c077d6609e33088dc5bd20bb35d609e32"},
        {"libSceVrTracker2",1378556,"11ca91b527d1dac9231eb8d2f0d787a1157610cc3bd587d85582b88d74ecd1ba"},
        {"libSceVideoOut",244964,"d7511aae0bb0cffd5a6ed31195d0baa411f200daeb6b3a03d2b5d9ba1554aae2"},
      },
      .hand = {"libSceVrHand",2172340,"7351ac2efc7ac85bcf692ef7eef81545bf998749002c3231d827778b6ed1eefd"},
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
      .hand = {"libSceVrHand",2172340,"fdc5a173c497c851af3342e476339167a860d8b65ae5389a3e07fe9f82646319"},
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
      /* From sagacity's dumps. Every offset and both AV sites match 12.20 and 12.40 byte for
       * byte; only the library builds differ. */
      .version = 0x1200, .name = "12.00",
      .libs = {
        {"libSceAgcDriver",174688,"37a1e102c590349b4d4d4867eb4db1f5b4b84dee3efa6dc80257ba00e147e8fa"},
        {"libSceAgc",366600,"26e58291f23e6a7fb63f4054c47f1a93704d3830b89530b0c060220b3ef7b89e"},
        {"libSceHmd2",853624,"13caf16b7bf77cc375f73fc32aa11cd60bcf980e26addf1d6c329b2a991ea377"},
        {"libSceVrTracker2",1411164,"e38650ac8ae1328f867ccafa9f86ef6c01cf83797746f4ff8ebd68d446f11f1c"},
        {"libSceVideoOut",244964,"cde01da0b70c56c456ce23ca34173d592e85ba815d5bcff9dec0e02049e57626"},
      },
      /* sagacity's dump: 13.60's size, its own build, the same 438 import and export NIDs */
      .hand = {"libSceVrHand",1169572,"91a8d332ccc973724155de4e084e894fbd0cbcbc3e2d02bee502481580220c55"},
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
      /* From Vince559's dumps. Same layout as 12.00 and 12.20 (every offset and both AV sites
       * checked); only the library builds differ. */
      .version = 0x1202, .name = "12.02",
      .libs = {
        {"libSceAgcDriver",174688,"2c45cb5861a1c4559e21e88e93a8516a2553787855c1561adf7b3c25beb55208"},
        {"libSceAgc",366600,"30f79a9fc0ae9a26ab9805f7255822903d06d6e131d7bcee9e5bd8eaa148deac"},
        {"libSceHmd2",853624,"3f113fcf2d4fae149d6b71570b71d7fbc12f846d4b90d464077afebc8b2fc0f7"},
        {"libSceVrTracker2",1411164,"d7449f77a777bc03f55381615b1a89f32c9fc2e00499b4ac303c0919157e88d4"},
        {"libSceVideoOut",244964,"521f8b5d286be18cc20a64e000d77465b195c050e6936136c6518dc95fbd999a"},
      },
      /* Vince559's dump (Discord 11-04): VrHand's "12.0.0.0 build 376" with 13.60's size, the same
       * 427 imports and 13 exports as 13.60's; its shaders come from the console's own models */
      .hand = {"libSceVrHand",1169572,"e286e08d10e6cbf65a7bc645ea59afbe07a4032616b954fb5dba9f32aa29c51e"},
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
      /* From Und3adShr3d's dumps. Every offset and both AV sites match 12.40 byte for byte; only
       * the library builds differ. No libSceVrHand dump yet, so no hand tracking. */
      .version = 0x1220, .name = "12.20",
      .libs = {
        {"libSceAgcDriver",174688,"22ce3a3bf5e7d4e106ce9e601cd7e756bc8631262e1c9f839d692d366acb4a5e"},
        {"libSceAgc",366600,"c1b1b49cc211420587f950b7194c46fe63873209f44b52f7bc900748d81ed520"},
        {"libSceHmd2",853624,"767cb7c0181b48764a89d7e483b63f349d567a1ba5b67c0d4bdfb53ce1b3b033"},
        {"libSceVrTracker2",1411164,"552ddb60df7f704cab4153f5ab659a9500bbd1b0780b6d9e91c75d37b89fd60a"},
        {"libSceVideoOut",244964,"728fbabef7356b1200f5752da554a3c2e11328082d112908fcfa9b10d3c03c8e"},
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
      /* From my2centsurwelc's dumps (Discord, 11-07). 13.40's layout: the same shader address,
       * VideoOut layout and flags, AV sites 0x40 and 0x20 earlier with the same bytes around
       * them; its own Hmd2 SDK stub, VideoOut lookup/release and Hmd2 shader (3526 dwords, as
       * 9.60's). libSceVrHand has 13.40's size and the same 438 NIDs: hand tracking on. */
      .version = 0x1260, .name = "12.60",
      .libs = {
        {"libSceAgcDriver",174688,"5250e95be0174a20874ab11df723a6608071965eaaf024b5fe134eff6b78201b"},
        {"libSceAgc",366600,"c6010cfc981fe6c12c1a74a3d2df28f2e5d9796cf07b405faa1a4760c5f7a993"},
        {"libSceHmd2",853624,"13b6bb47e810321b088b68db262d27979447cac2a65dc6d933f79fe5a33d4310"},
        {"libSceVrTracker2",1411164,"bbcae6c5c009115830e0456cd008eda14c7e22de0890b56d3b6b6b0aad708094"},
        {"libSceVideoOut",244964,"64808f04e75d6893c1626405a1a409810c78ac5163dac8bf899236a466a55601"},
      },
      .hand = {"libSceVrHand",1169572,"2005a0841aaa4d0cddb158f36ef71ee6b89d1cb44bb9861facbb1e3f3c3b6efd"},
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
      /* From H1Vltg3's (Pro, Discord #ps5vr, 11-09, the first), Charley's (fat) and Dark's (slim) dumps,
       * byte-identical to each other. 12.60's code: Agc, AgcDriver, Hmd2, VideoOut and VrTracker2 differ from 12.60's by 25-26
       * version/build bytes, Hmd2's SDK stub and shader are the same bytes, both AV sites hold the same
       * bytes with the same 128 around them; libSceVrHand is 12.60's size with its strings moved: hands on. */
      .version = 0x1270, .name = "12.70",
      .libs = {
        {"libSceAgcDriver",174688,"84aae5073582513dd489379cdee05644f47025f835b10adacfed5ac8aa5402e0"},
        {"libSceAgc",366600,"ac6c018066efcf50c4dd871b59e02de97b5c1c743ee4df2789b3185c59dab52d"},
        {"libSceHmd2",853624,"de704245d9ed1112c33d5aa65ef03045215e30ac8720aa4a879f15ef6c9fa731"},
        {"libSceVrTracker2",1411164,"bf14572175e9964fc4c5f2f234ed129ba5fccbe1faf3ca7a9083e3730f1a3be0"},
        {"libSceVideoOut",244964,"de692ea21d41ca19acb4533cc3cb83b5dc68aa5713ba818c3171b9912f764b08"},
      },
      .hand = {"libSceVrHand",1169572,"8187c3efcb20bad4fe0171c1a5d0ae127ba02ef91961f46e75506c740da6c647"},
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
      /* From deadhead's dumps. Every offset and both AV sites match 13.20 and 13.60 byte for
       * byte; only the library builds differ. No libSceVrHand dump yet. */
      .version = 0x1300, .name = "13.00",
      .libs = {
        {"libSceAgcDriver",174736,"6f1736fce45fbbceeda58bd2ff472567ec43e6a013680ad984abb9c2d0c629b1"},
        {"libSceAgc",383048,"35d0faf8f783124ab08540c365b981275c0fc6489879492050379aa6a9ef6286"},
        {"libSceHmd2",853624,"8c4619b9b9b3a9740fbb5b5d2ab7e3c249ba757da18522cac2a5f6e79b8ba9bb"},
        {"libSceVrTracker2",1411164,"68c93be463b75069c4b8ee3c64dec11df067520af6d0544246ce2c9bdfa09b77"},
        {"libSceVideoOut",244964,"3e5539c91df22b2290eff8e31a60b3d9dbaf2a7a65381cd45db2cfb2e8735860"},
      },
      /* fwadfthy's dump (Discord 11-06): 13.60's build with its strings moved (1697 bytes differ, all
       * in rip-relative string addresses); the same imports and exports */
      .hand = {"libSceVrHand",1169572,"eeb0f5d7a3f7978db239b0e44241c88c0d4fbb8430e25d412a2a836b01fc7cb4"},
      .hmd_sdk_plt = 0x67a30, .hmd_shader_va = 0x9cf00,
      .hmd_sdk_orig = {0xff,0x25,0x82,0xc8,0x02,0},
      .shader_src_dwords = 3501, .shader_out_dwords = 3853,
      .vo_layout = 0x358d4, .vo_lookup = 0x10400, .vo_release = 0x103c0,
      .vo_flags = {0x3007c,0x30018,0x30080,0x30084,0x30088},
      .av = {
        {0x41739b,6,{0x0f,0x84,0xfd,0,0,0},{0x66,0x0f,0x1f,0x44,0,0}},
        {0x431ed8,7,{0x4c,0x89,0xe7,0x4c,0x89,0xfe,0xe8},{0x31,0xc0,0xe9,0x85,0,0,0}},
      },
      .av_record = 1,
    },
    {
      /* From Izzysin's dumps. Every offset and both AV sites match 13.60 byte for byte; only the
       * library builds differ. av_record is set in case its AV service records the game as PS VR1
       * like 12.x (the check finds nothing to change otherwise). */
      .version = 0x1320, .name = "13.20",
      .libs = {
        {"libSceAgcDriver",174736,"88bc6eccae865dd06ca48b29a11c4528f2a7ec124f05349151977d1d01a21253"},
        {"libSceAgc",383048,"deaedd02cbd0df28bdbf3c5c536ccbe19d9e4d9a4b8df844c7ca1b3d48b1f664"},
        {"libSceHmd2",853624,"13b7d3dc068a963936d1692e094ac993bd52602fb5f146a5340b0f0f20775925"},
        {"libSceVrTracker2",1411164,"02bbe0428bfcf7534491dd3b468156b8c5ce09d26f8addbd7b4fa61ab5e724f1"},
        {"libSceVideoOut",244964,"b3de5201f21ed58ae244bcb3e43a411f34626cf7d665286ce3440d103cf54bc8"},
      },
      /* Izzysin's dump: 13.60's size, its own build, the same 438 import and export NIDs */
      .hand = {"libSceVrHand",1169572,"d91547dc56c719d80be06ef11efb8e5d2f7091bb2512c10b4e85948873ce3aa9"},
      .hmd_sdk_plt = 0x67a30, .hmd_shader_va = 0x9cf00,
      .hmd_sdk_orig = {0xff,0x25,0x82,0xc8,0x02,0},
      .shader_src_dwords = 3501, .shader_out_dwords = 3853,
      .vo_layout = 0x358d4, .vo_lookup = 0x10400, .vo_release = 0x103c0,
      .vo_flags = {0x3007c,0x30018,0x30080,0x30084,0x30088},
      .av = {
        {0x41739b,6,{0x0f,0x84,0xfd,0,0,0},{0x66,0x0f,0x1f,0x44,0,0}},
        {0x431ed8,7,{0x4c,0x89,0xe7,0x4c,0x89,0xfe,0xe8},{0x31,0xc0,0xe9,0x85,0,0,0}},
      },
      .av_record = 1,
    },
    {
      /* From damimimi's dumps. Every offset and both AV sites match 13.60 byte for byte; only
       * the library builds differ. */
      .version = 0x1340, .name = "13.40",
      .libs = {
        {"libSceAgcDriver",174736,"1d3c11ad4223ef7a405a3a643996799d07f7b287af41e1e208ccab242965b725"},
        {"libSceAgc",383048,"951b7d52952523acd2e49603ad0b5d4aa25d5b267a5bbdca18ad0bba2c581724"},
        {"libSceHmd2",853624,"fc36c37a5ac0e6cd69ba39d43af2870ad5366ad595687f2ad2c60c1463049e9d"},
        {"libSceVrTracker2",1411164,"815694d038f752c3c22b6b8aff09681e026d82de4f56512733dc1335545a4c2a"},
        {"libSceVideoOut",244964,"51036dd873f8c6f6a63ff45557e454277db0f53d511f2605b2640f5125caf018"},
      },
      /* damimimi's dump: 13.60's size, its own build, the same 438 import and export NIDs */
      .hand = {"libSceVrHand",1169572,"79f6fbd5cfde548d18d71134c8d3bb544192a3eb540a1fe826f6ed734c7ccfac"},
      .hmd_sdk_plt = 0x67a30, .hmd_shader_va = 0x9cf00,
      .hmd_sdk_orig = {0xff,0x25,0x82,0xc8,0x02,0},
      .shader_src_dwords = 3501, .shader_out_dwords = 3853,
      .vo_layout = 0x358d4, .vo_lookup = 0x10400, .vo_release = 0x103c0,
      .vo_flags = {0x3007c,0x30018,0x30080,0x30084,0x30088},
      .av = {
        {0x41739b,6,{0x0f,0x84,0xfd,0,0,0},{0x66,0x0f,0x1f,0x44,0,0}},
        {0x431ed8,7,{0x4c,0x89,0xe7,0x4c,0x89,0xfe,0xe8},{0x31,0xc0,0xe9,0x85,0,0,0}},
      },
      .av_record = 1,
    },
    {
      /* From js's dumps. Every offset and both AV sites match 13.60 byte for byte; only the
       * library builds differ. av_record is set as on 13.20 (the check finds nothing to change
       * if this AV service doesn't record the game as PS VR1). */
      .version = 0x1342, .name = "13.42",
      .libs = {
        {"libSceAgcDriver",174736,"78d5ad5fb70cc874b88841035218963a063199c4513607fa8f87242b66b6277b"},
        {"libSceAgc",383048,"6bae17e07ce4661d306009cc3d83e8524e86a7e8123864340874d5acb2420601"},
        {"libSceHmd2",853624,"823f9556c32ff7743032ae43007e7adda54c640662a4e0b752be0f33acb7fe21"},
        {"libSceVrTracker2",1411164,"9021b8d6d5e01135e96b125e414e97e7ccc81006c3f64c459ad79daa377893ec"},
        {"libSceVideoOut",244964,"975b229324655a2d2a945c755fc0339e7feecb62863efc28ad3b2d91a95ad215"},
      },
      /* js's dump: 13.60's size, its own build, the same import and export NIDs */
      .hand = {"libSceVrHand",1169572,"8d211358c9e9a632d7289d7a5dcbb73ec3193a734cea20caa7ee4111d7295dcc"},
      .hmd_sdk_plt = 0x67a30, .hmd_shader_va = 0x9cf00,
      .hmd_sdk_orig = {0xff,0x25,0x82,0xc8,0x02,0},
      .shader_src_dwords = 3501, .shader_out_dwords = 3853,
      .vo_layout = 0x358d4, .vo_lookup = 0x10400, .vo_release = 0x103c0,
      .vo_flags = {0x3007c,0x30018,0x30080,0x30084,0x30088},
      .av = {
        {0x41739b,6,{0x0f,0x84,0xfd,0,0,0},{0x66,0x0f,0x1f,0x44,0,0}},
        {0x431ed8,7,{0x4c,0x89,0xe7,0x4c,0x89,0xfe,0xe8},{0x31,0xc0,0xe9,0x85,0,0,0}},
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
