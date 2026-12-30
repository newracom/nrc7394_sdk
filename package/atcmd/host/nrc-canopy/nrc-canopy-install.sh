#!/bin/bash
#
# nrc-canopy-install.sh: installs the Canopy WebUI (WSIO tree monitor, web UI +
# JSON API) on a Raspberry Pi (Raspbian buster or later, Python 3.7+).
#
#   sudo ./nrc-canopy-install.sh [--iface cli|at_uart|at_spi] [--dev PATH] [--port 8090]
#                                [--sim] [--enable] [--no-apt] [--force-conf] [--uninstall]
#
#   --iface     how the root is reached, [interface] adapter of /etc/nrc-canopy.conf:
#               cli (the root console UART, /dev/ttyUSB0), at_uart (an ATCMD root on
#               a UART, /dev/ttyAMA0), at_spi (an ATCMD root on this Pi's HSPI through
#               wsio-console, /dev/spidev0.0; built from ../wsio-console if missing).
#               Not given: the interface is picked in the UI (adapter = none)
#   --dev       the device for --iface instead of the one above
#   --port      the HTTP port (default 8090)
#   --sim       a simulated ATCMD root and tree, no hardware (adapter = sim; not with --iface)
#   --enable    also enable and start the service (otherwise it is only
#               installed: systemctl enable --now nrc-canopy)
#   --no-apt    no apt-get: pyserial from pip3 (--user, for the service user)
#   --force-conf  overwrite /etc/nrc-canopy.conf (kept by default; --iface, --dev,
#               --port and --sim are written into a kept one too)
#   --uninstall stop and remove the service, the program and the launcher
#               (/etc/nrc-canopy.conf and /var/lib/nrc-canopy are kept)
#
# The service runs as $SVC_USER (default pi). DESTDIR=<dir> installs the files
# under <dir> only (no root, apt, pip, users or systemctl: a dry run). The deb
# (sh packaging/build_deb.sh) is the other way to install; use one of the two.
#
# What it does: pyserial (apt python3-serial, else pip3), the program under
# /usr/local/lib/nrc-canopy, /usr/local/bin/nrc-canopy, /etc/nrc-canopy.conf
# (packaging/nrc-canopy.conf), the data directory /var/lib/nrc-canopy and the
# systemd unit nrc-canopy.service (packaging/nrc-canopy.service, User=$SVC_USER).
# Running it again updates the program and keeps the configuration and the data.
#
set -e -o pipefail

IFACE=
DEV=
PORT=
SIM=0
ENABLE=0
APT=1
FORCE_CONF=0
UNINSTALL=0
SVC_USER=${SVC_USER:-pi}
DESTDIR=${DESTDIR:-}

while [ $# -gt 0 ]; do
	case "$1" in
		--iface) IFACE="$2"; shift 2 ;;
		--dev) DEV="$2"; shift 2 ;;
		--port) PORT="$2"; shift 2 ;;
		--sim) SIM=1; shift ;;
		--enable) ENABLE=1; shift ;;
		--no-apt) APT=0; shift ;;
		--force-conf) FORCE_CONF=1; shift ;;
		--uninstall) UNINSTALL=1; shift ;;
		-h|--help) sed -n '2,33p' "$0"; exit 0 ;;
		*) echo "unknown option $1" >&2; exit 1 ;;
	esac
done

case "$IFACE" in
	"") ;;
	cli) DEF_DEV=/dev/ttyUSB0 ;;
	at_uart) DEF_DEV=/dev/ttyAMA0 ;;
	at_spi) DEF_DEV=/dev/spidev0.0 ;;
	*) echo "--iface cli|at_uart|at_spi" >&2; exit 1 ;;
esac
[ $SIM = 1 ] && [ -n "$IFACE" ] && { echo "--sim or --iface, not both" >&2; exit 1; }
[ -n "$DEV" ] && [ -z "$IFACE" ] && { echo "--dev needs --iface" >&2; exit 1; }
if [ -n "$PORT" ]; then
	case "$PORT" in *[!0-9]*) PORT=x ;; esac
	{ [ "$PORT" != x ] && [ "$PORT" -ge 1 ] && [ "$PORT" -le 65535 ]; } || {
		echo "--port 1..65535" >&2; exit 1; }
fi

if [ -z "$DESTDIR" ] && [ "$(id -u)" != 0 ]; then
	echo "run with sudo (or DESTDIR=<dir> for a dry run)" >&2
	exit 1
