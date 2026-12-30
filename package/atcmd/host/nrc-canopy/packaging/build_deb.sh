#!/bin/sh
# Build dist/nrc-canopy_<version>_all.deb (Raspberry Pi OS / Debian, Python 3.7+).
#   packaging/build_deb.sh
# Needs dpkg-deb (package dpkg; dpkg-dev is not needed). The version: canopy/__init__.py's + the build id (below).
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
TOP=$(cd "$HERE/.." && pwd)
PKG=nrc-canopy
VER=$(sed -n 's/^__version__ = "\(.*\)"/\1/p' "$TOP/canopy/__init__.py")
[ -n "$VER" ] || { echo "no __version__ in canopy/__init__.py" >&2; exit 1; }
command -v dpkg-deb >/dev/null || { echo "dpkg-deb not found (apt install dpkg)" >&2; exit 1; }

MAINT_NAME=$(git -C "$TOP" config user.name 2>/dev/null || echo "Newracom")
MAINT_MAIL=$(git -C "$TOP" config user.email 2>/dev/null || echo "support@newracom.com")

# The build id: the SDK version and source revision, from (first found)
#   1. BUILD_ID next to this script's parent: written by the SDK packaging (setup_package.sh), so the nrc-canopy folder
#      copied alone to a Pi still knows its SDK
#   2. the git checkout of an SDK source tree (sdk/apps/atcmd/host/nrc-canopy): the package's version file and HEAD
#   3. lib/modem/inc/system/build_ver.h of an SDK package (atcmd/host/nrc-canopy in it)
# REV is the human form ("SDK 1.3.7-rc1.c72 (a451942)", dpkg -s, GET /api/auth); DEBVER the package version:
# <canopy>+sdk<SDK version, "-" as "~" so that an rc sorts before its release>.<revision>[.dirty]
build_ver() {
    sed -n "s/^#define $1 \"\{0,1\}\([^\"]*\)\"\{0,1\}$/\1/p" "$2" | head -1
}
SDK_VER= SDK_REV= DIRTY=
SRC_TOP=$(cd "$TOP/../../../../.." 2>/dev/null && pwd || true)
if [ -f "$TOP/BUILD_ID" ]; then
    SDK_VER=$(sed -n 's/^sdk_version=//p' "$TOP/BUILD_ID" | head -1)
    SDK_REV=$(sed -n 's/^sdk_rev=//p' "$TOP/BUILD_ID" | head -1)
elif [ "$(git -C "$TOP" rev-parse --show-toplevel 2>/dev/null)" = "$SRC_TOP" ]; then
    SDK_REV=$(git -C "$TOP" rev-parse --short=7 HEAD)
    DIRTY=$(git -C "$TOP" status --porcelain -- canopy static packaging | head -1)
    f="$SRC_TOP/package_prerequisite/version/nrc7394/VERSION-sdk-nrc7394"
    if [ -f "$f" ]; then
        SDK_VER="$(sed -n 's/^VERSION_MAJOR //p' "$f").$(sed -n 's/^VERSION_MINOR //p' "$f").$(sed -n 's/^VERSION_REVISION //p' "$f")"
        D=$(sed -n '4p' "$f" | tr -d '\r')
        SDK_VER="$SDK_VER${D:+-$D}"
    fi
else
    for h in "$TOP/../../../lib/modem/inc/system/build_ver.h" "$SRC_TOP/system/build_ver.h"; do
        [ -f "$h" ] || continue
        SDK_REV=$(build_ver VERSION_BUILD "$h")
        SDK_VER="$(build_ver VERSION_MAJOR "$h").$(build_ver VERSION_MINOR "$h").$(build_ver VERSION_REVISION "$h")"
        D=$(build_ver VERSION_DESCRIPTION "$h")
        SDK_VER="$SDK_VER${D:+-$D}"
        break
    done
fi
# only what a Debian version may hold (letters, digits, . + ~): a stray character is dropped, not passed to dpkg-deb
SDK_VER=$(printf '%s' "$SDK_VER" | tr -d '\r\n' | sed 's/^\.\.$//')
SDK_REV=$(printf '%s' "$SDK_REV" | tr -cd 'A-Za-z0-9')
if [ -n "$SDK_VER" ]; then
    REV="SDK $SDK_VER${SDK_REV:+ ($SDK_REV)}"
    DEBVER="$VER+sdk$(printf '%s' "$SDK_VER" | tr '-' '~' | tr -cd 'A-Za-z0-9.+~')${SDK_REV:+.$SDK_REV}"
elif [ -n "$SDK_REV" ]; then
    REV=$SDK_REV
    DEBVER="$VER+git.$SDK_REV"
else
    REV=unknown
    DEBVER=$VER
fi
[ -n "$DIRTY" ] && DEBVER="$DEBVER.dirty"

STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
R="$STAGE/root"
LIB="$R/usr/lib/$PKG"
mkdir -p "$R/DEBIAN" "$LIB" "$R/usr/bin" "$R/etc" "$R/lib/systemd/system" "$R/usr/share/doc/$PKG"

# the package and the UI, no byte code (python3 writes its own on first run where it may)
(cd "$TOP" && tar cf - --exclude='__pycache__' --exclude='*.pyc' canopy static) | (cd "$LIB" && tar xf -)
printf '%s%s\n' "$REV" "${DIRTY:+-dirty}" > "$LIB/BUILD"

