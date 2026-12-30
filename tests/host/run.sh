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

# 2b. O twice in the first folder ends the app; once does nothing.
app <<S
wait 300
press circle
wait 3300
press circle
wait 200
shot $SHOTS/exit.ppm
press circle
wait 5000
shot $SHOTS/not-reached.ppm
quit
S
check "O twice ends the app" grep -q "app: closed, by the user" "$DATA/p5f.log"
check "O once does not" [ -f "$SHOTS/exit.ppm" -a ! -f "$SHOTS/not-reached.ppm" ]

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
echo "connections = 1" >> "$DATA/config.ini"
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
check "one connection: the drop is a failed try" grep -q "retry 1/8" "$DATA/p5f.log"
check "a dropped connection resumes" cmp "$T/root/big.bin" "$DL/big.bin"
check "the retry continued from the middle" grep -qE "bytes=[1-9]" "$T/ranges"

# 4b. With several connections a dropped one is no failure.
sed -i 's/^connections = 1$/connections = 3/' "$DATA/config.ini"
for how in "PEAK_LOG=$T/peak" CUT_EVERY=700000; do
rm -rf "$DL" "$DATA/p5f.log"
server "$how"
app <<S
wait 300
press down
press cross
log done big.bin
quit
S
check "several connections (${how%%=*})" cmp "$T/root/big.bin" "$DL/big.bin"
done
check "as many as config.ini says" [ "$(cat "$T/peak")" = 3 ]
check "dropped connections are no failed try" sh -c "! grep -q retry '$DATA/p5f.log'"
sed -i '/^connections = /d' "$DATA/config.ini"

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

# 7. Streamed installs. tests/host/installer.mjs plays the console's
#    installer: what it "installs" ends up in $INSTALL_DIR.
export INSTALL_DIR=$T/installed
PKGS=$T/root/pkgs
reset() { rm -rf "$DL" "$INSTALL_DIR" "$DATA/p5f.log" "$DATA/queue.txt"; mkdir -p "$INSTALL_DIR"; }
make_pkg() { node tests/host/make_pkg.mjs "$@"; }
installed() { cmp "$1" "$INSTALL_DIR/$2.pkg"; }
GAME=EP0001-CUSA00001_00-GAME000000000000
PATCH=EP0001-CUSA00001_00-PATCH00000000000
DLC=EP0001-CUSA00001_00-DLC0000000000000
PS5=EP0001-PPSA00001_00-GAME000000000000
mkdir -p "$PKGS/sub"
# pkgs/ is: sub/, ._c-game.pkg, a-dlc.pkg, b-patch.pkg, c-game.pkg, readme.txt.
make_pkg "$PKGS/a-dlc.pkg"    700000 $DLC dlc
make_pkg "$PKGS/b-patch.pkg" 3000000 $PATCH patch
make_pkg "$PKGS/c-game.pkg" 30000001 $GAME game
make_pkg "$PKGS/sub/ps5.PKG" 9000000 $PS5 ps5
make_pkg "$T/root/part_0.pkg" 2000000 $GAME part
echo junk > "$PKGS/._c-game.pkg"
echo text > "$PKGS/readme.txt"
# The root list is now: games/, pkgs/, big.bin, part_0.pkg, zz.txt.

# 7a. R2 on a folder: every package in it, the game before its update and DLC.
reset
server RANGE_LOG="$T/ranges"
app <<S
wait 300
press down
press r2
log start pkgs/c-game.pkg
wait 200
shot $SHOTS/installing.ppm
press r1
wait 50
shot $SHOTS/install-queue.ppm
log done pkgs/a-dlc.pkg
log done pkgs/b-patch.pkg
quit
S
check "install a folder: the script ran to its end" [ $? -eq 0 ]
check "install a game" installed "$PKGS/c-game.pkg" $GAME
check "install an update" installed "$PKGS/b-patch.pkg" $PATCH
check "install a DLC" installed "$PKGS/a-dlc.pkg" $DLC
check "install a PS5 package in a subfolder" installed "$PKGS/sub/ps5.PKG" $PS5
check "the game goes before its update and DLC" [ "$(grep "^INSTALL " "$T/app.log" | awk '{print $2}' | tr '\n' ' ')" = "ps5.PKG c-game.pkg a-dlc.pkg b-patch.pkg " ]
check "no package is saved" [ -z "$(find "$DL" -type f 2>/dev/null)" ]
check "the queue is empty after the installs" [ ! -s "$DATA/queue.txt" ]