fi

[ -n "$DESTDIR" ] && DESTDIR=$(mkdir -p "$DESTDIR" && cd "$DESTDIR" && pwd)
HERE=$(cd "$(dirname "$0")" && pwd)
HOST=$(dirname "$HERE")
cd /    # the service user runs python3 / make below: a directory it can read
LIB=$DESTDIR/usr/local/lib/nrc-canopy
BIN=$DESTDIR/usr/local/bin/nrc-canopy
CONF=$DESTDIR/etc/nrc-canopy.conf
DATA=$DESTDIR/var/lib/nrc-canopy
UNIT=$DESTDIR/etc/systemd/system/nrc-canopy.service

say() { echo "== $*"; }
warn() { echo "!! $*"; }
live() { [ -z "$DESTDIR" ]; }
have_systemd() { live && [ -d /run/systemd/system ]; }

# ── uninstall ────────────────────────────────────────────────────────────────
if [ $UNINSTALL = 1 ]; then
	if have_systemd; then
		systemctl disable --now nrc-canopy.service >/dev/null 2>&1 || true
	fi
	rm -f "$UNIT"
	have_systemd && systemctl daemon-reload
	rm -rf "$LIB"
	rm -f "$BIN"
	say "removed nrc-canopy (service, $LIB, $BIN)"
	say "kept $CONF and $DATA (data, users, recordings); remove them by hand if not needed"
	if live && dpkg -s nrc-canopy 2>/dev/null | grep -q '^Status: install ok installed'; then
		say "the deb nrc-canopy is installed too: sudo apt remove nrc-canopy"
	fi
	exit 0
fi

[ -d "$HERE/canopy" ] && [ -d "$HERE/static" ] && [ -f "$HERE/packaging/nrc-canopy.conf" ] || {
	echo "$HERE is not the nrc-canopy directory (canopy/, static/, packaging/)" >&2
	exit 1
}
VER=$(sed -n 's/^__version__ = "\(.*\)"/\1/p' "$HERE/canopy/__init__.py")

if live && dpkg -s nrc-canopy 2>/dev/null | grep -q '^Status: install ok installed'; then
	echo "the deb nrc-canopy is installed (/usr/bin/nrc-canopy, the same service name):" >&2
	echo "  sudo apt remove nrc-canopy   first, or update it with a new deb instead" >&2
	exit 1
fi

if live; then
	id "$SVC_USER" >/dev/null 2>&1 || { echo "no user $SVC_USER (SVC_USER=<user>)" >&2; exit 1; }
	SVC_GROUP=$(id -gn "$SVC_USER")
	as_user() { sudo -u "$SVC_USER" -H "$@"; }
else
	SVC_GROUP=$(id -gn)
	as_user() { "$@"; }
fi

# ── 1. Python 3.7+ and pyserial ──────────────────────────────────────────────
as_user python3 -c 'import sys; sys.exit(sys.version_info < (3, 7))' || {
	echo "python3 3.7 or later needed ($(python3 --version 2>&1))" >&2; exit 1; }

apt_install() {
	if ! apt-get update -o Acquire::Retries=1 >/tmp/nrc-canopy-apt.log 2>&1 || \
			grep -q "404\|does not have a Release file" /tmp/nrc-canopy-apt.log; then
		if grep -q "raspbian.raspberrypi.org" /etc/apt/sources.list; then
			say "buster mirror archived: switching to legacy.raspbian.org" \
				"(/etc/apt/sources.list.nrc-canopy.bak)"
			cp -n /etc/apt/sources.list /etc/apt/sources.list.nrc-canopy.bak
			sed -i 's#http://raspbian.raspberrypi.org/raspbian/#http://legacy.raspbian.org/raspbian/#' \
				/etc/apt/sources.list
			apt-get update -o Acquire::Retries=2 >/tmp/nrc-canopy-apt.log 2>&1 || return 1
		fi
	fi
	DEBIAN_FRONTEND=noninteractive apt-get install -y "$@"
}

if as_user python3 -c 'import serial' 2>/dev/null; then
	say "pyserial: $(as_user python3 -c 'import serial; print(serial.VERSION)')"
elif ! live; then
	warn "pyserial missing (dry run: not installed; --sim works without it)"
