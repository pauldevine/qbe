#!/bin/bash
# transfer.sh [exe] [bytes] -- a file transfer round trip on a Victor 9000
# (MAME victor9k, MS-DOS 3.1, 9600 bit/s, serial port A).  The Victor receives
# a random binary file from the host's C-Kermit, then sends back what it
# received; both copies must match the original.
#
#   exe    default build/examples/ckermit/ckermit.exe (ckermitw.exe from the
#          C-Kermit tree is the reference)
#   bytes  default 16384
#   KEEP=dir   keep the packet logs and the program's output there
#
# The boot disk is a scratch copy of $VICTOR_KERMIT_DISK (default
# ~/projects/mame/victor_kermit.img).  Needs socat, kermit, vtg_image_util and
# MAME; exits 77 without one of them.  Several can run at once.
set -u
Q="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
EXE="${1:-$Q/build/examples/ckermit/ckermit.exe}"
BYTES="${2:-16384}"
DISK="${VICTOR_KERMIT_DISK:-$HOME/projects/mame/victor_kermit.img}"
MAME="${MAME:-$HOME/projects/mame/mame}"
SECS="${VICTOR_RUN_SECS:-600}"		# of emulated time, at most
WALL="${VICTOR_WALL_SECS:-300}"
[ -f "$EXE" ] || { echo "transfer: no program $EXE" >&2; exit 2; }
for t in socat kermit vtg_image_util; do
	command -v $t >/dev/null || { echo "transfer: no $t" >&2; exit 77; }
done
[ -x "$MAME" ] && [ -f "$DISK" ] || { echo "transfer: no MAME or $DISK" >&2; exit 77; }

W="$(mktemp -d -t ckxfer.XXXXXX)"
SOCAT=""; MAMEPID=""; HOST=""
cleanup() {
	for p in $HOST $MAMEPID $SOCAT; do
		pkill -9 -P "$p" 2>/dev/null; kill -9 "$p" 2>/dev/null
	done
	[ -n "${KEEP:-}" ] && { mkdir -p "$KEEP"; cp "$W"/*.log "$W"/victor/*.OUT "$W"/*.ksc "$KEEP" 2>/dev/null; }
	rm -rf "$W"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

head -c "$BYTES" /dev/urandom > "$W/round.bin"
cp "$DISK" "$W/disk.img"; chmod u+w "$W/disk.img"
printf '%s\r\n' 'ECHO OFF' \
	'IF EXIST ROUND.BIN DEL ROUND.BIN' \
	'CKTEST -l /dev/seriala -b 9600 -i -r > RECV.OUT' \
	'CKTEST -l /dev/seriala -b 9600 -i -s ROUND.BIN > SEND.OUT' \
	> "$W/AUTOEXEC.BAT"
vtg_image_util copy "$EXE" "$W/disk.img:0:\\CKTEST.EXE" >/dev/null &&
vtg_image_util copy "$W/AUTOEXEC.BAT" "$W/disk.img:0:\\AUTOEXEC.BAT" >/dev/null ||
	{ echo "transfer: cannot write to the disk copy" >&2; exit 1; }

PORT="$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1])')"
socat "TCP-LISTEN:$PORT,bind=127.0.0.1,reuseaddr" "pty,raw,echo=0,link=$W/line" 2>"$W/socat.log" &
SOCAT=$!
mkdir -p "$W/home" "$W/back"
cat > "$W/stop.lua" <<EOF
while true do
    emu.wait(1)
    local f = io.open('$W/stop', 'r')
    if f then f:close() break end
end
manager.machine:exit()
EOF
sleep 0.5
SDL_VIDEODRIVER=dummy "$MAME" victor9k -rompath "${MAME_ROMS:-$(dirname "$MAME")/roms}" \
	-homepath "$W/home" -cfg_directory "$W/home" -nvram_directory "$W/home" \
	-diff_directory "$W/home" -ram 896k -scsi:0 harddisk -hard1 "$W/disk.img" \
	-video none -sound none -nothrottle -skip_gameinfo -seconds_to_run "$SECS" \
	-autoboot_delay 0 -autoboot_script "$W/stop.lua" \
	-rs232a null_modem -bitb "socket.127.0.0.1:$PORT" >"$W/mame.log" 2>&1 &
MAMEPID=$!

for _ in $(seq 50); do [ -e "$W/line" ] && break; sleep 0.2; done
[ -e "$W/line" ] || { echo "transfer: MAME did not connect" >&2; cat "$W/mame.log" >&2; exit 1; }
cat > "$W/host.ksc" <<EOF
set exit warning off
set quiet on
set modem type none
set carrier-watch off
set line $W/line
set speed 9600
set flow none
set parity none
set retry-limit 100
set send timeout 5 fixed
set receive timeout 5
set file type binary
set file display none
set receive packet-length 1000
log packets $W/packets.log
send $W/round.bin
if fail exit 1
cd $W/back
receive
if fail exit 2
exit 0
EOF
start=$(date +%s)
kermit "$W/host.ksc" -Y </dev/null >"$W/host.log" 2>&1 &
HOST=$!
rc=timeout
while [ $(($(date +%s) - start)) -lt "$WALL" ]; do
	if ! kill -0 "$HOST" 2>/dev/null; then wait "$HOST"; rc=$?; HOST=""; break; fi
	kill -0 "$MAMEPID" 2>/dev/null || { rc="MAME ended"; break; }
	sleep 0.5
done
sleep 2				# let the Victor close its files
touch "$W/stop"
for _ in $(seq 20); do kill -0 "$MAMEPID" 2>/dev/null || break; sleep 0.5; done
# Into a directory of their own: round.bin and ROUND.BIN are one name here.
mkdir "$W/victor"
for f in RECV.OUT SEND.OUT ROUND.BIN; do
	vtg_image_util copy "$W/disk.img:0:\\$f" "$W/victor/$f" >/dev/null 2>&1
done

echo "host: rc=$rc, $(($(date +%s) - start)) s"
grep -h 'rxlost' "$W/victor/RECV.OUT" "$W/victor/SEND.OUT" 2>/dev/null | tr -d '\r'
ok=1
same() {
	if [ -f "$2" ] && cmp -s "$W/round.bin" "$2"; then echo "$1: $BYTES bytes, identical"
	else echo "$1: DIFFERENT ($([ -f "$2" ] && wc -c < "$2" || echo none) of $BYTES bytes)"; ok=0; fi
}
same "host to Victor" "$W/victor/ROUND.BIN"
same "Victor to host" "$(find "$W/back" -type f | head -1)"
[ $ok = 1 ] || { KEEP="${KEEP:-$Q/build/ckermit/transfer-failed}"; echo "logs: $KEEP"; }
[ $ok = 1 ]