# The app also reads the packages it shows (section 8). Let it do that now, so
# that the faults below hit the install.
app <<S
wait 300
press down
press cross
wait 2000
quit
S

# 7b. The connection drops, and the server is away for a while.
reset
server CUT_AFTER=200000
( for _ in $(seq 200); do grep -q "install pkgs/c-game" "$DATA/p5f.log" 2>/dev/null && break; sleep 0.05; done
  kill -STOP $SRV; sleep 1; kill -CONT $SRV ) &
app <<S
wait 300
press down
press cross
wait 200
press down
press down
press down
press down
press r2
log done pkgs/c-game.pkg
quit
S
check "a dropped connection does not end an install" installed "$PKGS/c-game.pkg" $GAME
check "the drop was retried" grep -q "retry 1/8 for pkgs/c-game.pkg" "$DATA/p5f.log"

# 7b2. Error pages in the middle: from a proxy in front of the server, and
#      the server's own 404 for a file that is away for a moment.
reset
server RAW_FAIL=3:404html,404json,503
app <<S
wait 300
press down
press cross
wait 200
press down
press down
press down
press down
press r2
log done pkgs/c-game.pkg
quit
S
check "a 404 in the middle does not end an install" installed "$PKGS/c-game.pkg" $GAME
check "the log says who sent it" grep -qE "retry ./8 for pkgs/c-game.pkg: a range request got HTTP (404|503)" "$DATA/p5f.log"

# 7c. Damaged data never reaches the installer.
reset
server CORRUPT_RANGES=3
app <<S
wait 300
press down
press cross
wait 200
press down
press down
press down
press down
press r2
log done pkgs/c-game.pkg
quit
S
check "damaged data is fetched again" installed "$PKGS/c-game.pkg" $GAME
check "the damage was seen" grep -q "failed its hash" "$DATA/p5f.log"

# 7d. Files that cannot be installed; the others still are.
reset
server X=1
app <<S
wait 300
press down
press down
press r2
wait 100
shot $SHOTS/not-a-pkg.ppm
press down
press r2
log Failed: part_0.pkg
quit
S
check "a part of a split package is refused" grep -q "Failed: part_0.pkg - the package is not complete" "$DATA/p5f.log"
check "other files are not queued" [ "$(grep -c " start " "$DATA/p5f.log")" = 1 ]
check "a failed install waits after a restart" grep -q "^PI.*part_0.pkg$" "$DATA/queue.txt"

# 7d2. log_level: debug has every request and who answered; off has nothing.
echo "log_level = debug" >> "$DATA/config.ini"
reset
server RAW_FAIL=0:404html
app <<S
wait 300
press down
press down
press cross
log done part_0.pkg
quit
S
check "a debug log has the requests" grep -qE "^[0-9-]{10} [0-9:]{8}Z debug GET /api/raw.*: HTTP 404 from 127.0.0.1:[0-9]+ \(proxy/1.0\)" "$DATA/p5f.log"
check "the token is not in the log" [ "$(grep -c "$TOKEN" "$DATA/p5f.log")" = 0 ]
sed -i 's/^log_level.*/log_level = off/' "$DATA/config.ini"
rm -f "$DATA/p5f.log"
app <<S
wait 500
quit
S
check "log_level = off" [ ! -e "$DATA/p5f.log" ]
sed -i '/log_level/d' "$DATA/config.ini"
server X=1

# 7e. The console refuses the package.
reset
INSTALL_REFUSE=1 app <<S
wait 300
press down
press cross
wait 200
press down
press down
press down
press down
press r2
log Failed: pkgs/c-game.pkg
quit
S
check "the console's error is shown" grep -q "error 80990015" "$DATA/p5f.log"

