# Testing without a player

The test build (`make`, as against `make RELEASE=1`) can run the game on the console with nobody
at it: a session is recorded once (the controller and the head), then replayed as often as
needed, and the agent's log says how the frames went. Everything in the agent is off unless
`/data/astrobotvr2/test.txt` exists, so the test build plays normally otherwise; its log starts
with "a test build". A release build has none of it (`RELEASE` compiles it out: the control
port's `launch`, `kill` and `ps`, test.txt and its words, the recording, the replay, the frame
trace and the mark), and the two builds' objects are kept apart (`agent/build/test`,
`agent/build/release`).

## The control port

The payload listens on port 9087 on every interface. A connection saying:

- `quit` ends the resident payload (only while no game is served);
- `launch` starts Astro Bot through the system's launcher (refused while a game is served);
- `kill` closes the running app if it is Astro Bot; `kill <pid>` ends any process;
- `ps` lists every process (pid, parent, name): a second `payload.elf` under `elfldr.elf` is a
  stray injector, and two injectors in one game crash it;
- anything else is a probe, answered `yes`.

## Recording and replaying

`test.txt` holds words, read once per game start:

- `record`: the controller goes to the log as `pad:` lines (ms of the game's process time,
  buttons, sticks, triggers, one every 4 ms at most while something changes), the head's pose as `head:` lines (one
  every 50 ms at most while it moves);
- `replay`: the controller is made up from `pad.txt` and the head taken from `head.txt` (the
  same lines without their prefix, interpolated between samples); a real controller is ignored
  (the game's world select goes by where the controller points); hand tracking stays on;
- `worn`: the headset counts as on a head, so the game does not pause with it on the desk;
- `frames`: a line per frame handed over (`ft: <flip_arg> at <us> gpu <us> lv <size> scene <ms>
  frame <ms>`: the agent's GPU time for the frame, first command buffer to GPU done, and the
  game's size controller's fields as they stand, the frame's first submit and GPU-done times,
  the frame timer's decision for the next frame: `jit x` since the flip, `est`, `give`, `k`
  refreshes aimed past the flip, the flip's time, the late-pass flag and the release count) and
  one per repeated refresh (`fr: again <flip_arg> at <us>`), to follow a repeat back to the
  frames before it. `tools/tracewalk.sh <log>` walks them. The hand-off thread adds a
  line per pass (`hp:`: the frame, its time, the last flip's, whether within 4 ms after it, the
  frame the last build had) and per verdict (`hv:`: seen, built, the wait from the pass to the
  build, LATE or ok); `tools/handoff.sh <log>` walks those;
- `mark`: L3 and R3 pressed together put `mark #n at <s> (L3+R3)` in the log, for the player
  to note the moment something happened (a sign broken, a wall bumped); the controller buzzes
  shortly to say so. With it, every effect the game plays (but the `mup_` model loads) is
  logged with the game address it was played from (`head: effect <name> by 0x<va>`), and the
  headset motor's lines are not capped at 60: the hunt for what an event plays and from where.

The scripts come from the recording's log: `tools/padscript.sh agent.log pad > pad.txt` and
`tools/padscript.sh agent.log head > head.txt`. Pad and head must come from the same recording.

## The runner

```
tools/testrun.sh <payload.elf> <seconds> <out.log> ["replay worn"] [pad.txt] [head.txt]
```

checks the game is closed, asks the resident payload to leave and waits five seconds more
(a payload loaded while one is resident has brought the console down), sends the payload,
checks `ps` shows one, uploads the settings and scripts over FTP (port 2121), launches the
game, waits, kills it, pulls the log and prints its health lines. `PS5_REUSE=1` keeps the
resident payload when it is the same build; `PS5_HOST` names the console; `PS5_PAYLOADS` is
the number of `payload.elf` processes to expect (2 with another project's payload resident).

Never edit the runner while a run executes it: the shell reads it as it goes.

## Reading the log

Every 10 s: `hmd: N frames handed over, N shown, N shown again, N never shown; the game's GPU
up to X ms a frame`. A frame per refresh gives 1199 handed over and shown; a busy stage shows
at the GPU figure (5-8 ms); the first window counts the game's start before the headset shows
anything. The `measure120` branch has the finer instrumentation (per-refresh timing, the A/B
phases, the dumps) this was developed with.
