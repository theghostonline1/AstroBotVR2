#!/bin/sh
# Walks a `frames` trace (test.txt `frames`): each repeated refresh with the frames handed over
# around it (aligned by time), the hand-over interval, the agent's GPU time, the game's size, and
# (trace2 builds) the frame timer's decision: since the flip, the estimate, the delay, refreshes
# aimed, the late-pass flag and the release count.
#   tools/tracewalk.sh <log> [frames before (5)] [frames after (2)]
log=$1; before=${2:-5}; after=${3:-2}
awk -v B="$before" -v A="$after" '
/^ft: / { n++; id[n]=$2; t[n]=$4; gpu[n]=$6; lv[n]=$8;
  sub_[n]=0; eop[n]=0; x[n]=""; est[n]=""; give[n]=""; k[n]=""; late[n]=""; rel[n]="";
  for (i=13;i<=NF;i++) { if ($i=="sub") sub_[n]=$(i+1); if ($i=="eop") eop[n]=$(i+1); if ($i=="x") x[n]=$(i+1); if ($i=="est") est[n]=$(i+1); if ($i=="give") give[n]=$(i+1); if ($i=="k") k[n]=$(i+1); if ($i=="late") late[n]=$(i+1); if ($i=="rel") rel[n]=$(i+1) }
  next }
/^fr: again/ { r++; rt[r]=$5; next }
END {
  for (q=1; q<=r; q++) {
    T=rt[q]; i=1; while (i<n && t[i+1] <= T) i++;
    printf "\nrepeat %d at %d: last hand-over %d us before it (frame %s)\n", q, T, T-t[i], id[i];
    for (j=i-B; j<=i+A; j++) if (j>=2 && j<=n)
      printf "  %s %6s dt %5d gpu %5d lv %s  sub+%-5d eop+%-5d  jit x %-5s est %-5s give %-5s k %s late %s rel %s\n", (j==i?">":" "), id[j], t[j]-t[j-1], gpu[j], lv[j], (sub_[j]?sub_[j]-t[j-1]:0), (eop[j]?eop[j]-t[j-1]:0), x[j], est[j], give[j], k[j], late[j], rel[j];
  }
  printf "\n%d frames, %d repeats\n", n, r
}' "$log"
