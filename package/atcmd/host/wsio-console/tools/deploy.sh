#!/bin/sh
#
# Build wsio-console on the Raspberry Pi from this PC's tree.
#
#   tools/deploy.sh <user@host> [remote dir]
#
# Copies wsio-console and the raspi-atcmd-cli it builds against, side by
# side, to <remote dir> (default /home/pi/atcmd-host) and builds there with the
# Pi's gcc: no cross toolchain on the PC.
set -e

[ -n "$1" ] || { echo "usage: $0 <user@host> [remote dir]" >&2; exit 1; }

HOST="$1"
DIR="${2:-/home/pi/atcmd-host}"
HOSTDIR="$(cd "$(dirname "$0")/../.." && pwd)"

echo "==> copying to $HOST:$DIR"
ssh "$HOST" "mkdir -p $DIR"
rsync -a --delete \
	--exclude 'obj/' --exclude '*.o' \
	--exclude 'wsio-console/wsio-console' --exclude 'tests/test-smartconn' \
	--exclude 'raspi-atcmd-cli/raspi-atcmd-cli' \
	"$HOSTDIR/wsio-console" "$HOSTDIR/raspi-atcmd-cli" \
	"$HOST:$DIR/"

echo "==> building on $HOST"
ssh "$HOST" "cd $DIR/wsio-console && make clean >/dev/null && make"

echo
echo "built: $HOST:$DIR/wsio-console/wsio-console"
echo "run:   ssh -t $HOST 'cd $DIR/wsio-console && sudo ./wsio-console'"
