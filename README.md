# P5F (powered by P2F)

A PS5 homebrew app that downloads files from a
[peer-to-file](https://github.com/murilopereirame/peer-to-file) server. It is
the PS5 version of [P2PS](https://github.com/murilopereirame/p2ps) (PS4) and
has the same features. The download client is
[p2f-lib](https://github.com/murilopereirame/p2f-lib).

- Browse the server and queue files or whole folders.
- Install a `.pkg` [while it downloads](#install-while-downloading), without
  saving it first.
- A queue with pause, resume, cancel and reorder. It survives a restart.
- Downloads and installs [go on in the background](#in-the-background) while
  you play or when the app is closed.
- A [web page](#from-a-browser) to manage it from a phone or PC.
- Resumable downloads, decrypted on the console (AES-256-CTR) and checked
  with SHA-256.
- HTTP or HTTPS (TLS 1.2, with certificate check).
- An optional [WireGuard](#wireguard) tunnel to reach a server that is only
  on your VPN.

**Status:** the app runs on a PS5 with firmware 14.23. The background part is
tested on Linux and has not been tried on a console yet.

## Install

You need a jailbroken PS5 with the
[Homebrew Launcher](https://github.com/ps5-payload-dev/websrv) (websrv)
running, and a way to copy files to it (for example FTP).

1. Get the zip from the [releases](../../releases), or build it (below).
2. Unpack it in `/data/homebrew`, so that `/data/homebrew/P5F/eboot.elf`
   exists. (`homebrew/` on a USB drive works too.)
3. Start **P5F** from the Homebrew Launcher once. The app writes
   `/data/p5f/config.ini`.
4. Edit that file:
   ```ini
   url   = https://files.example.com
   token = p2f_...
   dest  = /data/p5f/downloads
   ```
   `url` can also be plain HTTP with a port (`http://10.0.0.1:8000`).
   Optional keys: `ca` ([HTTPS](#https)), `dns` ([host names](#host-names-dns)),
   `wireguard` ([WireGuard](#wireguard)), `retry_expire` ([retries](#retries)),
   `connections` ([speed](#speed)),
   `auto_install` ([installs](#install-while-downloading)), `web_port` and
   `web_password` ([web page](#from-a-browser)), `log_level` ([log](#use)).
   A comment needs its own line, starting with `#`.
   Make the token on the server with `node src/server/cli.ts add-token <user> <name>`.
5. Start the app again. To end it, press O twice in the first folder.

### Why not an app on the home screen?

P2PS is a `.pkg` with its own home screen icon. On the PS5, an installed
homebrew title runs in a sandbox and should not count on reaching `/data` or
a USB drive, so it could not save downloads where you can use them. An app
started by the Homebrew Launcher has normal file access.

## Use

L1 and R1 switch between the file list and the queue. The strip at the
bottom always shows the download or install in progress and what comes next.

The panel on the right shows the item under the cursor. For a `.pkg` that is
its cover, name, version, title ID, size and the space left after installing.
The app reads these from the package on the server, after the cursor rests on
it for a moment. The first time, the server has to hash the whole file before
it can send anything, so the details of a large package can take a while; the
panel says so. Covers and names are kept in `/data/p5f/covers` (at most
512 files, safe to delete).

File list:

| Button | Action |
|---|---|
| Up / Down | Move the cursor (hold to repeat). |
| Left / Right | Move one page. |
| X | Open a folder, or add a file to the queue. |
| Triangle | Add the current folder to the queue. |
| O | Go to the parent folder. In the first folder: press it twice to exit P5F. |
| Square | Pause the current download (the bytes stay on disk). |
| Options | Refresh the list. |
| R2 | [Install](#install-while-downloading) the `.pkg` under the cursor while it downloads, or every `.pkg` in the folder under the cursor. |
| L2 | Choose a [mount](#mounts) of the server. |
| R1 | Show the queue. |
| R3 | Choose what to do [when the queue is finished](#when-the-queue-is-finished) (also in the queue). |

Queue (every item, in order, with its state: waiting, downloading, paused,
failed or done):

| Button | Action |
|---|---|
| Up / Down, Left / Right | Move the cursor / one page. |
| X | Pause the item, or resume a paused or failed one (it continues where it stopped). |
| Square | Cancel: take the item out of the queue (stops it if it is downloading; the bytes already on disk stay). |
| Triangle | Download this item next. |
| L2 / R2 | Move the item up / down. |
| Options | Clear the finished items. |
| O or L1 | Back to the file list. |

The app retries a failed download and resumes each time (see "Retries" below).
The unfinished queue is kept in `/data/p5f/queue.txt`, so paused and waiting
items are still there when you start the app again.
The log is in `/data/p5f/p5f.log`, with times in UTC. `log_level` in
`config.ini` says what goes in: `off`, `error`, `info` (the default) or
`debug`, which adds every request to the server and the address that answered
it. At 4 MB it becomes `p5f.log.old`. The token is never in it.

### Mounts

If the server shares several folders ("mounts") with your account, the name of
the open one is at the top right of the file list. L2 opens the menu to
choose another; the queue can hold items from all of them. P5F starts in the
one you chose last (kept in `/data/p5f/mount.txt`), else in the one that the
server's admin set for you, else in the server's default one. Options reads
the list of mounts again too.

### When the queue is finished

R3 (press the right stick) opens a menu with what to do once the queue is
finished: nothing, exit P5F, enter rest mode, turn off, restart, launch an
installed app or game, or launch an item of the queue.

- It counts down 30 seconds first, with a notification. O stops it; adding
  something to the queue puts it off until that is done too. The web page has
  the same menu and a button to stop it.
- It happens once. After that the menu is back at "Do nothing".
- A paused item is not finished, so it holds this back. A failed one does not.
- Only an install can be launched from the queue, not a download. If it fails
  or is taken out of the queue, nothing happens.
- Launching closes P5F. It does not close a game that is open: then nothing is
  launched. Turning off and restarting do not wait for a game.
- Turning off or restarting ends the jailbreak on most setups.
- If the PS5 refuses, the screen and a notification say so.

### Install while downloading

R2 on a `.pkg` installs it straight from the server: the PS5's own installer
reads the package from the app while the app downloads, checks and decrypts
it. The `.pkg` is never saved, so only the installed game takes space.

- R2 on a folder queues every `.pkg` in it and its subfolders. Updates and
  DLC let the other packages in the queue go first, so that their game is
  there before them.
- With `auto_install = 1` in `config.ini`, X on a `.pkg` does the same. X on
  other files, and Triangle on a folder, still download.
- Only whole packages work (PS4 and PS5 packages). Merge a split package (`_0.pkg`,
  `_1.pkg`, ...) first. Game folders and disk images cannot be installed
  this way; download them.
- The installer gets its data from the
  [background part](#in-the-background), so you can close the app or play.
- A dropped connection is retried while the installer waits, for up to an hour
  once the install has begun.
- An install cannot be paused. One that was interrupted (the PS5 was turned
  off or went to rest mode) goes on when the background part runs again, if the
  PS5 still has it. If nothing moves, resume the game in the PS5's own list of
  downloads. After 10 minutes without that it starts from the beginning.
- Every piece is checked before the installer gets it (SHA-1 of the encrypted
  piece, from the server's torrent).
- The server must be a version that sends piece hashes (any with download
  repair).

### In the background

P5F is two programs. The app is the screen. The background part
(`p5f-background.elf`) is a payload without a screen: it has the queue, the
downloads, the installs and the WireGuard tunnel. It goes on when you start a
game or close the app, and tells you with a notification when something is
done.

- You do not have to start it. The app has it inside, and starts it through
  the payload loader on port 9021 (elfldr), or else through the Homebrew
  Launcher. After an update or a change of `config.ini`, starting the app
  again replaces it, once a running install is done.
- **To continue the queue when the PS5 starts,** without opening the app, add
  `/data/p5f/p5f-background.elf` to your autoloader. The app puts that file
  there and keeps it up to date.
- If neither loader answers, the app does the work itself, and says so: keep
  it open then.
- Rest mode stops everything. A download goes on after waking up; an install
  goes on if the PS5 kept it, or else starts again.
- To stop the work, pause or cancel the items in the queue.
- The top of the P5F screen says if it works: "Backend running", "Backend not
  answering", or "No backend, keep P5F open".
- The app talks to it on 127.0.0.1, port 18790. It only answers programs that
  can read `/data/p5f/background.key`.

### From a browser

The background part has a web page: the queue with its progress and all its
buttons, and the files on the server (of every [mount](#mounts)) to download
or install. It works while
you play, from any phone or PC in the same network.

1. Open the address at the top of the P5F screen, for example
   `http://192.168.1.20:8790`.
2. Enter the code beside it. The browser stays logged in.

| Key in `config.ini` | |
|---|---|
| `web_password` | Your own password instead of the code. The screen does not show it. Changing it logs every browser out. |
| `web_port` | Another port. `0` turns the page off. |

- The page is plain HTTP: others in your network could read along. Do not
  forward the port to the internet.
- After 5 wrong codes nobody can log in for 30 seconds, then longer.
- To get a new code and log every browser out, delete `/data/p5f/web.login`
  and start the background part again (restart the PS5).

### HTTPS

- The app trusts the Mozilla CA list (118 roots, built in). A certificate from
  Let's Encrypt or another public CA works with no extra setup.
- For a private CA or a self-signed certificate, copy the CA (or the
  self-signed certificate) as PEM to the PS5 and set `ca = /data/p5f/ca.pem`.
  Then the app trusts only that file.
- The certificate must name the host in `url` (DNS name or IP address).
- The PS5 clock must be correct. A wrong date makes valid certificates fail.
- TLS 1.2 only. Nginx, Caddy, Traefik and Cloudflare accept TLS 1.2 by default.
- The CA list is part of p2f-lib (`scripts/gen_ca_bundle.py` there).

### Host names (DNS)

The app finds the server address in this order:

1. An IP address in `url` needs no lookup. An IPv6 address goes in brackets:
   `http://[2001:db8::1]:8000`.
2. If `dns` is set, the app asks only that DNS server.
3. Else the PS5 system resolver.
4. If that fails, the app asks the DNS servers in the PS5 network settings directly.

The system resolver finds only IPv4 addresses. A host that has only an IPv6
address is found by `dns` or step 4. IPv6 also needs a console network that
has it.

The result is kept for 5 minutes. If no step works, the error shows the reason
for each step (for example `NXDOMAIN` or `no answer`).
If the name exists only in your LAN or VPN, set `dns` to the DNS server that knows it.

### WireGuard

The app can reach the server through a WireGuard tunnel, for example a
server that is only on your home VPN. The PS5 cannot create a VPN
interface, so the tunnel runs inside the app (WireGuard over a userspace
TCP/IP stack) and only the app's own connections use it.

1. Make a peer for the PS5 on your WireGuard server and export its
   `wg-quick` config (the same file you would import on a phone).
2. Copy it to the PS5, for example `/data/p5f/wg.conf`, and add
   `wireguard = /data/p5f/wg.conf` to `config.ini`.
3. Set `url` to the server's address inside the VPN, for example
   `http://10.0.0.5:8000`.

```ini
[Interface]
PrivateKey = ...
Address    = 10.66.0.2/32
DNS        = 10.66.0.1           # optional: names in url are looked up here
MTU        = 1420                # optional

[Peer]
PublicKey           = ...
PresharedKey        = ...         # optional
Endpoint            = vpn.example.com:51820
AllowedIPs          = 10.66.0.0/24, 10.0.0.0/24
PersistentKeepalive = 25          # optional
```

- The screen header shows the tunnel: "WireGuard up: ... (last packet Ns
  ago)" or "WireGuard: connecting to ...".
- Only addresses in `AllowedIPs` go into the tunnel; others use the normal
  network. `AllowedIPs = 0.0.0.0/0` sends all IPv4 through it; a server
  with only an IPv6 address is reached outside the tunnel.
- With `DNS`, host names in `url` are looked up through the tunnel first,
  then the normal way.
- One `[Peer]`, IPv4 only (IPv6 entries are skipped). `ListenPort` is optional.
- If the handshake does not finish within 15 s the download fails with
  "no WireGuard handshake with ..." (wrong key, endpoint or port blocked).
- An error in the file stops the app at start with the reason; fix the
  file or remove the `wireguard` line.

### Notes

- A USB drive is at `/mnt/usb0`. FAT32 cannot keep files larger than 4 GB. Use exFAT.
- The font (Figtree) has Latin characters. Others, such as Japanese, show as `?`.
- If the screen cannot be opened, a notification shows the call that failed.

## Speed

A file is downloaded over 4 connections at the same time, because a single
one often does not fill a long or busy path (or the WireGuard tunnel). Set
`connections` in `config.ini` to 1 to 16 to change that; each needs 8 MiB of
memory while a file downloads. More does not help when the download already
fills your line. Installs while downloading always use 4.

## Retries

When a download fails with an error that can be retried (network drop,
timeout, server busy), the app waits 2, 4, 8 ... up to 30 seconds and resumes
where it stopped. Each failed try counts for `retry_expire` seconds (default
600, 10 minutes) and then expires, so the retry count goes back down over
time. The item is marked failed only when 8 tries fail within that time. A
long download with a failure now and then keeps going; a server that is down
gives up after a few minutes. The download panel shows `Retries N/8` and when
the next one expires. Set `retry_expire = 0` to never expire tries (8 tries
in total).

## Build

Needs `clang-18` and `lld-18` (or newer), `zip`, and the
[ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) (v0.50 or newer).

A program starts only on the firmwares its SDK knows, and quits without a
message on any other. SDK v0.50 ends at 14.22. For 14.23 to 14.42, install the
SDK's `master` branch over it (`make install DESTDIR=/path/to/ps5-payload-sdk`
in the SDK's source); the builds on GitHub do this.

```sh
git clone https://github.com/murilopereirame/p5f.git
cd p5f
export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk
make                                        # fetches the submodules, then builds P5F.zip and p5f-background.elf
make deploy PS5_HOST=192.168.1.50           # copy it to the PS5 over FTP (port 2121)
```

| Path | Contents |
|---|---|
| `src/` | No console code; `os.h` is what it needs from the system. The app: `app.c` (screens), `gfx.c` (drawing), `meta.c` (names and covers of packages on the server). The background part: `background.c`, and `web.c` for its web page (`assets/web/`). The queue and its work are in `engine.c`; the app reaches them through `backend.c`, over the messages of `ipc.h`. `launch.c` starts the background part. |
| `ps5/` | The PS5 side: video out and controllers (`os_ps5.c`), notifications (`system_ps5.c`), the package installer (`install_ps5.c`), power and launching (`power_ps5.c`), the screen's pixel order (`tile.c`), and the p2f-lib platform hooks (`platform_ps5.c`). |
| `wg/` | The WireGuard tunnel (the same code as in P2PS). |
| `p2f-lib/`, `third_party/` | The dependencies, as git submodules (`third_party/stb/` is a plain copy). `deps.mk` fetches them during the build. |
| `assets/` | The icon and the fonts. |
| `tests/` | Tests that run on Linux. |

### Dependencies

p2f-lib, lwIP and wireguard-lwip are git submodules, each pinned to
one commit. `make` fetches the ones that are missing, and the sources p2f-lib
needs itself (mbedTLS, cJSON). It does not touch a submodule that is already
there: after a `git pull` that moves one, run `git submodule update` (`make`
prints a note if you forget).

To move to a new p2f-lib version:

```sh
git -C p2f-lib fetch --tags && git -C p2f-lib checkout <tag or commit>
git add p2f-lib && git commit -m "Use p2f-lib <version>"
```

### Tests

`make test` builds the whole app for Linux and drives it with scripted button
presses against p2f-lib's mock server: first start, file and folder
downloads, streamed installs (with a stand-in for the console's installer),
names and covers, pause, restart and resume, a dropped connection, cancel, and no
server. It also tests the background part as a program of its own, with a stand-in
for the payload loader, the retry counter and the pixel order. Needs Node 20+.

`tests/wg/run.sh` tests the tunnel against
[wireguard-go](https://git.zx2c4.com/wireguard-go). Needs Go, Node 20+ and
`python3-cryptography`.

### CI and releases

- `build.yml` builds the zip on pull requests, on merges to `main` (also
  updates the [`latest` pre-release](../../releases/tag/latest)) and on
  published releases (attaches `p5f-ps5-<tag>.zip`).
- `test.yml` runs the tests.
- `bump-version.yml` ("Bump version", run by hand) raises `VERSION` in the
  `Makefile`, commits it to `main` and tags it `v<version>`.

To release: run "Bump version", then publish a release from the new tag.

## Licenses

- This code: MIT (same as P2PS and p2f-lib).
- `ps5/tile.c` is based on the PS5 port of SDL (zlib license, in the file).
- p2f-lib bundles mbedTLS (Apache-2.0), cJSON (MIT) and the Mozilla CA list
  (MPL-2.0). The font is Figtree (SIL Open Font License 1.1,
  `assets/fonts/OFL.txt`). `third_party/stb/` (stb_image, stb_truetype) is
  public domain. The tunnel uses lwIP and wireguard-lwip
  (BSD-3-Clause).
- The built `eboot.elf` also contains the startup code and libc of
  ps5-payload-sdk (GPL-3.0-or-later), so the binary as a whole is under the
  GPL-3.0-or-later. Its source is this repository plus the pinned
  dependencies.