else
	if [ $APT = 1 ]; then
		say "installing python3-serial"
		apt_install python3-serial || warn "apt-get failed (/tmp/nrc-canopy-apt.log)"
	fi
	if ! as_user python3 -c 'import serial' 2>/dev/null; then
		say "installing pyserial for $SVC_USER (pip3 --user)"
		as_user pip3 install --user pyserial || true
	fi
	as_user python3 -c 'import serial' 2>/dev/null || \
		warn "pyserial not installed: only --sim / replay work until it is (apt install python3-serial)"
fi

# ── 2. the program ───────────────────────────────────────────────────────────
say "installing nrc-canopy $VER to $LIB"
rm -rf "$LIB"
install -d "$LIB" "$(dirname "$BIN")"
(cd "$HERE" && tar cf - --exclude='__pycache__' --exclude='*.pyc' canopy static) | (cd "$LIB" && tar xf -)
find "$LIB" -type d -exec chmod 755 {} +
find "$LIB" -type f -exec chmod 644 {} +
REV=$(git -C "$HERE" rev-parse --short HEAD 2>/dev/null || echo unknown)
DIRTY=$(git -C "$HERE" status --porcelain -- canopy static 2>/dev/null | head -1 || true)	# a copy outside git: no git, or 128
printf '%s%s\n' "$REV" "${DIRTY:+-dirty}" > "$LIB/BUILD"
cat > "$BIN" <<EOF
#!/bin/sh
# Canopy WebUI: python3 -m canopy from /usr/local/lib/nrc-canopy (options: nrc-canopy --help)
PYTHONPATH=/usr/local/lib/nrc-canopy\${PYTHONPATH:+:\$PYTHONPATH}
export PYTHONPATH
exec python3 -m canopy "\$@"
EOF
chmod 755 "$BIN"
as_user env PYTHONPATH="$LIB" PYTHONDONTWRITEBYTECODE=1 python3 -m canopy --help >/dev/null || {
	echo "python3 -m canopy --help failed" >&2; exit 1; }