cat > "$R/usr/bin/$PKG" <<'EOF'
#!/bin/sh
# Canopy WebUI: python3 -m canopy from /usr/lib/nrc-canopy (options: nrc-canopy --help)
PYTHONPATH=/usr/lib/nrc-canopy${PYTHONPATH:+:$PYTHONPATH}
export PYTHONPATH
exec python3 -m canopy "$@"
EOF
chmod 755 "$R/usr/bin/$PKG"

# the config holds the root AP's password ([root] password): not world-readable (postinst gives it to the service's
# group once the system user exists)
install -m 640 "$HERE/nrc-canopy.conf" "$R/etc/nrc-canopy.conf"
install -m 644 "$HERE/nrc-canopy.service" "$R/lib/systemd/system/nrc-canopy.service"
for f in README.md docs/api.md docs/adapters.md; do
    [ -f "$TOP/$f" ] && install -m 644 "$TOP/$f" "$R/usr/share/doc/$PKG/$(basename "$f")"
done
cat > "$R/usr/share/doc/$PKG/copyright" <<EOF
Canopy WebUI (nrc-canopy) $DEBVER, build $REV${DIRTY:+-dirty}
Copyright (c) 2026 Newracom, Inc.
EOF

SIZE=$(du -sk "$R" | cut -f1)
cat > "$R/DEBIAN/control" <<EOF
Package: $PKG
Version: $DEBVER
Architecture: all
Maintainer: $MAINT_NAME <$MAINT_MAIL>
Installed-Size: $SIZE
Depends: python3 (>= 3.7), python3-serial, adduser
Recommends: python3-spidev
Section: net
Priority: optional
Description: Canopy WebUI - Wi-Fi HaLow WSIO tree monitor
 Web UI and JSON API for a Wi-Fi HaLow (NRC7394) WSIO relay tree, served from
 the host of its root: the root console UART (@C lines), an ATCMD root over
 a UART, or an ATCMD root on this Raspberry Pi's HSPI through wsio-console.
 Live tree, node table, commands, tree settings, FOTA, history and replay,
 a settings planner, optional login with roles, an audit log, backup /
 restore and several roots (sites) in one UI. Port 8090.
 .
 Build: $REV${DIRTY:+-dirty}
EOF

echo "/etc/nrc-canopy.conf" > "$R/DEBIAN/conffiles"

cat > "$R/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = configure ]; then
    if ! getent passwd nrc-canopy >/dev/null; then
        adduser --system --group --no-create-home --home /var/lib/nrc-canopy nrc-canopy >/dev/null
    fi
    # serial ports, spidev, GPIO: only the groups this system has
    for g in dialout spi gpio; do
        if getent group "$g" >/dev/null; then adduser nrc-canopy "$g" >/dev/null 2>&1 || true; fi
    done
    mkdir -p /var/lib/nrc-canopy
    chown nrc-canopy:nrc-canopy /var/lib/nrc-canopy
    chmod 750 /var/lib/nrc-canopy
    # the root AP's password lives in it: root writes, the service reads, nobody else
    if [ -f /etc/nrc-canopy.conf ]; then
        chown root:nrc-canopy /etc/nrc-canopy.conf
        chmod 0640 /etc/nrc-canopy.conf
    fi
    if [ -d /run/systemd/system ]; then
        systemctl daemon-reload >/dev/null 2>&1 || true
        systemctl enable nrc-canopy.service >/dev/null 2>&1 || true
        systemctl restart nrc-canopy.service || true
    fi
fi
exit 0
EOF

cat > "$R/DEBIAN/prerm" <<'EOF'
#!/bin/sh
set -e
if [ -d /run/systemd/system ] && [ "$1" = remove ]; then
    systemctl stop nrc-canopy.service >/dev/null 2>&1 || true
    systemctl disable nrc-canopy.service >/dev/null 2>&1 || true
fi
exit 0
EOF

cat > "$R/DEBIAN/postrm" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = purge ]; then
    rm -rf /var/lib/nrc-canopy
    if getent passwd nrc-canopy >/dev/null; then deluser --system nrc-canopy >/dev/null 2>&1 || true; fi
fi
if [ -d /run/systemd/system ]; then systemctl daemon-reload >/dev/null 2>&1 || true; fi
exit 0
EOF
chmod 755 "$R/DEBIAN/postinst" "$R/DEBIAN/prerm" "$R/DEBIAN/postrm"

find "$R" -type d -exec chmod 755 {} +
find "$LIB" -type f -exec chmod 644 {} +

mkdir -p "$TOP/dist"
OUT="$TOP/dist/${PKG}_${DEBVER}_all.deb"
rm -f "$TOP/dist/${PKG}"_*_all.deb       # one package in dist/: the guide copies dist/nrc-canopy_*_all.deb
if dpkg-deb --help 2>/dev/null | grep -q -- --root-owner-group; then
    dpkg-deb --root-owner-group -Zgzip --build "$R" "$OUT" >/dev/null
else
    fakeroot dpkg-deb -Zgzip --build "$R" "$OUT" >/dev/null
fi
echo "$OUT ($(du -h "$OUT" | cut -f1), build $REV${DIRTY:+-dirty})"
