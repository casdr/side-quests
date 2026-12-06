#!/bin/sh
# Publishes the last ./build.sh for over-the-air updates: the Wii picks it
# up at its next start or reload (button 1). The DOL goes first, so a Wii
# never sees a version file for a DOL that is not there yet.
#
#   ./publish.sh [user@host] [/config/www/wii-dashboard]
#
# The host defaults to root@ the host= in config.ini (Home Assistant's SSH
# add-on). config.ini on the Wii then needs update=/local/wii-dashboard.
set -e
cd "$(dirname "$0")"
HOST=${1:-root@$(sed -n 's/^host=//p' config.ini 2>/dev/null)}
DEST=${2:-/config/www/wii-dashboard}
[ "$HOST" != root@ ] || { echo "usage: $0 user@host (or put host= in config.ini)" >&2; exit 1; }
[ -f boot.dol ] && [ -f boot.version ] || { echo "run ./build.sh first" >&2; exit 1; }
scp -q boot.dol "$HOST:$DEST.dol.tmp"
ssh "$HOST" "mv '$DEST.dol.tmp' '$DEST.dol'"
scp -q boot.version "$HOST:$DEST.version"
echo "published build $(sed -n 's/^build=//p' boot.version) to $HOST:$DEST.{dol,version}"
