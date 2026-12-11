#!/bin/sh
set -eu

out=$1
sysroot=/tmp/forky
. /in/build_sysroot.sh
trap 'teardown_forky_sysroot "$sysroot"' EXIT
setup_forky_sysroot "$sysroot" /in/debs

chroot "$sysroot" /usr/bin/env -i \
    PATH=/usr/sbin:/usr/bin:/sbin:/bin \
    HOME=/tmp \
    LC_ALL=C \
    TZ=UTC \
    SOURCE_DATE_EPOCH="$SOURCE_DATE_EPOCH" \
    /bin/sh -eu -c '
        gcc -std=c11 -O2 -static -s -Wall -Wextra -Werror \
            -ffile-prefix-map=/in/src/= -I/in/src \
            /in/src/main.c /in/src/cli.c /in/src/input_cfg.c /in/src/container.c \
            -o /tmp/launch

        readelf -h /tmp/launch | grep -q "Machine:.*AArch64"
        if readelf -l /tmp/launch | grep -q "INTERP"; then
            echo "launch must be statically linked (unexpected PT_INTERP)" >&2
            exit 1
        fi
    '

mkdir -p "$(dirname "/out/$out")"
install -m 0755 "$sysroot/tmp/launch" "/out/$out"
