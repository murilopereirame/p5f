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
check "the app was closed before the end" [ "$(grep -c "^done" "$DATA/p5f.log")" = 0 ]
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
check "it was not interrupted" [ "$(grep -c "^start pkgs" "$DATA/p5f.log")" = 1 ]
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
server PREPARE_MS=700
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

echo "$PASS passed, $FAIL failed"
[ $FAIL -eq 0 ]