# 7f. Pause does nothing, cancel stops the install.
reset
server PREPARE_MS=1500
app <<S
wait 300
press down
press cross
wait 200
press down
press down
press down
press down
press r2
log start pkgs/c-game.pkg
press square
press r1
wait 100
press square
log cancelled pkgs/c-game.pkg
quit
S
check "cancel an install" [ $? -eq 0 ]
check "nothing was installed" [ -z "$(ls "$INSTALL_DIR")" ]

# 7g. An install that the app's end interrupted starts again; auto_install.
echo "auto_install = 1" >> "$DATA/config.ini"
reset
server PREPARE_MS=1500
app <<S
wait 300
press down
press cross
wait 200
press down
press down
press down
press down
press cross
log start pkgs/c-game.pkg
quit
S
check "an interrupted install is saved" grep -q "^WI.*c-game.pkg$" "$DATA/queue.txt"
app <<S
log done pkgs/c-game.pkg
quit
S
check "it starts again with the app" installed "$PKGS/c-game.pkg" $GAME
check "auto_install: X does not download" [ ! -e "$DL/c-game.pkg" ]
sed -i '/auto_install/d' "$DATA/config.ini"

# 8. Names, versions and covers. The app keeps what it read in covers/.
reset
rm -rf "$PKGS" "$T/root/part_0.pkg" "$DATA/covers"
mkdir -p "$PKGS"
node -e '
const zlib = require("zlib"), n = 512, raw = Buffer.alloc(n * (n * 3 + 1), 200);
for (let y = 0; y < n; y++) raw[y * (n * 3 + 1)] = 0;
const crc = (b) => { let c = ~0; for (const x of b) { c ^= x; for (let k = 0; k < 8; k++) c = c >>> 1 ^ (c & 1 ? 0xedb88320 : 0); } return ~c >>> 0; };
const chunk = (t, d) => { const b = Buffer.concat([Buffer.from(t), d]), l = Buffer.alloc(4), c = Buffer.alloc(4); l.writeUInt32BE(d.length); c.writeUInt32BE(crc(b)); return Buffer.concat([l, b, c]); };
const head = Buffer.alloc(13); head.writeUInt32BE(n, 0); head.writeUInt32BE(n, 4); head[8] = 8; head[9] = 2;
require("fs").writeFileSync(process.argv[1], Buffer.concat([Buffer.from("89504e470d0a1a0a", "hex"), chunk("IHDR", head), chunk("IDAT", zlib.deflateSync(raw)), chunk("IEND", Buffer.alloc(0))]));
' "$T/icon.png"
make_pkg "$PKGS/a.pkg" 3000000 $PATCH patch "First Name" 01.04 "$T/icon.png"
make_pkg "$PKGS/b.pkg" 3000000 $PS5 ps5 "Second Name" 01.002.000 "$T/icon.png"
make_pkg "$PKGS/c.pkg" 3000000 $GAME game "Third Name" 01.00
make_pkg "$PKGS/d.pkg" 3000000 $GAME game
known() { grep -l "$1" "$DATA/covers/"* 2>/dev/null | head -1; }
server X=1
app <<S
wait 300
press down
press cross
wait 2500
shot $SHOTS/details.ppm
quit
S
check "read a PS4 package's name" [ -n "$(known "First Name")" ]
check "read a PS5 package's name" [ -n "$(known "Second Name")" ]
check "read a version" grep -q "1\.04" "$(known "First Name")"
check "keep the cover" [ "$(stat -c %s "$(known "First Name")")" -gt 235200 ]
check "a package without a cover" [ "$(stat -c %s "$(known "Third Name")")" -lt 10000 ]
check "a package with a broken table" [ "$(ls "$DATA/covers" | wc -l)" = 4 ]

