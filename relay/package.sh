#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

source_dir="$(cd "$(dirname "$0")" && pwd)"
build_dir="$(cd "${1:?Pass the configured Relay build directory}" && pwd)"
version="$(sed -nE 's/^project\(IssueTraceRelay VERSION ([0-9]+\.[0-9]+\.[0-9]+) LANGUAGES .*/\1/p' "$source_dir/CMakeLists.txt")"
test -n "$version"
case "$(uname -s)" in
  Linux) platform=linux ;;
  Darwin) platform=macos ;;
  *) echo "Unsupported Relay packaging host" >&2; exit 1 ;;
esac
case "$(uname -m)" in
  x86_64|amd64) architecture=x86_64 ;;
  arm64|aarch64) architecture=arm64 ;;
  *) echo "Unsupported Relay architecture" >&2; exit 1 ;;
esac

name="IssueTrace-Relay-$version-$platform-$architecture"
stage="$(mktemp -d "$build_dir/package.XXXXXX")"
trap 'cmake -E rm -rf "$stage"' EXIT
artifacts="$build_dir/artifacts"
cmake -E make_directory "$artifacts"
cmake --install "$build_dir" --prefix "$stage/$name"
archive="$stage/$name.tar.gz"
cmake -E chdir "$stage" cmake -E tar czf "$archive" -- "$name"

cmake -E make_directory "$stage/extracted"
cmake -E chdir "$stage/extracted" cmake -E tar xf "$archive"
unpacked="$stage/extracted/$name"
python3 "$source_dir/tests/http_smoke.py" "$unpacked/bin/issuetrace-relay" "$unpacked"
cmake -E copy "$archive" "$artifacts/"
cmake -DARTIFACT="$artifacts/$name.tar.gz" -P "$source_dir/../packaging/generate-archive-checksum.cmake"
