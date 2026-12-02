#!/bin/sh
# Host test of the bus-off handling in src/can_common.c. See test.c.
#
# Usage: tests/can_recovery/run.sh   (needs a host gcc; exits 1 on failure)
set -e
dir=$(dirname "$0")
root="$dir/../.."
tmp=${TMPDIR:-/tmp}
out=$(mktemp -d "$tmp/can_recovery.XXXXXX")
cleanup() {
	# only the directory mktemp made: absolute, directly under $tmp
	case "$out" in
	/*/can_recovery.??????) [ "$(dirname "$out")" = "$tmp" ] && rm -rf -- "$out" ;;
	esac
}
trap cleanup EXIT

# The real headers next to the mocks: quoted includes search the including
# header's own directory first, so the mock config.h must sit beside them.
mkdir "$out/inc"
for h in board.h can.h can_common.h can_drv.h compiler.h dfu.h gs_usb.h \
	host_frame.h led.h list.h timer.h usbd_gs_can.h util.h; do
	cp "$root/include/$h" "$out/inc/"
done
cp -r "$root/include/zephyr" "$out/inc/"
cp "$dir"/mock/*.h "$out/inc/"

gcc -std=gnu11 -O1 -Wall -Wextra -Werror -Wno-unused-parameter \
	-I "$out/inc" -o "$out/test" "$dir/test.c" "$root/src/can_common.c"
"$out/test"
