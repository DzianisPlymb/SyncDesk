#!/bin/bash
# Disposable loopback-only server with separate keys and a pinned host key.
set -eu
cd "$(dirname "$0")/.."
mode=${1:-demo}
case "$mode" in demo | test) ;; *)
    echo 'localhost.sh [demo|test]'
    exit 2
    ;;
esac
base=$(mktemp -d /private/tmp/syncdesk.XXXXXX)
pid=''
cleanup() {
    if [[ -n "$pid" ]]; then
        kill "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    fi
    rm -rf -- "$base"
}
trap cleanup EXIT
trap 'exit 130' INT TERM
ssh-keygen -q -t ed25519 -N '' -f "$base/host"
ssh-keygen -q -t ed25519 -N '' -f "$base/client"
export SYNCDESK_PORT=$((49152 + RANDOM % 16384))
cat >"$base/server.conf" <<CONFIG
HostKey $base/host
AuthorizedKeysFile $base/client.pub
UsePAM no
PasswordAuthentication no
KbdInteractiveAuthentication no
StrictModes no
ListenAddress 127.0.0.1
Port $SYNCDESK_PORT
PidFile $base/pid
Subsystem sftp internal-sftp
CONFIG
/usr/sbin/sshd -D -e -f "$base/server.conf" 2>"$base/server.log" &
pid=$!
for n in {1..40}; do
    [[ -s "$base/pid" ]] && break
    kill -0 "$pid" 2>/dev/null || break
    sleep .1
done
if [[ ! -s "$base/pid" ]]; then
    cat "$base/server.log" >&2
    exit 1
fi
awk -v port="$SYNCDESK_PORT" '{print "[localhost]:" port, $1, $2}' "$base/host.pub" >"$base/known"
export SYNCDESK_SSH_CONFIG="$base/client.conf"
cat >"$SYNCDESK_SSH_CONFIG" <<CONFIG
Host localhost
    AddressFamily inet
    IdentityFile $base/client
    IdentitiesOnly yes
    UserKnownHostsFile $base/known
CONFIG
if [[ "$mode" == test ]]; then
    python3 tests/scenarios.py "$PWD/build/libsyncdesk.dylib" --ssh || {
        cat "$base/server.log" >&2
        exit 1
    }
else
    export SYNCDESK_LOCAL="$base/source" SYNCDESK_REMOTE="$base/target"
    mkdir -p "$SYNCDESK_LOCAL/вложенная папка" "$SYNCDESK_LOCAL/пустая папка" "$SYNCDESK_REMOTE"
    echo "Первая версия" >"$SYNCDESK_LOCAL/вложенная папка/пример.txt"
    touch "$SYNCDESK_LOCAL/пустой файл" "$SYNCDESK_LOCAL/черновик.tmp"
    echo "Хранить" >"$SYNCDESK_REMOTE/только на ПК.txt"
    echo "Для второго терминала: export DEMO='$base'"
    if [[ -x dist/SyncDesk.app/Contents/MacOS/SyncDesk ]]; then
        dist/SyncDesk.app/Contents/MacOS/SyncDesk
    else
        dotnet run --project ui -c Release --no-build
    fi
fi
