# AstroBotVR2

[![Buy Me a Coffee](https://img.shields.io/badge/Buy_Me_a_Coffee-Support_this_project-8466FF?style=for-the-badge&logo=buymeacoffee&logoColor=white)](https://buymeacoffee.com/theghostonline) [![Ko-fi](https://img.shields.io/badge/Ko--fi-8466FF?style=for-the-badge&logo=kofi&logoColor=white)](https://ko-fi.com/theghostonline) [![Discord](https://img.shields.io/badge/Discord-%23astrobot--vr2-8466FF?style=for-the-badge&logo=discord&logoColor=white)](https://discord.gg/EDgef9yqbF)

Play **Astro Bot Rescue Mission** (the PS4 PS VR game) on **PlayStation VR2**,
on a jailbroken PS5.

The game itself is not modified. A payload hooks the running PS4 game, answers
its PS VR calls, and sends the frames it renders to PS VR2 through the PS5's
own VR system libraries, with full head tracking. The game runs at 90 fps
with PS VR2 at 90 Hz, a new frame for every refresh of the headset (or, if you
prefer, at 60 fps reprojected to 120 Hz, the way the original ran on PS VR).

> Homebrew. Not affiliated with or endorsed by Sony. You need your own copy of
> the game; nothing from it is included here.

## Status

Working on my console from start to finish: menus, levels, head tracking and
the controller.

- Head tracking (rotation and position) from the PS VR2's own tracking,
  including how fast your head moves, so headbutts land
- 90 fps: PS VR2 in its 90 Hz mode and a new frame from the game for every
  refresh, with the game's clock following its frames so it runs at its
  proper speed (see Frame rate)
- The TV shows what the headset shows, like PS VR did
- Sound only goes to the headset's earphones, so the TV stays quiet like it
  does with PS VR2 games
- Taking the headset off pauses the game, putting it back on carries on
- The PS VR2 field of view: the game is told the headset's real lens angles,
  so the picture fills the view at the right scale
- A sharper picture: the game draws each eye at up to 2400x2560 instead of its
  own 1440x1536, more of its pixels than the headset has, stepping down a size
  in the busiest scenes to hold 120 fps (see Resolution)
- The controller: the game's in-world DualShock 4 follows your controller's
  orientation (a DualSense works)
- Hand tracking: hold the controller with both hands and the in-game one sits
  between them and moves with them, using the PS VR2's own cameras (13.60 and
  12.40)
- Eye distance from your PS VR2's lens setting (used from the second time you
  start the game, since the game asks for it before the headset is up)
- No PS VR, PS Camera or setup dialog needed: the game sees a connected PS VR

Known limits:

- Only **CUSA12392 version 1.00** (the EU release, as it comes on the disc
  or without updates) is recognised. Other versions and regions are not
  supported yet. If you start one, a notification tells you which copy it
  found.
- Firmware **13.60, 13.20, 12.40, 11.60, 11.40, 9.00, 7.61 and 5.50**, plus
  **13.42, 13.40, 13.00, 12.70, 12.60, 12.20, 12.02, 12.00, 10.60, 10.20, 10.01, 9.60, 8.40 and 7.40** (not tested on a console yet).
  [docs/FIRMWARE-11.60.md](docs/FIRMWARE-11.60.md)
  has what each one needs. Firmware from before PS VR2 came out (like 4.03) doesn't have the
  PS VR2 parts of the system at all, so it can't work there.
- Only Astro Bot. Other PS VR games each need their own work.
- Hand tracking only works with **both hands** on the controller for now.
  With one hand the PS VR2 loses track of it most of the time, so the
  controller goes back to its fixed spot in front of you. You can move that
  spot (see Controls).
- Hand tracking is on firmware **13.60**, **13.42**, **13.40**, **13.20**, **13.00**, **12.70**, **12.60**,
  **12.40**, **12.02**, **12.00**, **10.20** and **10.01** only for now (13.42, 13.40, 13.20,
  12.70, 12.60, 12.02, 12.00, 10.20 and 10.01 not tested on a console yet; on the one 13.00
  console tested it runs but rarely finds a hand, still being looked into). On other
  firmware the controller stays at its fixed spot and only its rotation is
  live, like before. Each firmware needs one file to get it, see below.
