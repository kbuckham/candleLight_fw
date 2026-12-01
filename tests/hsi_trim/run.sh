#!/bin/sh
# Host simulation of src/device/hsi_trim_g4.c: a fake HSI16 with a given
# error and trim step, USB SOFs with interrupt-latency jitter and outliers.
# Usage: tests/hsi_trim/run.sh   (needs a host gcc)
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

# args: initial error ppm, true ppm per trim unit, jitter us, outlier probability, seconds, seed
run() {
	desc=$1; shift
	printf '%-36s ' "$desc"
	"$out/sim" "$@" | tail -1
}
run "+0.9% fast, 0.3% step"           9000   3000  20 0.001 30 1
run "trim direction inverted"         9000  -3000  20 0.001 40 2
run "-1.2% slow"                     -12000  3000  20 0.001 40 3
run "residual of half a step"         7500   3000  20 0.001 40 4
run "small step (0.15%)"              9000   1500  20 0.001 60 5
run "big step (0.5%)"                 9000   5000  20 0.001 40 6
run "200 us jitter, 1% outliers"      9000   3000 200 0.01  60 7
run "+4% (beyond the +-8 step clamp)" 40000  3000  20 0.001 60 8
run "already accurate"                0      3000  20 0.001 30 9
