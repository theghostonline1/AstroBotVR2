#!/bin/sh
# The hand-off thread's view in a `frames` trace (trace5 builds and later): each pass (`hp:`),
# its verdict (`hv:`), and the frames handed over around each LATE verdict.
#   tools/handoff.sh <log>
awk '
/^ft: / { n++; t[n]=$4; gpu[n]=$6; next }
/^hp: / { p++; pf[p]=$2; pt[p]=$4; pfl[p]=$6; pa[p]=$8; pb[p]=$10; next }
/^hv: / { v++; vf[v]=$2; vs[v]=$4; vb[v]=$6; va[v]=$11; vw[v]=$13; vv[v]=$14; if ($14=="LATE") late++; W[vw[v]>=0?int(vw[v]/1000):-1]++; if (vw[v]>=0) { ws+=vw[v]; wn++ } next }
END {
  printf "%d passes, %d verdicts, %d LATE; mean wait pass->build %.0f us over %d\n", p, v, late, (wn?ws/wn:0), wn;
  printf "wait histogram (ms): "; for (i=-1;i<=20;i++) if (W[i]) printf "%d:%d ", i, W[i]; printf "\n\n";
  for (k=1;k<=v;k++) if (vv[k]=="LATE") {
    f=vf[k]; j=0; for (q=1;q<=p;q++) if (pf[q]==f) j=q;
    printf "LATE %s: passed at %s, %d us after flip %s (after %s), build then had %s; verdict: seen %s built %s wait %s\n", f, pt[j], pt[j]-pfl[j], pfl[j], pa[j], pb[j], vs[k], vb[k], vw[k];
    for (q=j-3;q<=j+2;q++) if (q>=2 && q<=p) printf "    pass %s at %s (dt %d) %d us after its flip, build had %s\n", pf[q], pt[q], pt[q]-pt[q-1], pt[q]-pfl[q], pb[q];
  }
}' "$1"