- When the game shows its pause menu, the TV shows the headset view rather
  than the 2D menu a PS4 put on the TV.

## Requirements

- A PS5 on firmware 13.60, 13.42, 13.40, 13.20, 13.00, 12.70, 12.60, 12.40, 12.20, 12.02, 12.00, 11.60, 11.40, 10.60, 10.20, 10.01, 9.60, 9.00, 8.40, 7.61, 7.40 or 5.50, jailbroken, with kstuff (the payload loads
  fake-signed system libraries into the game) and an ELF payload loader
  (Payload Manager, etaHEN or elfldr on port 9021)
- Astro Bot Rescue Mission, CUSA12392 v1.00, installed
- PS VR2, connected and set up

## Install and play

1. Send `astrobotvr2.elf` to your payload loader, or add it to your autoload
   list. It stays running in the background and waits for the game. Sending
   it after the game has started works too, even with the "connect PS VR"
   message already on screen.
2. The first time, it builds the PS VR2 libraries and the reprojection shader
   from your own console's firmware into `/data/astrobotvr2`. This takes a few
   seconds and only happens once.
3. Put the headset on and start Astro Bot from the home screen. If PS VR2 is
   off, a notification asks you to turn it on and the game goes to the
   headset once it's on.

Your seat (where the game thinks you sit, and which way is forward) is set
from where your head is when the game starts, and again when you put the
headset on, on your first press of X, and whenever you hold OPTIONS for a
second. So if the game was started with the headset off, it still lines up
once you're wearing it. On the "fit roughly inside the silhouette" screen, sit
still facing forward; if it doesn't go on by itself, hold OPTIONS.

## Controls

On top of the game's own controls (OPTIONS works as it did on a PS4 with
PS VR, the rest comes from AstroQuest):

- **Hold OPTIONS for a second**: reset the view. Where you sit and where you
  look become the centre, and the controller counts as pointing straight
  ahead again.
