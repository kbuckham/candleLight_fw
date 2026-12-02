#!/bin/sh
# Host simulation of src/device/hsi_trim_g4.c: a fake HSI16 with a given
# error, trim step and drift; USB SOFs with interrupt-latency jitter,
# outliers, bursts where the USB ISR is busy (EP0 work), and a host whose
# SOF period is itself off. Each case has a limit for the worst HSI16 error
# (relative to the host) over the second half of the run, in ppm above the
# best error physically reachable under the firmware's rules (+-8 steps,
# stay in the starting block of 64 calibration codes). Each case gives that
# allowance: half a step + 300 ppm dead band, plus drift lag where relevant.
#
# Usage: tests/hsi_trim/run.sh   (needs a host gcc; exits 1 on failure)
#
# The trim model has linear steps plus the datasheet's 4-8% reversal where
# the calibration code (HSICAL = factory value + trim) crosses a multiple of
# 64; the default factory code (100) is far from a boundary.
#
# Not modelled: other non-linear steps, PLL settling after a trim change,
# effects on CAN frames in flight.
set -e
dir=$(dirname "$0")
root="$dir/../.."
tmp=${TMPDIR:-/tmp}
out=$(mktemp -d "$tmp/hsi_trim.XXXXXX")
cleanup() {
	# only the directory mktemp made: absolute, directly under $tmp
	case "$out" in
	/*/hsi_trim.??????) [ "$(dirname "$out")" = "$tmp" ] && rm -rf -- "$out" ;;
	esac
}
trap cleanup EXIT

# the real hsi_trim.h, next to the mock config.h/HAL headers
mkdir "$out/inc"
cp "$dir"/mock/*.h "$root/include/hsi_trim.h" "$out/inc/"
gcc -O2 -Wall -Werror -I "$out/inc" -o "$out/sim" \
	"$dir/sim.c" "$root/src/device/hsi_trim_g4.c" -lm

fail=0
# run "description" limit peak_allow  e0 step jitter outlier_p seconds seed [drift burst_ms burst_us host_ppm poll_us gap_every_ms gap_ms factory_cal jump_ppm cal_visible gap_after_ms]
#   limit:      worst error over the second half <= best reachable + limit
#   peak_allow: worst error over the whole run <= initial error + peak_allow
#               (how much worse than the start the controller may make it
#               on the way, e.g. wrong-way steps while learning the direction)
#   and in every case: at most OVER_MAX_MS in total spent more than 6600 ppm
#   worse than the initial error while SOFs flow (bounds the transient after
#   a discontinuity; during a SOF gap, i.e. USB suspend, CAN is paused)
run() {
	desc=$1; limit=$2; peak_allow=$3; shift 3
	res=$("$out/sim" "$@")
	worst=$(echo "$res" | sed -n 's/^worst2nd=\([0-9]*\) .*/\1/p')
	best=$(echo "$res" | sed -n 's/.* best=\([0-9]*\) .*/\1/p')
	peak=$(echo "$res" | sed -n 's/.* peak=\([0-9]*\) .*/\1/p')
	initial=$(echo "$res" | sed -n 's/.* initial=\([0-9]*\) .*/\1/p')
	over=$(echo "$res" | sed -n 's/.* over=\([0-9]*\)ms .*/\1/p')
	stale=$(echo "$res" | sed -n 's/.* stalelock=\([0-9]*\).*/\1/p')
	adj=$(echo "$res" | sed -n 's/.* adj=\([0-9]*\) .*/\1/p')
	bnd=$(echo "$res" | sed -n 's/.* bnd=\([0-9]*\) .*/\1/p')
	# after 3 steps the step size must have been measured (no "~")
	learned=1
	if [ "$adj" -ge 3 ] && echo "$res" | grep -q 'step=[0-9]*~'; then learned=0; fi
	if [ "$worst" -le $((best + limit)) ] && [ "$peak" -le $((initial + peak_allow)) ] &&
	   [ "$over" -le "$OVER_MAX_MS" ] && [ "$stale" -eq 0 ] && [ "$learned" -eq 1 ] &&
	   [ "$bnd" -ge "${MIN_BND:-0}" ]; then
		verdict=ok
	else
		verdict=FAIL; fail=1
	fi
	printf '%-4s %-38s %s\n' "$verdict" "$desc" "$res"
}

# run_hold: HSICAL readback doesn't follow the trim. The first step must be
# undone at once and adjusting stop: trim back at the start value (64),
# never worse than the initial error, status held
run_hold() {
	desc=$1; shift
	res=$("$out/sim" "$@")
	adj=$(echo "$res" | sed -n 's/.* adj=\([0-9]*\) .*/\1/p')
	tr=$(echo "$res" | sed -n 's/.* trim=\([0-9]*\) .*/\1/p')
	held=$(echo "$res" | sed -n 's/.* held=\([0-9]*\) .*/\1/p')
	peak=$(echo "$res" | sed -n 's/.* peak=\([0-9]*\) .*/\1/p')
	initial=$(echo "$res" | sed -n 's/.* initial=\([0-9]*\) .*/\1/p')
	stale=$(echo "$res" | sed -n 's/.* stalelock=\([0-9]*\).*/\1/p')
	if [ "$adj" -le 1 ] && [ "$tr" -eq 64 ] && [ "$held" -eq 1 ] &&
	   [ "$peak" -le "$initial" ] && [ "$stale" -eq 0 ]; then
		verdict=ok
	else
		verdict=FAIL; fail=1
	fi
	printf '%-4s %-38s %s\n' "$verdict" "$desc" "$res"
}

