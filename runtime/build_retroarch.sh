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
        dsc=$(echo /in/source/*.dsc)
        [ -f "$dsc" ] || { echo "missing retroarch .dsc in /in/source" >&2; exit 1; }
        dpkg-source -x --no-check "$dsc" /tmp/src >/dev/null
        cd /tmp/src

        LDFLAGS="-Wl,--as-needed" ./configure --prefix=/usr \
            --disable-x11 --disable-wayland --disable-qt --disable-sdl --disable-sdl2 \
            --disable-ffmpeg --disable-networking --disable-ssl --disable-builtinmbedtls \
            --disable-builtinbearssl --disable-builtinflac --disable-builtinzlib \
            --disable-builtinglslang --disable-pulse --disable-jack --disable-pipewire \
            --disable-oss --disable-v4l2 --disable-libusb --disable-dbus --disable-vulkan \
            --disable-cheevos --disable-discord --disable-translate --disable-microphone \
            --disable-update_assets --disable-update_cores --disable-cg \
            --disable-materialui --disable-xmb --disable-ozone --enable-rgui \
            --enable-kms --enable-egl --enable-opengles --enable-opengles3 \
            --enable-udev --enable-alsa --enable-freetype --enable-zlib > /tmp/configure.log 2>&1 || {
                tail -60 /tmp/configure.log >&2
                exit 1
            }

        jobs=$(nproc 2>/dev/null || echo 4)
        make -j"$jobs" GIT_VERSION="b2ceb50" > /tmp/make.log 2>&1 || {
            tail -60 /tmp/make.log >&2
            exit 1
        }
        strip retroarch

        readelf -h retroarch | grep -q "Machine:.*AArch64"
        needed=$(readelf -dW retroarch | sed -n "s/.*(NEEDED).*\[\(.*\)\]/\1/p" | tr "\n" " ")
        echo "retroarch DT_NEEDED: $needed"
        for bad in libX11 libwayland libQt libavcodec libpulse libvulkan libSDL2; do
            case "$needed" in
                *"$bad"*) echo "unexpected DT_NEEDED $bad in retroarch" >&2; exit 1 ;;
            esac
        done

        ./retroarch --version | grep -q "1\.22\.2" || { ./retroarch --version >&2; exit 1; }
        ./retroarch --features > /tmp/features.txt 2>&1
        for feature in KMS EGL OpenGLES UDEV ALSA FreeType; do
            grep -Eq "^[[:space:]]*$feature[[:space:]]+-.*: yes$" /tmp/features.txt || {
                echo "RetroArch lacks $feature" >&2
                cat /tmp/features.txt >&2
                exit 1
            }
        done

        mkdir -p /tmp/stage/usr/bin /tmp/stage/usr/share/doc/retroarch
        install -m 0755 retroarch /tmp/stage/usr/bin/retroarch
        install -m 0644 debian/copyright /tmp/stage/usr/share/doc/retroarch/copyright
        install -m 0644 COPYING /tmp/stage/usr/share/doc/retroarch/COPYING
    '

mkdir -p "$(dirname "/out/$out")"
tar --sort=name --owner=0 --group=0 --numeric-owner \
    --mtime="@$SOURCE_DATE_EPOCH" -I 'gzip -n' -cf "/out/$out" -C "$sysroot/tmp/stage" usr
