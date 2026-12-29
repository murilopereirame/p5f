#!/usr/bin/env bash
# Tests of the background part: the app and the payload as two programs, with
# a stand-in for the console's payload loader. Needs Node 20+.
#   tests/host/background.sh
set -u
cd "$(dirname "$0")/../.."
export OUT=build/host-background PORTS=18800
DATA=$PWD/$OUT/data
SHOTS=$PWD/$OUT/shots
T=$(mktemp -d)
TOKEN=p2f_testtoken
PORT=18767
PASS=0; FAIL=0; SRV=; LOADER=
ok()  { echo "PASS  $1"; PASS=$((PASS+1)); }
bad() { echo "FAIL  $1"; FAIL=$((FAIL+1)); [ -f "$DATA/p5f.log" ] && tail -5 "$DATA/p5f.log"; }
check() { local what=$1; shift; if "$@"; then ok "$what"; else bad "$what"; fi; }
bg_pid() { tail -1 "$T/pids" 2>/dev/null; }
bg_runs() { local p; p=$(bg_pid); [ -n "$p" ] && [ -d "/proc/$p" ] && ! grep -q "^State:.Z" "/proc/$p/status"; }
stop_bg() { for p in $(cat "$T/pids" 2>/dev/null); do kill -9 "$p" 2>/dev/null; done; rm -f "$T/pids"; }
trap 'stop_bg; kill $SRV $LOADER 2>/dev/null; rm -rf "$T"' EXIT

make -s -f tests/host/Makefile > "$T/build.log" 2>&1 || { cat "$T/build.log"; exit 1; }
rm -rf "$DATA" "$SHOTS"; mkdir -p "$DATA" "$SHOTS" "$T/root/pkgs"

GAME=EP0001-CUSA00001_00-GAME000000000000
head -c 20971520 /dev/urandom > "$T/root/big.bin"
echo hello > "$T/root/zz.txt"
node tests/host/make_pkg.mjs "$T/root/pkgs/game.pkg" 30000001 $GAME game
# The list is: pkgs/, big.bin, zz.txt.

server() { # NAME=value ... : (re)start the mock server
  if [ -n "$SRV" ]; then kill $SRV; wait $SRV 2>/dev/null; fi
  env "$@" node p2f-lib/tools/mock_server.mjs "$T/root" $PORT $TOKEN > "$T/server.log" 2>&1 & SRV=$!
  for _ in $(seq 50); do (exec 3<>/dev/tcp/127.0.0.1/$PORT) 2>/dev/null && return; sleep 0.1; done
  echo "the mock server did not start"; cat "$T/server.log"; exit 1
}
loader() { # elfldr or websrv
  local port=$((PORTS + 1))
  [ "$1" = websrv ] && port=$((PORTS + 2))
  if [ -n "$LOADER" ]; then kill $LOADER; wait $LOADER 2>/dev/null; fi
  node tests/host/loader.mjs "$1" $port "$T" & LOADER=$!
  for _ in $(seq 50); do (exec 3<>/dev/tcp/127.0.0.1/$port) 2>/dev/null && return; sleep 0.1; done
  echo "the loader did not start"; exit 1
}
app() { # script on stdin
  cat > "$T/script"
  P5F_SCRIPT=$T/script timeout 60 "$OUT/p5f" > "$T/app.log" 2>&1
}
wait_log() { for _ in $(seq 150); do grep -q "$1" "$DATA/p5f.log" 2>/dev/null && return; sleep 0.1; done; return 1; }
config() { printf 'url = http://127.0.0.1:%s\ntoken = %s\ndest = %s\n' $PORT $TOKEN "$1" > "$DATA/config.ini"; }
export INSTALL_DIR=$T/installed
reset() { rm -rf "$T/dl" "$T/dl2" "$INSTALL_DIR" "$DATA/p5f.log" "$DATA/queue.txt" "$T/background.log"; mkdir -p "$INSTALL_DIR"; }

# What is installed on this "console" (src/titles.c): two with a name, one
# without, and what must not be in the list.
TITLES=$PWD/$OUT/titles
rm -rf "$TITLES"
mkdir -p "$TITLES"/{CUSA00001,PPSA00002,CUSA00009,NPXS20001,external}
node -e '
const text = "First Game\0", key = "TITLE\0", b = Buffer.alloc(36 + 8 + 16);
b.write("\0PSF", 0, "latin1"); b.writeUInt32LE(36, 8); b.writeUInt32LE(44, 12); b.writeUInt32LE(1, 16);
b.writeUInt16LE(0x204, 22); b.writeUInt32LE(text.length, 24); b.writeUInt32LE(16, 28);
b.write(key, 36); b.write(text, 44);
require("fs").writeFileSync(process.argv[1] + "/CUSA00001/param.sfo", b);
require("fs").writeFileSync(process.argv[1] + "/PPSA00002/param.json", JSON.stringify(
  { localizedParameters: { defaultLanguage: "en-US", "en-US": { titleName: "Astro" } } }));' "$TITLES"

