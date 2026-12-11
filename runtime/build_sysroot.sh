#!/bin/sh
# Unpacks a locked Debian forky sysroot offline into $1 from .deb files in $2,
# preserving forky's usrmerge directory symlinks and setting up /dev, /proc, /in, /out.
setup_forky_sysroot() {
    sysroot=$1
    debs_dir=$2

    mkdir -p "$sysroot"
    for deb in "$debs_dir"/base-files*.deb; do
        [ -f "$deb" ] && dpkg-deb -x "$deb" "$sysroot"
    done
    for deb in "$debs_dir"/*.deb; do
        case "$deb" in
            "$debs_dir"/base-files*.deb) continue ;;
        esac
        dpkg-deb --fsys-tarfile "$deb" | tar --keep-directory-symlink -xf - -C "$sysroot"
    done

    cp "$sysroot/usr/share/base-passwd/passwd.master" "$sysroot/etc/passwd"
    cp "$sysroot/usr/share/base-passwd/group.master" "$sysroot/etc/group"
    for link in bin/sh:dash usr/bin/awk:mawk usr/bin/cc:gcc usr/bin/c++:g++ usr/bin/pkg-config:pkgconf; do
        path=${link%%:*} target=${link#*:}
        [ -e "$sysroot/$path" ] || [ -L "$sysroot/$path" ] || ln -s "$target" "$sysroot/$path"
    done

    mkdir -p "$sysroot/dev" "$sysroot/proc" "$sysroot/sys" "$sysroot/tmp" "$sysroot/in" "$sysroot/out"
    chmod 1777 "$sysroot/tmp"
    mount --bind /dev "$sysroot/dev"
    mount --rbind /proc "$sysroot/proc"
    mount --bind /in "$sysroot/in"
    mount --bind /out "$sysroot/out"

    chroot "$sysroot" /usr/sbin/ldconfig
}

teardown_forky_sysroot() {
    sysroot=$1
    umount "$sysroot/out" 2>/dev/null || true
    umount "$sysroot/in" 2>/dev/null || true
    umount -l "$sysroot/proc" 2>/dev/null || true
    umount -l "$sysroot/dev" 2>/dev/null || true
}
