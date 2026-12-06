#!/usr/bin/env bash
# Build Daily and copy it to the reMarkable.
# Usage: ./deploy.sh [user@host]
#   host: the argument, else $REMARKABLE_HOST, else root@10.11.99.1 (USB)
#
# Everything runs on the device: the QML app, and the backend (Rust) that reads
# the pen and talks to Home Assistant, Notion and the Claude API. Its keys and
# settings are daily.json (copy daily.example.json), which goes to the device
# readable by root only.
set -euo pipefail
cd "$(dirname "$0")"
HOST=${1:-${REMARKABLE_HOST:-root@10.11.99.1}}
DEST=/home/root/xovi/exthome/appload/daily

if [ ! -f daily.json ]; then
    echo "No daily.json: copy daily.example.json to daily.json and fill it in." >&2
    exit 1
fi
python3 -m json.tool daily.json >/dev/null || { echo "daily.json is not valid JSON" >&2; exit 1; }

rm -rf output && mkdir -p output/backend
cp manifest.json output/
[ -f icon.png ] && cp icon.png output/
uvx --from PySide6-Essentials pyside6-rcc --binary -o output/resources.rcc application.qrc

# Backend: a static linux/arm64 (musl) binary, built in Docker.
docker run --rm -v "$PWD/backend":/src -v daily-cargo:/usr/local/cargo/registry -w /src rust:1-alpine \
    sh -c 'apk add --no-cache musl-dev gcc >/dev/null && cargo build --release --quiet'
cp backend/target/release/entry output/backend/entry

ssh "$HOST" "mkdir -p $DEST/backend/state"
scp -q output/manifest.json output/resources.rcc "$HOST:$DEST/"
[ -f output/icon.png ] && scp -q output/icon.png "$HOST:$DEST/"
# The running backend keeps its binary busy: upload beside it and rename.
scp -q output/backend/entry "$HOST:$DEST/backend/entry.new"
scp -q daily.json "$HOST:$DEST/backend/daily.json"
ssh "$HOST" "mv $DEST/backend/entry.new $DEST/backend/entry && chmod 600 $DEST/backend/daily.json"
# AppLoad keeps a backend running when the app closes and reopens, so the new
# one would never start. Stop Daily's (only that one: all backends are "entry").
ssh "$HOST" 'for p in /proc/[0-9]*; do grep -qs "/tmp/daily.sock" $p/cmdline && grep -qs "^backend/entry" $p/cmdline && kill ${p#/proc/}; done; true'
echo "Deployed to $HOST:$DEST. Close Daily with its Close button and open it again."