# 1. The app starts the background part; a download goes on without the app.
config "$T/dl"
reset
loader elfldr
server PREPARE_MS=1500
app <<S
wait 300
press down
press cross
log start big.bin
wait 300
shot $SHOTS/downloading.ppm
quit
S
check "the script ran to its end" [ $? -eq 0 ]
check "the app was closed before the end" [ "$(grep -c " done " "$DATA/p5f.log")" = 0 ]
wait_log "done big.bin"
check "a download goes on when the app is closed" cmp "$T/root/big.bin" "$T/dl/big.bin"
check "the background part notifies" grep -q "NOTIFY Downloaded: big.bin" "$T/background.log"
check "the key is private" [ "$(stat -c %a "$DATA/background.key")" = 600 ]
check "a copy for an autoloader" cmp "$OUT/p5f-background" "$DATA/p5f-background.elf"

# 2. The app comes back: the same background part, and its queue.
app <<S
wait 300
press r1
wait 100
shot $SHOTS/back.ppm
press options
press l1
press down
press down
press cross
log done zz.txt
press r1
press options
wait 300
quit
S
check "the app finds it again" [ "$(wc -l < "$T/pids")" = 1 ]
check "download from the second start" cmp "$T/root/zz.txt" "$T/dl/zz.txt"

# 3. The buttons: pause, resume, cancel.
reset
server PREPARE_MS=1500
app <<S
wait 300
press down
press cross
press down
press cross
log start big.bin
press square
log paused big.bin
log done zz.txt
press r1
wait 100
press cross
log done big.bin
quit
S
check "pause and resume" cmp "$T/root/big.bin" "$T/dl/big.bin"
reset
server PREPARE_MS=60000
app <<S
wait 300
press down
press cross
log start big.bin
press r1
wait 300
press options
wait 300
press square
log cancelled big.bin
quit
S
check "cancel" [ $? -eq 0 ]
check "a cancelled item is not saved" [ ! -s "$DATA/queue.txt" ]

# 4. An install goes on without the app. New settings wait for its end.
reset
server PREPARE_MS=1000 CUT_AFTER=3000000
app <<S
wait 300
press r2
log install pkgs/game.pkg
shot $SHOTS/installing.ppm
quit
S
config "$T/dl2"
OLD=$(bg_pid)
app <<S
wait 300
press down
press down
press cross
log done pkgs/game.pkg
log done zz.txt
wait 1500
press options
quit
S
check "an install goes on when the app is closed" cmp "$T/root/pkgs/game.pkg" "$INSTALL_DIR/$GAME.pkg"
check "it was not interrupted" [ "$(grep -c " start pkgs" "$DATA/p5f.log")" = 1 ]
check "new settings replace it after the install" [ "$(bg_pid)" != "$OLD" ]
check "the old one is gone" [ ! -d "/proc/$OLD" ]
server X=1
app <<S
wait 300
press down
press cross
log done big.bin
quit
S
check "the new settings are used" cmp "$T/root/big.bin" "$T/dl2/big.bin"

# 5. It crashes while the app is open: the app starts it again.
reset
server PREPARE_MS=2000
( wait_log "start big.bin"; kill -9 "$(bg_pid)" ) &
app <<S
wait 300
press down
press cross
log start big.bin
wait 700
shot $SHOTS/lost.ppm
log done big.bin
quit
S
check "a crashed background part is started again" cmp "$T/root/big.bin" "$T/dl2/big.bin"

# 5b. It crashes in an install: the console goes on where it was.
reset
stop_bg
export INSTALL_KEEPS=1
loader elfldr
server X=1
app <<S
wait 300
press r2
log install pkgs/game.pkg
quit
S
OLD=$(bg_pid)
# 9 MB in blocks: the file has its full size from the start.
for _ in $(seq 100); do [ "$(stat -c %b "$INSTALL_DIR/$GAME.pkg.tmp" 2>/dev/null || echo 0)" -gt 18000 ] && break; sleep 0.02; done
kill -SEGV "$OLD"
app <<S
log done pkgs/game.pkg
quit
S
check "an install survives a crash" cmp "$T/root/pkgs/game.pkg" "$INSTALL_DIR/$GAME.pkg"
check "the crash is in the log" grep -q "error background: crashed, signal 11 at main" "$DATA/p5f.log"
check "the console was asked only once" [ "$(grep -c "^INSTALL " "$T/background.log")" = 1 ]
check "it went on from the middle" grep -qE "^[1-9][0-9]{6,}-" "$INSTALL_DIR/$GAME.pkg.again"
check "nothing is left of it" [ ! -e "$DATA/install.txt" ]

