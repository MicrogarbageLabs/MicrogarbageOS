#!/usr/bin/env bash
# get-hxuui.sh [DIR] -- hxuui's pinned release (github.com/MicrogarbageLabs/hxuui),
# as source, into DIR (default: deps, beside this script): DIR/hxuui/, checked
# against the release's hxuui-sha256.txt. The programs with a graphical
# interface compile it in, with guest/hxuu_guest.c to draw it.
#
# HXUUI_VERSION picks the release (default below).
set -euo pipefail

ver=${HXUUI_VERSION:-v0.1.0}
dir=${1:-$(dirname "$0")/deps}
url=https://github.com/MicrogarbageLabs/hxuui/releases/download/$ver

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
curl -sSfL --retry 3 -o "$tmp/sha256.txt" "$url/hxuui-sha256.txt"
curl -sSfL --retry 3 -o "$tmp/hxuui.tar.gz" "$url/hxuui.tar.gz"
(cd "$tmp" && grep ' hxuui.tar.gz$' sha256.txt | sha256sum -c --quiet -)
mkdir -p "$dir"
rm -rf "$dir/hxuui"
tar xzf "$tmp/hxuui.tar.gz" -C "$dir"
echo "hxuui $ver in $dir"
