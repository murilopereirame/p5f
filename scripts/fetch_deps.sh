#!/usr/bin/env bash
# Get the build inputs:
#   p2f-lib   the download client, at the commit in p2f-lib.ref, in p2f-lib/,
#             plus its own third-party sources (mbedTLS, cJSON).
#   font8x8   the 8x8 font (public domain), pinned commit, in third_party/.
#   lwip      lwIP 2.2.1 (BSD), the TCP/IP stack inside the WireGuard tunnel.
#   wireguard-lwip  WireGuard for lwIP (BSD), pinned commit. Its sample
#             wireguard-platform.h is removed: wg/wireguard-platform.h
#             (more AllowedIPs) is used instead.
#
# p2f-lib is not a git submodule (as it is in P2PS): this repository uses
# SHA-256 object ids and p2f-lib uses SHA-1, and git cannot mix the two.
#
# P2F_LIB_REF=<branch, tag or commit> scripts/fetch_deps.sh tries another
# p2f-lib. Local changes in p2f-lib/ are never overwritten.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p third_party

fetch() { # dir url ref
  if [ -d "third_party/$1" ]; then echo "have $1"; return; fi
  git clone -q "$2" "third_party/$1"
  git -C "third_party/$1" checkout -q "$3"
  echo "got $1 @ $3"
}

fetch font8x8 https://github.com/dhepper/font8x8.git 8e279d2d864e79128e96188a6b9526cfa3fbfef9
fetch lwip https://github.com/lwip-tcpip/lwip.git STABLE-2_2_1_RELEASE
fetch wireguard-lwip https://github.com/smartalock/wireguard-lwip.git cfba91666590e86bd67842c71cedf9a423be823a
rm -f third_party/wireguard-lwip/src/wireguard-platform.h

ref=${P2F_LIB_REF:-$(tr -d '[:space:]' < p2f-lib.ref)}
[ -d p2f-lib/.git ] || git clone -q --no-checkout https://github.com/murilopereirame/p2f-lib.git p2f-lib
git -C p2f-lib fetch -q origin "$ref"
git -C p2f-lib checkout -q --detach FETCH_HEAD
p2f-lib/scripts/fetch_deps.sh
echo "p2f-lib $(tr -d '[:space:]' < p2f-lib/VERSION) @ $(git -C p2f-lib rev-parse --short HEAD)"