# 5c. The console has lost the install: it starts again.
reset
app <<S
wait 300
press r2
log install pkgs/game.pkg
quit
S
kill -9 "$(bg_pid)" "$(cat "$INSTALL_DIR/$GAME.pkg.job")"
app <<S
log done pkgs/game.pkg
quit
S
check "an install that the console lost starts again" cmp "$T/root/pkgs/game.pkg" "$INSTALL_DIR/$GAME.pkg"
check "the log says so" grep -qE " (cannot go on with|the PS5 did not go on)" "$DATA/p5f.log"
unset INSTALL_KEEPS
stop_bg
loader elfldr

# 6. Nobody else gets in.
node -e '
const s = require("net").connect(+process.argv[1], "127.0.0.1", () => {
  const m = Buffer.from(JSON.stringify({ cmd: "hello", key: "" })), n = Buffer.alloc(4);
  n.writeUInt32LE(m.length); s.write(Buffer.concat([n, m]));
});
let got = 0;
s.on("data", (d) => got += d.length); s.on("error", () => {}); s.on("close", () => process.exit(got ? 1 : 0));' $PORTS
check "a wrong key is refused" [ $? -eq 0 ]

# 7. On its own, as an autoloader starts it: the saved queue goes on. A second
#    copy ends; the Homebrew Launcher can start it as well.
stop_bg; reset
printf 'W\t6\tzz.txt\n' > "$DATA/queue.txt"
"$DATA/p5f-background.elf" > "$T/alone.log" 2>&1 & echo $! >> "$T/pids"; disown
wait_log "done zz.txt"
check "the saved queue goes on without the app" cmp "$T/root/zz.txt" "$T/dl2/zz.txt"
timeout 10 "$DATA/p5f-background.elf" > "$T/second.log" 2>&1
check "a second copy ends" [ $? -eq 0 ]
check "and says so" grep -q "already runs" "$T/second.log"
check "the first goes on" bg_runs
stop_bg; reset
loader websrv
app <<S
wait 300
press down
press down
press cross
log done zz.txt
quit
S
check "started by the Homebrew Launcher" [ "$(wc -l < "$T/pids")" = 1 ]
check "and it works" cmp "$T/root/zz.txt" "$T/dl2/zz.txt"

# 8. A problem in the settings is shown, and goes away when it is fixed.
echo "dns = nonsense" >> "$DATA/config.ini"
P5F_NO_INPUT=1 app <<S
wait 1500
shot $SHOTS/problem.ppm
quit
S
config "$T/dl"
reset
app <<S
wait 300
press down
press down
press cross
log done zz.txt
quit
S
check "it works after the settings are fixed" cmp "$T/root/zz.txt" "$T/dl/zz.txt"

# 9. The web page. It is there without the app; its code and logins stay the
#    same after a restart, until web_password changes.
stop_bg; reset
mkdir -p "$T/ssd"; echo ssd > "$T/ssd/ssd.txt"
server PREPARE_MS=700 "MOUNTS=Games SSD=$T/ssd"
backend() {
  "$DATA/p5f-background.elf" > "$T/alone.log" 2>&1 & echo $! >> "$T/pids"; disown
  for _ in $(seq 50); do (exec 3<>/dev/tcp/127.0.0.1/$((PORTS + 3))) 2>/dev/null && return; sleep 0.1; done
}
login() { curl -s -o /dev/null -w '%{http_code}' -H 'X-P5F: 1' -d "{\"code\":\"$1\"}" "http://127.0.0.1:$((PORTS + 3))/api/login"; }
backend
node tests/host/web.mjs $((PORTS + 3)) "$DATA/web.login" | tee "$T/web.log"
PASS=$((PASS + $(grep -c "^PASS" "$T/web.log"))); FAIL=$((FAIL + $(grep -c "^FAIL" "$T/web.log")))
check "the web tests ran to their end" grep -q "does not notice" "$T/web.log"
check "the login file is private" [ "$(stat -c %a "$DATA/web.login")" = 600 ]
CODE=$(head -1 "$DATA/web.login")
stop_bg; backend
check "the same code after a restart" [ "$(login "$CODE")" = 200 ]
stop_bg; echo "web_password = my own" >> "$DATA/config.ini"; backend
check "web_password" [ "$(login "my own")" = 200 ]
check "the code does not work then" [ "$(login "$CODE")" = 403 ]
stop_bg; echo "web_port = 0" >> "$DATA/config.ini"; backend
check "web_port = 0 turns it off" [ "$(login "my own")" = 000 ]
stop_bg
config "$T/dl"
app <<S
wait 1200
shot $SHOTS/sign.ppm
quit
S