# ── 3. configuration and data ────────────────────────────────────────────────
# set_key FILE SECTION KEY VALUE: the key's first line in the section (added if missing)
set_key() {
	awk -v sec="[$2]" -v key="$3" -v val="$4" '
		function put() { print key " = " val; done = 1 }
		/^\[/ { if (insec && !done) put(); insec = ($0 == sec); if (insec) seen = 1 }
		insec && !done && $0 ~ "^" key "[ \t]*=" { put(); next }
		{ print }
		END { if (!seen) print "\n" sec; if (!done) put() }
	' "$1" > "$1.tmp" && cat "$1.tmp" > "$1" && rm -f "$1.tmp"
}

install -d "$(dirname "$CONF")"
if [ -f "$CONF" ] && [ $FORCE_CONF = 0 ]; then
	say "kept $CONF"
else
	install -m 640 "$HERE/packaging/nrc-canopy.conf" "$CONF"
	say "$CONF from packaging/nrc-canopy.conf"
fi
cfg() {
	awk -v sec="[$1]" -v key="$2" '
		/^\[/ { insec = ($0 == sec) }
		insec && $0 ~ "^" key "[ \t]*=" { sub("^[^=]*=[ \t]*", ""); print; exit }
	' "$CONF"
}
[ -n "$PORT" ] && set_key "$CONF" server port "$PORT"
if [ $SIM = 1 ]; then
	set_key "$CONF" interface adapter sim
	# adapter = sim from the file does not get --sim's 15 s report period by itself
	set_key "$CONF" canopy period 15
elif [ -n "$IFACE" ]; then
	set_key "$CONF" interface adapter "$IFACE"
	set_key "$CONF" interface port "${DEV:-$DEF_DEV}"
	if [ "$(cfg canopy period)" = 15 ]; then set_key "$CONF" canopy period ""; fi
fi
# the root AP's password lives in it ([root] password): root writes, the service reads
chmod 640 "$CONF"
live && chown "root:$SVC_GROUP" "$CONF"
HTTP_PORT=$(cfg server port); HTTP_PORT=${HTTP_PORT:-8090}
ADAPTER=$(cfg interface adapter); ADAPTER=${ADAPTER:-none}
DEVICE=$(cfg interface port)
say "interface: $ADAPTER${DEVICE:+ $DEVICE}, HTTP port $HTTP_PORT"

install -d -m 750 "$DATA"
# the whole tree: data a deb install made (user nrc-canopy) must be writable by the service user now
live && chown -R "$SVC_USER:$SVC_GROUP" "$DATA"

# serial ports, spidev, GPIO: only the groups this system has
if live; then
	for g in dialout spi gpio; do
		if getent group "$g" >/dev/null && ! id -nG "$SVC_USER" | tr ' ' '\n' | grep -qx "$g"; then
			usermod -aG "$g" "$SVC_USER"
			say "$SVC_USER added to group $g"
		fi
	done
fi

# ── 4. next to other host programs ──────────────────────────────────────────────────────
if [ "$HTTP_PORT" = 8080 ]; then
	warn "port 8080 is often taken: --port 8090"
fi
if live && command -v ss >/dev/null; then
	if ss -ltnp 2>/dev/null | grep -E "[:.]$HTTP_PORT[[:space:]]" | grep -vq 'python3'; then
		warn "something else listens on port $HTTP_PORT: $(ss -ltnp | grep -E "[:.]$HTTP_PORT[[:space:]]" | head -1)"
	fi
fi
if [ "$ADAPTER" = at_spi ]; then
	# the SPI has one owner: an older gateway service holding the SPI, a wsio-console, or this
	if live; then
		for s in nrc-wsio-gw halow-mqtt-gw; do
			if systemctl is-active --quiet "$s" 2>/dev/null || systemctl is-enabled --quiet "$s" 2>/dev/null; then
				warn "$s is running or enabled and owns the SPI: at_spi needs it stopped" \
					"(sudo systemctl disable --now $s), or use --iface cli / at_uart"
			fi
		done
		if pgrep -x wsio-console >/dev/null; then
			warn "a wsio-console is running: at_spi starts its own (stop it, or set [interface] fifo / log)"
		fi
	fi
	CONSOLE=$(cfg interface console); CONSOLE=${CONSOLE:-wsio-console}
	if command -v "$CONSOLE" >/dev/null || [ -x "$DESTDIR/usr/local/bin/wsio-console" ]; then
		say "at_spi: $CONSOLE found"
	elif [ -f "$HOST/wsio-console/Makefile" ] && [ -d "$HOST/raspi-atcmd-cli" ] && command -v make >/dev/null \
			&& command -v gcc >/dev/null; then
		say "building wsio-console (as $SVC_USER) -> $DESTDIR/usr/local/bin/wsio-console"
		as_user make -C "$HOST/wsio-console" all >/dev/null
		install -m 755 "$HOST/wsio-console/wsio-console" "$DESTDIR/usr/local/bin/wsio-console"
	else
		warn "at_spi: wsio-console not found; build it in $HOST/wsio-console (make) and install it as" \
			"/usr/local/bin/wsio-console, or set [interface] console = <path>"
	fi
	warn "at_spi: if the wsio-console build needs root for its EIRQ GPIO:" \
		"sudo systemctl edit nrc-canopy -> [Service] User=root"
fi

# ── 5. the service ───────────────────────────────────────────────────────────
install -d "$(dirname "$UNIT")"
{
	echo "# installed by nrc-canopy-install.sh (packaging/nrc-canopy.service, User=$SVC_USER)"
	sed -e "s/^User=.*/User=$SVC_USER/" -e "s/^Group=.*/Group=$SVC_GROUP/" \
		-e "s#^ExecStart=/usr/bin/nrc-canopy#ExecStart=/usr/local/bin/nrc-canopy#" \
		"$HERE/packaging/nrc-canopy.service"
} > "$UNIT"
chmod 644 "$UNIT"

if have_systemd; then
	systemctl daemon-reload
	if [ $ENABLE = 1 ]; then
		say "enabling and starting nrc-canopy"
		systemctl enable nrc-canopy >/dev/null 2>&1
		# a restart, not --now: a reinstall runs the new program
		systemctl restart nrc-canopy
	elif systemctl is-active --quiet nrc-canopy; then
		say "restarting nrc-canopy (running already)"
		systemctl restart nrc-canopy
	else
		say "installed, not enabled. To run at every boot:  sudo systemctl enable --now nrc-canopy"
	fi
fi

IP=$(hostname -I 2>/dev/null | awk '{print $1}')
say "done: nrc-canopy $VER (build $(cat "$LIB/BUILD")) -> http://${IP:-<pi>}:$HTTP_PORT/" \
	"| logs: journalctl -u nrc-canopy -f"
