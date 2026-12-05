#!/bin/bash
# Host tool: watch the Switch 2 port while it runs, over the console's FTP server (ftpd keeps serving while a game
# is in the foreground). The port flushes its logs to the card every second; this reads them back.
#   live.sh <ip:port> status                 the port's status.txt (version, uptime, memory, log size)
#   live.sh <ip:port> tail [N] [log]         the last N lines (default 60) of a log (default stderr.log)
#   live.sh <ip:port> follow [log]           print new lines of a log as they arrive (Ctrl+C stops)
#   live.sh <ip:port> pull                   copy the whole logs/ folder to work/live/<time>/
#   live.sh <ip:port> cmd 'KEY=VALUE' ...    send commands (cmd.txt; the port acks each one in stderr.log as [cmd])
#   live.sh <ip:port> mark 'TEXT'            put a [mark] line in stderr.log (to tag what you are doing in game)
#   live.sh <ip:port> probe [tail N]         the hardware probe's status / log (switch/inf2probe/logs)
#   live.sh <ip:port> ls [dir]               list a folder on the card (default the port's logs/)
# Env: LIVE_APP (default /switch/infamous2-port), LIVE_USER/LIVE_PASS when ftpd asks for a login.
set -u
R="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
[ $# -ge 2 ] || { sed -n '2,13p' "$0"; exit 2; }
HOST="$1"; what="$2"; shift 2
APP="${LIVE_APP:-/switch/infamous2-port}"
LOGS="$APP/logs"
auth=(); [ -n "${LIVE_USER:-}" ] && auth=(--user "$LIVE_USER:${LIVE_PASS:-}")
ftp() { curl -s --show-error --ftp-pasv --connect-timeout 5 --max-time "${LIVE_TIMEOUT:-60}" "${auth[@]}" "$@"; }
url() { echo "ftp://$HOST$1"; }
get() { ftp "$(url "$1")"; }
put_text() {   # put_text <remote path> <text>
    local tmp; tmp="$(mktemp)"; printf '%s\n' "$2" > "$tmp"
    ftp -T "$tmp" "$(url "$1")"; local rc=$?; rm -f "$tmp"; return $rc
}
case "$what" in
    status) get "$LOGS/status.txt" ;;
    tail)   n="${1:-60}"; log="${2:-stderr.log}"
            size=$(ftp -I "$(url "$LOGS/$log")" | tr -d '\r' | sed -n 's/^Content-Length: //p')
            if [ -n "$size" ] && [ "$size" -gt 262144 ]; then ftp -r "$((size - 262144))-" "$(url "$LOGS/$log")" | tail -n "$n"
            else get "$LOGS/$log" | tail -n "$n"; fi ;;
    follow) log="${1:-stderr.log}"; off=0
            size=$(ftp -I "$(url "$LOGS/$log")" | tr -d '\r' | sed -n 's/^Content-Length: //p'); off="${size:-0}"
            echo "== following $LOGS/$log from byte $off (Ctrl+C stops)"
            while :; do
                size=$(ftp -I "$(url "$LOGS/$log")" | tr -d '\r' | sed -n 's/^Content-Length: //p')
                if [ -n "$size" ]; then
                    [ "$size" -lt "$off" ] && { echo "== log restarted or rotated"; off=0; }
                    [ "$size" -gt "$off" ] && { ftp -r "$off-$((size - 1))" "$(url "$LOGS/$log")"; off="$size"; }
                fi
                sleep "${LIVE_EVERY:-2}"
            done ;;
    pull)   d="$R/work/live/$(date +%Y%m%d-%H%M%S)"; mkdir -p "$d"
            for f in $(ftp -l "$(url "$LOGS/")" | tr -d '\r'); do ftp -o "$d/$f" "$(url "$LOGS/$f")" && echo "  $f"; done
            echo "== $d" ;;
    cmd)    [ $# -ge 1 ] || { echo "cmd needs KEY=VALUE"; exit 2; }
            text="$(printf '%s\n' "$@")"; put_text "$LOGS/cmd.txt" "$text" && echo "== sent: $*" ;;
    mark)   put_text "$LOGS/cmd.txt" "mark=$*" && echo "== mark sent" ;;
    probe)  if [ "${1:-}" = tail ]; then get /switch/inf2probe/logs/probe.log | tail -n "${2:-80}"
            else get /switch/inf2probe/logs/status.txt; fi ;;
    ls)     ftp -l "$(url "${1:-$LOGS}/")" | tr -d '\r' ;;
    *)      echo "unknown: $what"; exit 2 ;;
esac