# 10. When the queue is finished. The menu is: nothing, exit, rest mode, turn
#     off, restart, an app, an item of the queue. It happens after 2 seconds.
did() { cat "$T/background.log" 2>/dev/null | grep -cE "^(POWER|LAUNCH) $1"; }
fresh() { stop_bg; reset; loader elfldr; }   # with the environment of now
fresh
server PREPARE_MS=700
app <<S
wait 300
press r3
wait 50
shot $SHOTS/after-menu.ppm
press down
press down
press cross
wait 300
shot $SHOTS/after-queue.ppm
press l1
wait 50
shot $SHOTS/after-files.ppm
press down
press down
press cross
log done zz.txt
wait 700
shot $SHOTS/after-countdown.ppm
log finished: do 2
quit
S
check "rest mode after the queue" [ "$(did rest)" = 1 ]
check "a notification says so first" grep -q "NOTIFY The queue is finished. The PS5 enters rest mode in 2 seconds" "$T/background.log"
check "it happens once" [ ! -e "$DATA/after.txt" ]
app <<S
wait 300
press down
press cross
log done big.bin
wait 3000
quit
S
check "not again after the next queue" [ "$(did rest)" = 1 ]

fresh
app <<S
wait 300
press r3
press down
press down
press down
press cross
press l1
press down
press down
press cross
log The queue is finished
wait 300
press circle
wait 2500
quit
S
check "O in the countdown stops it" [ "$(did off)" = 0 ]

# A paused item is not finished; the choice outlives the backend.
fresh
server PREPARE_MS=2000
app <<S
wait 300
press r3
press down
press down
press down
press cross
press l1
press down
press cross
press down
press cross
log start big.bin
press square
log paused big.bin
log done zz.txt
wait 3000
quit
S
check "a paused item holds it back" [ "$(did off)" = 0 ]
stop_bg
app <<S
wait 300
press r1
wait 100
press cross
log finished: do 3
quit
S
check "turn off, also after a restart of the backend" [ "$(did off)" = 1 ]

# Exit: the app closes by itself (the script would end with an error).
fresh
app <<S
wait 300
press r3
press down
press cross
press l1
press down
press down
press cross
log never
S
check "exit closes the app" [ $? -eq 0 ]
check "the backend goes on" bg_runs

# Launch: an app, with the app closed first.
fresh
app <<S
wait 300
press r3
press up
press up
press cross
wait 100
shot $SHOTS/after-apps.ppm
press down
press down
press cross
press l1
press down
press down
press cross
log never
S
check "launching an app closes P5F" [ $? -eq 0 ]
wait_log "Started First Game"
check "launch an app" [ "$(did CUSA00001)" = 1 ]

# Launch an item: it is installed; it fails; it is removed.
fresh
app <<S
wait 300
press r2
press r3
press up
press cross
wait 100
shot $SHOTS/after-items.ppm
press cross
log done pkgs/game.pkg
log never
S
wait_log "Started game.pkg"
check "launch what the queue installed" [ "$(did CUSA00001)" = 1 ]
export INSTALL_REFUSE=1; fresh; unset INSTALL_REFUSE
app <<S
wait 300
press r2
press r3
press up
press cross
press cross
log was not installed, so nothing
wait 2500
quit
S
check "an item that fails starts nothing" [ "$(did "")" = 0 ]
fresh
server PREPARE_MS=60000
app <<S
wait 300
press r2
press down
press down
press cross
press r3
press up
press cross
press cross
wait 300
press square
wait 500
press square
quit
S
check "a removed item starts nothing" [ ! -e "$DATA/after.txt" ]

# A game is open: do not close it.
export GAME_OPEN=1; fresh; unset GAME_OPEN
server X=1
app <<S
wait 300
press r3
press up
press up
press cross
press cross
press l1
press down
press down
press cross
log never
S
wait_log "was not started: another game"
check "an open game is not replaced" [ "$(did "")" = 0 ]
export POWER_FAILS=1; fresh; unset POWER_FAILS
app <<S
wait 300
press r3
press down
press down
press down
press down
press cross
press l1
press down
press down
press cross
log did not restart: error 80b60004
wait 300
shot $SHOTS/after-failed.ppm
quit
S
check "it says when the console refuses" [ $? -eq 0 ]

echo "$PASS passed, $FAIL failed"
[ $FAIL -eq 0 ]