- **First press of X**: takes your seat where you are (you've settled by then).
- **R1**: a swipe forward on the touchpad, once a press: shoots the hook,
  throws the stars (the last boss wants them faster than a thumb swipes) and
  opens the chests. R1 still reaches the game, and a finger on the touchpad
  works as before. With the hook or the stars in hand, L2 makes the same
  swipe (see Triggers).

With **L1 held** (the game doesn't use L1 while you play), these don't reach
the game:

- **Right stick left or right**: turn the view 30 degrees that way, for when
  you can't turn round where you sit.
- **D-pad**: move where the in-game controller hangs, 2 cm a press (up, down,
  left, right). **Circle** brings it closer, **square** moves it further away.
- **Triangle**: switch between your own spot and the standard one (17 cm
  below and 50 cm in front of your eyes, where the game's calibration wants
  it). Your own spot is forgotten when the game closes.

A log of each session is written to `/data/astrobotvr2/agent.log`. If
something doesn't work, that file is the first thing to look at (and to
attach to an issue).

Sending the payload again replaces the copy that's running. It is safe to do
while the game is open: the new copy carries on with the game as it is.

## Other firmware and game versions

Every firmware needs its own profile. On a firmware without one, just load
`astrobotvr2.elf`: it saves the files I need, already decrypted, to
`/data/astrobotvr2/firmware-<your firmware>` and tells you so. Send me that
folder. Until then the game starts as it would on a PS4 and asks you to set up
the camera and the original PS VR; that's expected. Files copied straight off
the system with a file manager or most FTP servers come out encrypted and
can't be used. For another version or region
of the game, send the `eboot.bin` and `sce_sys/param.sfo` from your dump and the
notification it shows. Post them in a private thread in #private-support on [Discord](https://discord.gg/PU9Er858Qp), not in a public channel or an issue.

Hand tracking is added per firmware too. On a supported firmware that doesn't
have it yet, the payload saves
`/data/astrobotvr2/firmware-<your firmware>/libSceVrHand.sprx` once and tells
you. Send that file the same way.

To help test, pick the Tester role and your firmware in Channels & Roles on [Discord](https://discord.gg/PU9Er858Qp), then post in #astrobot-vr2-testing.

## Building

Needs the [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk), LLVM
(clang and ld.lld) and Python 3:

    export PS5_PAYLOAD_SDK=~/ps5sdk/opt/ps5-payload-sdk
    make RELEASE=1

The output is `payload/astrobotvr2.elf`. Without `RELEASE=1` it is the test build,
which plays the same but can also run the game without a player and record
what the frames do ([docs/TESTING.md](docs/TESTING.md)); a release build has none
of that. The in-game part (`agent/`) is built
first and embedded in it. The GPU shaders' headers (`agent/mirror_gcn.h`,
`agent/filter_gcn.h`) are checked in; rebuilding them after changing their
sources also needs LLVM's `llvm-mc`, `llc` and `llvm-objcopy` with the AMDGPU
target (Homebrew's LLVM has it).

- `agent/` runs inside the game: the PS VR emulation (`hooks.c`, `vr.c`), the
  PS VR2 output and tracking (`vr2.c`), the GPU compatibility layer (`gen1.c`),
  the PS5-library fixes (`ps5compat.c`), the TV picture (`mirror.c`, with
  its GCN shader in `mirror.s`), hand tracking (`hand.c`), sharpening and FXAA
  (`filter.c`, its shader built from `tools/gpu/filter.c`), anisotropic
  filtering (`aniso.c`) and the DualSense's triggers (`pads.c`).
- `payload/` is the loader: it builds the libraries and the shader on first
  run (`prepare.c`, `fself.c`, `rdna2gcn.c`, `selfpager.c`), puts the agent
  into the game (`main.c`, `pt.c`) and serves its requests.
- `tools/gen_nids.py` writes the NID tables from `agent/*.def`,
  `tools/gen_rdna2gcn_tables.py` writes the shader translator's opcode table
  from `llvm-mc` encodings, and `tools/gcn_asm.py` assembles `agent/mirror.s`.

## Hand tracking

The PS VR2 tracks your hands with its own cameras, through a system library
my other project [PS5VR](https://theghostonline.dev/theghostonline/PS5VR) runs in a native app.
Here it runs inside the PS4 game. Its neural networks are 27 GPU shaders made
for the PS5's GPU, so they're translated to run in the game's PS4-mode GPU
context, the same way the reprojection shader is. On 10.x the library is an
older build with 28 shaders of its own, translated the same way.

When both palms are seen around the controller, the in-game controller sits
between them (AstroQuest's rule) and turns with the line between your hands.
Take your hands out of view, or let go with one, and it stays where they left
it for two seconds (or as long as you hold it still), then glides back to its
spot; it glides into your hands again when they're seen.

Nothing to set up. The first start after updating takes a few seconds longer
while the payload prepares the library. To turn it off, put `0` in
`/data/astrobotvr2/hands.txt`: the controller then stays at its spot and only
its rotation is live.

## Resolution

On a PS4 Pro the game draws each eye at up to 1440x1536, and PS VR2's panels
are 2000x2040, so the picture was stretched to fill them. Now the game draws at
up to 2400x2560 an eye: every size its variable resolution moves between
(816x870 to 1440x1536) grows by the same factor, the pictures it hands to the
headset with the largest, and the memory they take with them (its render-target
pools and the graphics memory they come from). The game then draws everything
at that size itself: a sharper picture, not an enlarged one, and at 2400 more
pixels than the panels have, scaled down to them. Where a scene is heavier, the
game steps down a size (to 1600 at the least, see Frame rate): on a 12.40
console with the same 150 s of play replayed, 119.5 fps or more in every 10 s
window, no frame lost, 2400 about 40 % of the time.

To pick another size, put its width in `/data/astrobotvr2/resolution.txt`: from
1441 to 2400 (the height follows; 2000 matches the panels and steps down less
often), or `off` (or `0`) for the game's own 1440x1536. It is
read each time the game starts, so no need to send the payload again. It only
takes effect when the game is started after the payload: sent with the game
already open, the game keeps its own sizes until it is started again.

What a size costs is the GPU's time a frame, measured on a 12.40 console with
the same four minutes of play replayed (menus, then a busy stage) before the
game's own steps were set for the refresh (Frame rate): at 120 fps,
at 2000 about one frame in 1,500 is shown twice; 2048 about one in 1,000; 2400 one in
200 (half a percent, the GPU at the limit of the 8.3 ms a refresh gives it); at
90 fps, 2400 shows every frame once. Memory no longer sets the limit: PS VR2's
own buffers live in a part of the game's memory container that a PS4 game is
never told about (see `docs/HOW-IT-WORKS.md`, section 4), so the game keeps its
whole range for its scenes, and a block it is refused there is served from the
same place.

Where the game keeps its sizes and its render-target memory, and how much
memory a size takes, come from AstroQuest's PC version, which does the same in
its emulator.

## Frame rate

The game draws a frame every two refreshes of its PS VR and counts its time in
sixtieths of a second. On PS5 it is given a frame for every refresh of PS VR2
instead, and each frame its time step is set to how long its frames take on
screen, so it runs at its proper speed. Two of the game's own routines (its
physics step and the soccer robots' frame counting) are adjusted the way
AstroQuest's PC version does, so they behave as they do at 60.

The default is 120 fps at the headset's 120 Hz. Three things the game does for
PS VR stood in the way, and the agent changes each of them (see
`docs/HOW-IT-WORKS.md`, section 6): it waited 3 ms after every refresh before
starting a frame's GPU work, so the GPU had 5.3 ms of the 8.3 for work that
takes 6-7 ms in busy scenes; it only hands a finished frame over on a refresh
event, so it is woken the moment its GPU is done; and it paced on every event
it got, so only the real refreshes are counted. Measured on a 12.40 console at
2000x2136 over nine minutes of play, light scenes and busy: 119.9 fps in every
10 s window, the game at 99-100% of its speed, 0.45% of frames shown twice or
not at all.

Put `90` in `/data/astrobotvr2/framerate.txt` for 90 fps at the headset's
90 Hz mode (what earlier releases did; a 12.40 console holds it without a
missed frame), or `60` for the game's own 60 fps, reprojected to 120 Hz. Like
the resolution, it is read when the game starts. If a console's PS VR2 refuses
the 90 Hz mode, the game goes back to 60 by itself and the log says so.
`frametimer.txt` saying `0` keeps the game's own 3 ms timer at 120 (for
comparison; it judders).

The game draws its scene at one of four sizes and steps between them by its
own GPU times: down a size when a frame passes a threshold made for PS VR's
60 fps frame, back up once the next size is predicted to fit. On a PS5 those
times read about double (the game counts GPU ticks at the PS4's 800 MHz, and
the PS4-mode GPU here ticks at about 1640 MHz), so by accident its 16.7 ms
threshold was an 8 ms budget at 120 Hz, far too tight at 90, and with the
climb budget on the same line it changed size every few seconds in a stage.
The payload corrects the clock and sets both lines for the refresh: at 120 fps
the size drops when a frame passes 8.3 ms and climbs back once the next size,
predicted the game's own way, has fitted that same 8.3 ms for two seconds
(11.0 ms at 90, 16.5 at the game's own 60, where its uncorrected clock had it
shrinking the picture at half its real budget; neither is measured).
The four sizes are also evenly spaced, unlike the game's: 2400, 2136, 1864 and
1600 at 2400 (the game's were 2400, 2000, 1664 and 1360), each with the same
drop line, and a stage may go down to the smallest where the size above still
passes the line; the game allowed one size below its own.
`/data/astrobotvr2/steps.txt` saying `fine` gives 2400, 2200, 2000 and 1800
instead (closer steps, but less room in the heaviest scenes), `game` the game's
sizes. A load,
whose frames draw nothing, no longer counts towards a climb. Measured at 2400
over a recorded 13.5 minutes of play with LOD 2: 2000 or more 55 % of the time
and 1800 the rest (the busy stages), about as many pixels as a steady 1995,
with 0.08 % of refreshes repeated; the changes, about 26 a minute there, didn't
show in the headset. The game's own rules at 2000 gave about a steady 1900 with
0.07 %. `/data/astrobotvr2/budget.txt` sets the drop and climb lines in
milliseconds, the climb's optimism and its wait in the game's updates (two a
frame), `8.3 8.3 0.9 120` being the default, or says `off` for the game's own
rules; `gpuclock.txt` the GPU clock in MHz. The log names each change with the
game's own GPU times, and every 10 s the frames at each size;
`notifysize.txt` saying `1` also shows a PS5 notification at each change. This pairs with `lod.txt` and `shadows.txt` below: the
game then pays for the detail with its scene size where a scene needs it.

## Shadows and detail

The game's scene files (`data/multi_platformer/spx`) set how sharp the sun's
shadows are and when models change to their simpler forms. The payload gives
the game copies of its scene files with those values changed (the game's own
files are not touched): the detail distances doubled by default, the shadows
only with the files below. They are read when the game starts.

- `/data/astrobotvr2/shadows.txt`: `4096` (or `3072`) for sharper sun
  shadows, the ones platforms and objects cast; the game uses 2048. The game
  only accepts its own three sizes there, so the payload also changes that
  list in the game. It takes 48 MB more graphics memory for 4096 (80 MB for
  3072) and held 90 fps. The difference is there side by side but subtle in
  play.
- `/data/astrobotvr2/shadowdistance.txt`: how far sun shadows reach, in metres
  (3 to 20; the game's is 10). The shadow map is spread over that distance, so
  less is sharper close to you: 6 with 4096 is about three times as sharp as
  the game's, but shadows end 6 m away.
- `/data/astrobotvr2/lod.txt`: a factor for the distances at which models
  change to their simpler forms (the game's are 15, 20 and 25 m for the
  headset; 0.1 to 4). Without the file it is `2`: 30, 40 and 50 m, which cost
  no measurable GPU time at 2400. `1` keeps the game's own. Subtle too: the
  levels are compact, and a model 20 m away is small in the headset. (A value
  below 1, like `0.1`, makes it easy to see: models turn simple a few metres
  away.)

## Picture

Three more files, read when the game starts; each is off unless it is there:

- `/data/astrobotvr2/sharpen.txt`: sharpening of what you see in the headset,
  from `0` to `1` (AMD's contrast adaptive sharpening: soft detail gets
  sharper, edges that are sharp already are left about as they are). `0.5` is
  a good start.
- `/data/astrobotvr2/fxaa.txt`: smoothing of jagged edges (FXAA), from `0` to
  `1`; `2` is FXAA's higher-quality form, which follows long edges further
  (railings, platform edges) for a little more GPU time.
- `/data/astrobotvr2/aniso.txt`: anisotropic filtering of the game's textures,
  `2`, `4`, `8` or `16`: floors, paths and walls seen at a slant stay sharp
  further away instead of turning to a smear.

Sharpening and smoothing run on the headset's GPU queue between the game and the
headset (about 0.6 ms of GPU time a frame); a frame the game hasn't finished
drawing in time is shown as it is. A good start: `aniso.txt` 16, `fxaa.txt` 2
and `sharpen.txt` 0.5. FXAA smooths each frame's edges but not the shimmer of
thin and curved edges as you move; more sharpening makes that shimmer show
more.

## Triggers

On the DualSense, the triggers work the touchpad, as AstroQuest does: pulling
the right trigger presses it (the water cannon, the machine gun), and the left
trigger follows the gadget in hand: with the catapult at the end of a level it
pulls a finger back on the pad (let it go quickly to fire, ease it back to let
the catapult down); with the hook or the throwing stars it swipes forward,
once a pull, the swipe R1 makes. The touchpad itself keeps working. The
triggers push back too, following the gadget, as PS5 games do: with the
catapult the left one stiffens as you pull it, like the band; with the water
cannon, the machine gun and the hoover the right one resists where it starts
to fire and shakes with the game's rumble while it does; the bazooka's shot
has a hard stop; the hook and the stars resist lightly on the left, the light
on the right; with no gadget, or until the gadget is known, both are free
(where the gadget can't be known, the payload sent after the game started or
a build of the game other than the stock one, the left stiffens and the right
resists, whatever is in hand). Two
settings are read when the game starts:

- `/data/astrobotvr2/triggerpad.txt`: `0` keeps the triggers off the touchpad
  (they then get a light resistance only).
- `/data/astrobotvr2/headbuzz.txt`: the PS VR2 headset's motor, which buzzes on what happens
  to the player's head in the game (damage, something on the visor, the head in a wall, rain,
  shaking a splat off, a headbutt). `0` or `off` leaves it alone; a number 1 to 25 is a test:
  three pulses up to that level each time the headset is put on, and the head's fields logged.
- `/data/astrobotvr2/triggers.txt`: `0` leaves the triggers alone.

## How it works

The short version: the PS4 game runs in PS4 mode, with a PS4 GPU context, and
the PS VR2 libraries are PS5-only. The payload loads them into the game
anyway, makes them believe they are in a PS5 VR app, translates their GPU work
into a form a PS4-mode context can run, and sits between the game's PS VR
calls and Hmd2's reprojection.

The long version is in [docs/HOW-IT-WORKS.md](docs/HOW-IT-WORKS.md).

## Credits

- [AstroQuest](https://github.com/bigmak94/AstroQuest) by bigmak94, the PC and
  Quest port. Its research on the game (the PS VR calls it makes, the build
  check, how to seat the player and place the controller, where its scene
  sizes and render-target memory are, its frame rate and time step, the
  R1 swipe and the scene files) made this a lot faster.
- [shadPS4](https://github.com/shadps4-emu/shadPS4), for the PS VR structure
  layouts.
- John Törnblom, for the [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk),
  `pt.c` and the fake-SELF format.
- idlesauce, for [ps5-self-pager](https://github.com/idlesauce/ps5-self-pager).
- js, for the 13.42 firmware files.
- damimimi and marrinerwolverine, for the 13.40 and 9.60 firmware files, my2centsurwelc for 12.60's, PRINC3 ALI for 7.40's, and H1Vltg3, Charley and Dark for 12.70's.
- Vince559 and fwadfthy, for the 12.02 and 13.00 hand tracking files (through Ghost VR).
- sagacity and Vince559, for the 12.00 and 12.02 firmware files.
- starman, GametimeUK and PerfectKiki, for the 10.01 and 10.20 hand tracking files.
- AMD, for [FidelityFX CAS](https://github.com/GPUOpen-Effects/FidelityFX-CAS)
  (MIT licence), and Timothy Lottes, for FXAA: the sharpening and edge
  smoothing are written after them.

## Support

If you're enjoying Astro Bot in PS VR2, you can buy me a coffee.

<a href="https://buymeacoffee.com/theghostonline"><img src="https://cdn.buymeacoffee.com/buttons/v2/default-violet.png" alt="Buy Me a Coffee" height="50"></a> <a href="https://ko-fi.com/theghostonline"><img src="https://theghostonline.dev/assets/img/kofi-button.png" alt="Support on Ko-fi" height="50"></a>

Every release gets posted on Discord, and it's the quickest place to get help: [#astrobot-vr2](https://discord.gg/EDgef9yqbF).

## Licence

GPL-3.0-or-later. See [LICENSE](LICENSE) and
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
