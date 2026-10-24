# Firmware 11.60

AstroBotVR2 runs on 11.60 as well as 13.60: immersive in the headset, with
head tracking, on a console on 11.60 with Astro Bot CUSA12392 v1.00. This page
lists what differs from the 13.60 walkthrough in [HOW-IT-WORKS.md](HOW-IT-WORKS.md).

11.40 is the same as 11.60 here: its libraries are different builds (their own
hashes in the profile) but every offset in the 11.60 profile matches, checked in
11.40 dumps of the five libraries and the AV control service.

12.40 mixes the two: libSceHmd2 has 13.60's size and layout but 11.60's
reprojection shader. The AV service still records Astro Bot as PS VR1 there, so
the AV record fix runs as on 11.60. Its offsets are in the table below, each
found in 12.40 dumps rather than carried over.

## Firmware profiles

Everything that depends on the firmware is in one place, `common/firmware.h`:
a profile per firmware, picked by the payload at start. Any other firmware is
refused as before. A profile holds:

| | 11.60 | 12.40 | 13.60 |
|---|---|---|---|
| libSceHmd2 SDK-version PLT stub | `0x112e00` | `0x67420` | `0x67a30` |
| Hmd2 reprojection shader (RDNA dwords -> GCN dwords) | `0x190f00` (3526 -> 3878) | `0x9cf00` (3526 -> 3878) | `0x9cf00` (3501 -> 3853) |
| libSceVideoOut port lookup / release | `0x10170` / `0x10130` | `0x10470` / `0x10430` | `0x10400` / `0x103c0` |
| libSceVideoOut layout permission, enhanced-attribute flags | same as 13.60 | same as 13.60 | `0x358d4`, `0x3007c` ... |
| AV service layout-handler branch | `0x41733b` | `0x41735b` | `0x41739b` |
| AV service `checkVideoModeForChangeOutput` exit | `0x431f68` | `0x431eb8` | `0x431ed8` |

and the size and SHA-256 of each library on that firmware. On 11.60 and 12.40
libSceVideoOut's hash is checked too, since the agent writes into it. The AV
patches check the original bytes before writing, as before.

The prepared libraries in `/data/astrobotvr2` are tagged with the firmware
(`/data/astrobotvr2/prepared`), so they are rebuilt once after a firmware
change or after updating from an older AstroBotVR2.

The agent learns the firmware through its header: the padding word after
`ipd_um` now holds it. The header's size and layout are unchanged.

## The game's image base

On 13.60 the game's `eboot.bin` was always mapped at `0x400000`. On 11.60 it
can be mapped elsewhere (seen at `0x43be8000`), and the build check then read
zeros and reported an unknown build of Astro Bot. The payload now takes the
base from the loader's record for the game (dynlib handle 0) for the build
check, the import slots and the entry breakpoint.

## The AV service's app record

On 11.60 the game ended up on the cinematic floating screen in the headset,
although every Hmd2 and VideoOut call succeeded. The kernel log shows why. The AV
control service keeps a record of each app, with flags that include its VR
type, and builds it once, when the app launches. In those flags `0x200000`
means a PS VR1 title and `0x10` a PS VR2 title. Astro Bot is recorded as
PS VR1 (`VR:1` in the service's `-- app[...]` lines). The attribute3 bit the
payload sets comes too late: the service doesn't read it again. With a PS VR1
app in front, the service keeps the headset on the single-output USB layout
(cinematic) and never switches to the dual layout (`HDMI_USB`, "2HEADS") that
PS VR2 games get.

So on 11.60, once the game runs, the payload finds the game's record in the
service's memory (pid, appid, flags) and makes it a PS VR2 record: `0x200000`
cleared, `0x10` set. The service keeps two copies of the record, and nothing
is written unless every match is the same record. The record goes away with
the game. The kernel log then shows `layout:USB -> HDMI_USB`, `vrType(2)` and
`gen2vr=True`, as for a PS VR2 game.

On 13.60, marking attribute3 was already enough, so this step is skipped there.

## Brightness

Not firmware-specific: the game's eye textures are sRGB, and the headset
picture was much too dark. See the commit "Sample the game's sRGB eye textures
as UNORM for the headset".
