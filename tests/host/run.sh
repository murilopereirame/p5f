#!/usr/bin/env bash
# App tests: the whole app (screen, buttons, queue, downloads) built for
# Linux, driven by scripts, against p2f-lib's mock server. Needs Node 20+.
#   tests/host/run.sh
# Screenshots are kept in build/host-test/shots/*.ppm.
set -u
cd "$(dirname "$0")/../.."
OUT=$PWD/build/host-test
DATA=$OUT/data
SHOTS=$OUT/shots
T=$(mktemp -d)
TOKEN=p2f_testtoken
PORT=18766
PASS=0; FAIL=0; SRV=
ok()  { echo "PASS  $1"; PASS=$((PASS+1)); }
bad() { echo "FAIL  $1"; FAIL=$((FAIL+1)); [ -f "$DATA/p5f.log" ] && tail -5 "$DATA/p5f.log"; }
check() { local what=$1; shift; if "$@"; then ok "$what"; else bad "$what"; fi; }
trap '[ -n "$SRV" ] && kill $SRV 2>/dev/null; rm -rf "$T"' EXIT

make -s -f tests/host/Makefile > "$T/build.log" 2>&1 || { cat "$T/build.log"; exit 1; }
rm -rf "$DATA" "$SHOTS"; mkdir -p "$SHOTS"

mkdir -p "$T/root/games/sub"
head -c 20971520 /dev/urandom > "$T/root/big.bin"
head -c 300000   /dev/urandom > "$T/root/games/a.bin"
head -c 5000     /dev/urandom > "$T/root/games/sub/b.bin"
echo hello > "$T/root/zz.txt"

server() { # NAME=value ... : (re)start the mock server
  if [ -n "$SRV" ]; then kill $SRV; wait $SRV 2>/dev/null; fi
  env "$@" node p2f-lib/tools/mock_server.mjs "$T/root" $PORT $TOKEN > "$T/server.log" 2>&1 & SRV=$!
  for _ in $(seq 50); do (exec 3<>/dev/tcp/127.0.0.1/$PORT) 2>/dev/null && return; sleep 0.1; done
  echo "the mock server did not start"; cat "$T/server.log"; exit 1
}
app() { # script on stdin
  cat > "$T/script"
  P5F_SCRIPT=$T/script timeout 60 "$OUT/p5f" > "$T/app.log" 2>&1
}
DL=$T/dl

# 1. First start: writes a config file and says what to do.
P5F_NO_INPUT=1 app <<S
wait 50
shot $SHOTS/setup.ppm
quit
S
check "first start writes config.ini" grep -q "^token = p2f_REPLACE_ME" "$DATA/config.ini"

printf 'url = http://127.0.0.1:%s\ntoken = %s\ndest = %s\n' $PORT $TOKEN "$DL" > "$DATA/config.ini"

# 2. The list is: games/, big.bin, zz.txt. Queue big.bin, then the folder.
server X=1
app <<S
wait 300
shot $SHOTS/files.ppm
press down
press cross
log done big.bin
press up
press cross
wait 300
press triangle
log done games
press r1
wait 100
shot $SHOTS/queue-done.ppm
quit
S
check "the script ran to its end" [ $? -eq 0 ]
check "download a file" cmp "$T/root/big.bin" "$DL/big.bin"
check "download a folder" diff -r "$T/root/games" "$DL/games"
check "a notification for each finished download" [ "$(grep -c 'NOTIFY Downloaded' "$T/app.log")" = 2 ]

# 3. Pause while the server prepares the file, end the app, start it again:
#    the paused item is still there; resume it.
rm -rf "$DL" "$DATA/p5f.log"
server PREPARE_MS=2500
app <<S
wait 300
press down
press cross
press down
press cross
log start big.bin
wait 600
shot $SHOTS/preparing.ppm
press square
log paused big.bin
log done zz.txt
press r1
wait 100
shot $SHOTS/queue-paused.ppm
quit
S
check "a paused item does not block the queue" cmp "$T/root/zz.txt" "$DL/zz.txt"
check "the paused item is saved" grep -q "^P.*big.bin$" "$DATA/queue.txt"
app <<S
wait 300
press r1
wait 100
press cross
log done big.bin
quit
S
check "resume after a restart" cmp "$T/root/big.bin" "$DL/big.bin"
check "the queue file is empty at the end" [ ! -s "$DATA/queue.txt" ]

# 4. The connection drops in the middle: retry and resume.
rm -rf "$DL" "$DATA/p5f.log"
server CUT_AFTER=5000000 RANGE_LOG="$T/ranges"
app <<S
wait 300
press down
press cross
log retry 1/8
wait 300
shot $SHOTS/retry.ppm
log done big.bin
quit
S
check "a dropped connection resumes" cmp "$T/root/big.bin" "$DL/big.bin"
check "the retry continued from the middle" grep -qE "bytes=[1-9]" "$T/ranges"

# 5. Cancel takes the item out of the queue.
rm -rf "$DL" "$DATA/p5f.log"
server PREPARE_MS=60000
app <<S
wait 300
press down
press cross
log start big.bin
press r1
wait 100
press square
log cancelled big.bin
quit
S
check "cancel a download" [ $? -eq 0 ]
check "a cancelled item is not saved" [ ! -s "$DATA/queue.txt" ]

# 6. No server: an error on the screen, no crash.
kill $SRV; wait $SRV 2>/dev/null; SRV=
app <<S
wait 500
shot $SHOTS/no-server.ppm
press options
wait 200
quit
S
check "no server: the app keeps running" [ $? -eq 0 ]

echo "$PASS passed, $FAIL failed"
[ $FAIL -eq 0 ]
