#!/bin/sh
# Host simulation of src/device/hsi_trim_g4.c: a fake HSI16 with a given
# error, trim step and drift; USB SOFs with interrupt-latency jitter,
# outliers, bursts where the USB ISR is busy (EP0 work), and a host whose
# SOF period is itself off. Each case has a limit for the worst HSI16 error
# (relative to the host) over the second half of the run.
#
# Usage: tests/hsi_trim/run.sh   (needs a host gcc; exits 1 on failure)
#
# Not modelled: non-linear or non-monotonic trim steps, PLL settling after a
# trim change, effects on CAN frames in flight.
set -e
dir=$(dirname "$0")
root="$dir/../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT

# the real hsi_trim.h, next to the mock config.h/HAL headers
mkdir "$out/inc"
cp "$dir"/mock/*.h "$root/include/hsi_trim.h" "$out/inc/"
gcc -O2 -Wall -Werror -I "$out/inc" -o "$out/sim" \
	"$dir/sim.c" "$root/src/device/hsi_trim_g4.c" -lm

fail=0
# run "description" limit_ppm  e0 step jitter outlier_p seconds seed [drift burst_ms burst_us host_ppm poll_us]
run() {
	desc=$1; limit=$2; shift 2
	res=$("$out/sim" "$@")
	worst=$(echo "$res" | sed -n 's/^worst2nd=\([0-9]*\) .*/\1/p')
	if [ "$worst" -le "$limit" ]; then verdict=ok; else verdict=FAIL; fail=1; fi
	printf '%-4s %-38s limit %5s  %s\n' "$verdict" "$desc" "$limit" "$res"
}
#                                          limit   e0     step jit  outl  s  seed drift burst_ms burst_us host poll gap_every gap
run "+0.9% fast, 0.3% step"                1800   9000   3000  20 0.001 30 1
run "trim direction inverted"              1800   9000  -3000  20 0.001 60 2
run "-1.2% slow"                           1800 -12000   3000  20 0.001 40 3
run "residual of half a step"              1800   7500   3000  20 0.001 40 4
run "small step (0.15%)"                   1800   9000   1500  20 0.001 60 5
run "big step (0.5%)"                      2800   9000   5000  20 0.001 40 6
run "200 us jitter, 1% outliers"           1800   9000   3000 200 0.01  60 7
run "+4%: stops at the +-8 step clamp"    16000  40000   3000  20 0.001 60 8
run "already accurate: no change"           300      0   3000  20 0.001 30 9
run "drift 20 ppm/s: dead band + 2 s lag"  1900   9000   3000  20 0.001 120 10 20
run "EP0 bursts: 3 ms every 700 ms"        1800   9000   3000  20 0.001 60 11 0 700 3000
run "host SOF +400 ppm off"                1800   9000   3000  20 0.001 40 12 0 0 0 400
run "main loop polled every 5 ms"          1800   9000   3000  20 0.001 40 13 0 0 0 0 5000
run "SOF gaps: 300 ms every 1.1 s"         1800   9000  -3000  20 0.001 90 15 0 0 0 0 100 1100 300
run "SOF gaps + drift + inverted"          1900  -9000  -3000  50 0.005 120 16 10 0 0 0 100 2500 400
run "long SOF gaps: 12 s every 20 s"        1800   9000  -3000  20 0.001 200 17 0 0 0 0 100 20000 12000
run "everything at once"                   1800  -9000  -3000 100 0.005 120 14 10 500 2000 200 1000
exit $fail
