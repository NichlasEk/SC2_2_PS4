#!/usr/bin/env bash
set -euo pipefail
umask 077
# Use Ubuntu packages even if the caller has another Python or compiler active.
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
unset PYTHONHOME PYTHONPATH
cd "$(dirname "$0")"
bundle=$PWD
fail() { echo "$*" >&2; exit 1; }
source /etc/os-release
[[ $ID == ubuntu && $VERSION_ID == 24.04 && $(uname -m) == x86_64 &&
   $(uname -r) == *microsoft-standard-WSL2* ]] ||
    fail "Use Windows 11 x64 with Ubuntu-24.04 on WSL 2. Check wsl -l -v."
(( EUID != 0 )) || fail "Open Ubuntu and create a regular user first."
if [[ -n ${EP_DVD:-} ]]; then
    [[ -x ${EP_READER:-} ]] || fail "Enable WSL interoperability to read the selected Windows ISO."
    echo "Selected DVD: ${EP_DVD##*\\}"
fi
echo '[1/5] Checking installer files and storage'
sha256sum --check source.sha256
base="$HOME/.local/share/eutherport-sc2"
mkdir -p "$base"
cd "$base"
exec 9>.setup.lock
flock -n 9 || fail "Close the other EutherPort installer first."
id=$(sha256sum "$bundle/source.tar.gz" | cut -d' ' -f1)
project="$base/$id"
if [[ ! -d "$project" ]]; then
    (( $(df -Pk . | awk 'END {print $4}') >= 45*1024*1024 )) ||
        fail "Free at least 45 GiB in Ubuntu and check free space on the Windows drive."
    tmp=$(mktemp -d "$base/.extract-XXXXXXXX")
    tar -xzf "$bundle/source.tar.gz" --strip-components=1 -C "$tmp"
    mv -T "$tmp" "$project"
fi
echo "Build directory: $project"
echo '[2/5] Checking Ubuntu build packages'
packages=(build-essential git curl ca-certificates patch cmake ninja-build clang llvm lld
          python3-mako python3-yaml zlib1g-dev pkg-config)
if ! dpkg-query -W -f='${db:Status-Status}\n' "${packages[@]}" 2>/dev/null |
    awk '$0 != "installed" {bad=1} END {exit bad}'; then
    echo 'Enter your Ubuntu password when prompted. Typed characters are hidden.'
    sudo apt-get update
    sudo apt-get install -y --no-install-recommends "${packages[@]}"
fi
export SC2_JOBS=2
export EUTHERPORT_NO_BROWSER=1
# shellcheck source=eutherport/windows/toolchain.sh
source "$bundle/toolchain.sh"
echo '[5/5] Preparing the DVD reader and PS4 build tools'
echo 'Keep this window open. If Firefox does not open, copy the printed address into Windows Firefox.'
exec "$project/install.sh"