# run_noadj: the trim must not be touched at all
run_noadj() {
	desc=$1; shift
	res=$("$out/sim" "$@")
	adj=$(echo "$res" | sed -n 's/.* adj=\([0-9]*\) .*/\1/p')
	if [ "$adj" -eq 0 ]; then verdict=ok; else verdict=FAIL; fail=1; fi
	printf '%-4s %-38s %s\n' "$verdict" "$desc" "$res"
}

# wrong-way steps while learning an inverted direction: 2 steps
INV=6600
# time allowed more than two steps worse than the start: with HSICAL
# readback checked, no case should get there except through drift
OVER_MAX_MS=1200
#                                          limit  peak    e0     step jit  outl  s  seed drift burst_ms burst_us host poll gap_every gap cal jump visible
run "+0.9% fast, 0.3% step"                1800     0   9000   3000  20 0.001 30 1
run "trim direction inverted"              1800  $INV   9000  -3000  20 0.001 60 2
run "-1.2% slow"                           1800     0 -12000   3000  20 0.001 40 3
run "residual of half a step"              1800     0   7500   3000  20 0.001 40 4
run "small step (0.15%)"                   1800     0   9000   1500  20 0.001 60 5
run "big step (0.5%)"                      2800     0   9000   5000  20 0.001 40 6
run "200 us jitter, 1% outliers"           1800     0   9000   3000 200 0.01  60 7
run "+2.8%: stops at the +-8 step clamp"   1800     0  28000   3000  20 0.001 60 8
run_noadj "+4%: beyond +-3%, left alone"               40000   3000  20 0.001 60 26
run "already accurate: within dead band"    300     0      0   3000  20 0.001 30 9
run_noadj "already accurate: no change"                    0   3000  20 0.001 30 9
run "drift 20 ppm/s: dead band + 2 s lag"  1900  1900   9000   3000  20 0.001 120 10 20
run "EP0 bursts: 3 ms every 700 ms"        1800     0   9000   3000  20 0.001 60 11 0 700 3000
run "host SOF +400 ppm off"                1800     0   9000   3000  20 0.001 40 12 0 0 0 400
run "main loop polled every 5 ms"          1800     0   9000   3000  20 0.001 40 13 0 0 0 0 5000
run "SOF gaps: 300 ms every 1.1 s"         1800  $INV   9000  -3000  20 0.001 90 15 0 0 0 0 100 1100 300
run "SOF gaps + drift + inverted"          1900  $INV  -9000  -3000  50 0.005 120 16 10 0 0 0 100 2500 400
run "long SOF gaps: 12 s every 20 s"       1800  $INV   9000  -3000  20 0.001 200 17 0 0 0 0 100 20000 12000
# calibration code boundaries (multiples of 64), HSICAL readback working:
# the crossing is predicted, so the error never gets worse than at the start
run "boundary just above: cal 66, slow"    1800     0 -12000   3000  20 0.001 60 18 0 0 0 0 100 0 0 66 60000 1
# (MIN_BND=1: the diagnostics must show the boundary was hit)
MIN_BND=1 run "boundary just below: cal 61, fast"    1800  $INV  12000  -3000  20 0.001 60 19 0 0 0 0 100 0 0 61 60000 1
run "start on a boundary: cal 128, slow"   1800     0  -9000   3000  20 0.001 60 20 0 0 0 0 100 0 0 128 80000 1
MIN_BND=1 run "start on a boundary: cal 128, fast"   1800     0   9000   3000  20 0.001 60 21 0 0 0 0 100 0 0 128 40000 1
MIN_BND=1 run "review case, readback: cal 62"        1800  $INV   9000  -3000  20 0.001 90 24 0 0 0 0 100 0 0 62 80000 1
# third review's fixture (cal 65, 8.3% jump two steps down; 1.1 s of SOFs,
# then 300 ms gaps every 700 ms), readback working
MIN_BND=1 run "3rd review fixture, readback"         1800     0   9000   3000  20 0.001 60 30 0 0 0 0 100 700 300 65 83000 1 1100
# HSICAL readback not following the trim (worst case, not expected on
# silicon): the first step is undone at once and adjusting stops
run_hold "no readback: cal 66, slow"                  -12000   3000  20 0.001 90 22 0 0 0 0 100 0 0 66 60000 0
run_hold "no readback: cal 61, fast"                   12000  -3000  20 0.001 90 23 0 0 0 0 100 0 0 61 40000 0
run_hold "no readback: review case, cal 62"             9000  -3000  20 0.001 90 24 0 0 0 0 100 0 0 62 80000 0
run_hold "no readback: far from a boundary"             9000   3000  20 0.001 60 28 0 0 0 0 100 0 0 100 60000 0
run_hold "no readback: 12 s gaps"                      -9000   3000  20 0.001 200 27 0 0 0 0 100 13000 12000 62 80000 0
# third review's fixture exactly (see above), frozen readback
run_hold "no readback: 3rd review fixture"              9000   3000  20 0.001 60 29 0 0 0 0 100 700 300 65 83000 0 1100
# stale lock after gaps (review #12): 800 ms on, 300 ms off, 100 ppm/s drift
run "gaps + 100 ppm/s drift"               2200   300   9000   3000  20 0.001 90 25 100 0 0 0 100 1100 300
run "everything at once"                   1800  $INV  -9000  -3000 100 0.005 120 14 10 500 2000 200 1000
exit $fail