# The server has to hash the files first.
reset
rm -rf "$DATA/covers"
server PREPARE_MS=60000
app <<S
wait 300
press down
press cross
wait 2500
shot $SHOTS/details-preparing.ppm
quit
S
check "no details while the server prepares" [ -z "$(ls "$DATA/covers")" ]

# 9. Mounts: L2 opens the menu. The same path is in two of them.
reset
rm -f "$DATA/mount.txt"
mkdir -p "$T/ssd/games/sub" "$T/usb"
head -c 400000 /dev/urandom > "$T/ssd/games/sub/c.bin"
head -c 1048576 /dev/urandom > "$T/ssd/zz.txt"
make_pkg "$T/ssd/other.pkg" 3000000 $GAME ssd
echo usb > "$T/usb/u.txt"
M="MOUNTS=Games SSD=$T/ssd,7=$T/usb"
server "$M" PREPARE_MS=700
app <<S
wait 300
shot $SHOTS/mounts-closed.ppm
press l2
wait 50
shot $SHOTS/mounts-menu.ppm
press down
press cross
wait 300
shot $SHOTS/mounts-other.ppm
press circle
wait 200
press down
press r2
log done mount://Games SSD/other.pkg
press down
press cross
log done mount://Games SSD/zz.txt
press up
press up
press cross
wait 300
shot $SHOTS/mounts-folder.ppm
press triangle
log done mount://Games SSD/games
press r1
wait 100
shot $SHOTS/mounts-queue.ppm
press l1
press circle
wait 300
press square
press triangle
wait 200
quit
S
check "mounts: the script ran to its end" [ $? -eq 0 ]
check "download from another mount" cmp "$T/ssd/zz.txt" "$DL/zz.txt"
check "download a folder from another mount" diff -r "$T/ssd/games" "$DL/games"
check "install from another mount" installed "$T/ssd/other.pkg" $GAME
check "a message without mount://" grep -q "NOTIFY Downloaded: Games SSD/zz.txt" "$T/app.log"
check "a whole mount is not queued" [ "$(grep -c " start " "$DATA/p5f.log")" = 3 ]
check "the mount is remembered" [ "$(cat "$DATA/mount.txt")" = "Games SSD" ]

# 9b. It starts in that mount. A paused item keeps its mount over a restart.
reset
server "$M" PREPARE_MS=3000
app <<S
wait 300
press down
press down
press cross
log start mount://Games SSD/zz.txt
press square
log paused mount://Games SSD/zz.txt
press l2
press down
press cross
wait 300
press cross
log done mount://3/u.txt
quit
S
check "start in the mount chosen last" [ $? -eq 0 ]
check "a mount with a number as its name" cmp "$T/usb/u.txt" "$DL/u.txt"
app <<S
wait 300
press r1
wait 100
press cross
log done mount://Games SSD/zz.txt
quit
S
check "a queued item keeps its mount" cmp "$T/ssd/zz.txt" "$DL/zz.txt"
rm -f "$DATA/p5f.log"
app <<S
wait 300
press circle
wait 50
press circle
wait 5000
S
check "O twice ends the app in any mount" grep -q "app: closed, by the user" "$DATA/p5f.log"

# 9c. What was chosen is gone: the mount set for the user. No access to the
#     default mount: another one. A server from before mounts: its files.
first_file() { # NAME=value ... : queue the first file of the first screen
  reset
  server "$@"
  app <<S
wait 300
press up
press cross
log done $FILE
quit
S
}
echo gone > "$DATA/mount.txt"
FILE=mount://3/u.txt first_file "$M" USER_MOUNT=3
check "the mount set for the user" cmp "$T/usb/u.txt" "$DL/u.txt"
FILE="mount://Games SSD/zz.txt" first_file "$M" DENY_DEFAULT=1
check "no access to the default mount" cmp "$T/ssd/zz.txt" "$DL/zz.txt"
FILE=zz.txt first_file NO_MOUNTS=1
check "a server without mounts" cmp "$T/root/zz.txt" "$DL/zz.txt"
rm -f "$DATA/mount.txt"

# 10. No server: an error on the screen, no crash.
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
