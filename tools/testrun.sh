#!/bin/sh
# A run on the console without a player (payload/main.c: the control port's `launch` and
# `kill`; the agent's test mode, test.txt): the resident payload is asked to leave, this one is
# sent, the game is started, left to the pad.txt script (or the player) for a while, closed,
# and the log is pulled.
#
#   tools/testrun.sh <payload.elf> <seconds> <out.log> ["record|replay worn"] [pad.txt] [head.txt]
#
# The game must be closed. The test words go to /data/astrobotvr2/test.txt (none: the file is
# removed, an ordinary start). pad.txt is the `pad:` lines of a recorded run without the prefix
# (tools/padscript.sh makes it from a log). PS5_HOST overrides the console's address; PS5_REUSE=1
# keeps the resident instance (the same build) instead of swapping it: every swap is the moment
# the console has gone down in. PS5_PAYLOADS is the payload.elf processes `ps` should show (1;
# 2 with another project's payload resident, say SummerLessonVR2's on port 9088).
set -u
HOST=${PS5_HOST:-192.168.68.103}
FTP="ftp://$HOST:2121"
DIR="/data/astrobotvr2"
elf=$1
secs=$2
out=$3
words=${4:-}
pad=${5:-}
head=${6:-}

say() { printf '%s %s\n' "$(date +%H:%M:%S)" "$*"; }
ctl() { printf '%s\n' "$1" | nc -w 5 "$HOST" 9087; }
log_tail() { curl -s -m 10 "$FTP$DIR/agent.log" | tail -n "${1:-5}"; }

# 1. the game closed
if curl -s -m 10 "$FTP/mnt/sandbox/pfsmnt/" | grep -q CUSA12392; then
  say "the game is open (CUSA12392 mounted): close it first"
  exit 1
fi

# 2. the resident instance asked to leave (refused while it serves a game)
reuse=${PS5_REUSE:-}
if [ -n "$reuse" ] && [ "$(ctl probe)" = yes ]; then
  say "keeping the resident instance"
elif [ "$(ctl probe)" = yes ]; then
  say "an instance is resident: asking it to quit"
  r=$(ctl quit)
  if [ -n "$r" ]; then
    say "refused: $r"
    exit 1
  fi
  i=0
  while [ "$(ctl probe)" = yes ]; do
    i=$((i + 1))
    [ $i -gt 20 ] && { say "it did not leave"; exit 1; }
    sleep 1
  done
  # its port closes before its process is gone: a payload sent in that moment is loaded over
  # a resident one, which has brought the console down (four times)
  sleep 5
fi

# 3. the settings, and a fresh log
if [ -n "$words" ]; then
  printf '%s\n' "$words" | curl -s -m 10 -T - "$FTP$DIR/test.txt" || exit 1
else
  curl -s -m 10 "$FTP/" -Q "DELE $DIR/test.txt" > /dev/null 2>&1
fi
if [ -n "$pad" ]; then
  curl -s -m 10 -T "$pad" "$FTP$DIR/pad.txt" || exit 1
fi
if [ -n "$head" ]; then
  curl -s -m 10 -T "$head" "$FTP$DIR/head.txt" || exit 1
fi
curl -s -m 10 "$FTP/" -Q "DELE $DIR/agent.log" > /dev/null 2>&1

# 4. the payload
if [ -z "$reuse" ] || [ "$(ctl probe)" != yes ]; then
  say "sending $elf"
  nc -w 5 "$HOST" 9021 < "$elf" > /dev/null &
  ncpid=$!
  i=0
  while [ "$(ctl probe)" != yes ]; do
    i=$((i + 1))
    [ $i -gt 30 ] && { say "the payload did not come up"; kill $ncpid 2> /dev/null; exit 1; }
    sleep 1
  done
  sleep 3
  kill $ncpid 2> /dev/null
fi
payloads=$(ctl ps | grep -c payload.elf); expect=${PS5_PAYLOADS:-1}
if [ "$payloads" != "$expect" ]; then
  say "$payloads payload.elf processes, $expect expected (a stray injector?): not launching"
  ctl ps | grep "payload.elf\|elfldr"
  exit 1
fi

# 5. the game
say "launch: $(ctl launch)"
end=$(($(date +%s) + secs))
while [ "$(date +%s)" -lt "$end" ]; do
  left=$((end - $(date +%s)))
  [ $left -gt 30 ] && sleep 30 || sleep "$left"
  say "$((end - $(date +%s))) s left: $(log_tail 1 | cut -c1-110)"
done

# 6. closed, the log pulled
say "kill: $(ctl kill)"
i=0
until log_tail 30 | grep -q "game gone"; do
  i=$((i + 1))
  [ $i -gt 60 ] && { say "no 'game gone' in the log yet"; break; }
  sleep 1
done
curl -s -m 60 "$FTP$DIR/agent.log" > "$out"
curl -s -m 10 "$FTP/" -Q "DELE $DIR/test.txt" > /dev/null 2>&1 # (read once by the payload anyway)
say "log: $out ($(wc -l < "$out" | tr -d ' ') lines)"
grep -n "launch:\|kill:\|test:\|hmd: \|headset\|game gone\|hooks live\|load failed\|entry point\|through the traps\|resolution:" "$out" | tail -40
say "$(grep -c '^pad: [0-9]' "$out") pad lines and $(grep -c '^head: [0-9]' "$out") head lines recorded"
