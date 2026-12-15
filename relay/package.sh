#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

source_dir="$(cd "$(dirname "$0")" && pwd)"
build_dir="$(cd "${1:?Pass the configured Relay build directory}" && pwd)"
version="$(sed -nE 's/^project\(IssueTraceRelay VERSION ([0-9]+\.[0-9]+\.[0-9]+) LANGUAGES .*/\1/p' "$source_dir/CMakeLists.txt")"
test -n "$version"
case "$(uname -s)" in
  Linux) platform=linux; extension=tar.gz; executable=issuetrace-relay ;;
  Darwin) platform=macos; extension=tar.gz; executable=issuetrace-relay ;;
  MSYS_NT*|MINGW*_NT*|UCRT*_NT*)
    platform=windows; extension=zip; executable=issuetrace-relay.exe ;;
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
binary="$stage/$name/bin/$executable"
case "$platform" in
  macos)
    # The clean deployment machine needs only macOS system libraries.
    otool -L "$binary" | awk '
      NR > 1 && $1 !~ /^\/(usr\/lib|System\/Library)\// {
        print "Unexpected macOS library: " $1 > "/dev/stderr"; bad=1
      }
      END { exit bad }'
    ;;
  windows)
    # A native test in the MinGW environment could hide an accidental DLL dependency.
    objdump -p "$binary" | awk '
      /DLL Name:/ && tolower($NF) ~ /^(lib|msys|cygwin)/ {
        print "Unexpected Windows toolchain DLL: " $NF > "/dev/stderr"; bad=1
      }
      END { exit bad }'
    ;;
esac
archive="$stage/$name.$extension"
if [[ "$extension" == zip ]]; then
  cmake -E chdir "$stage" cmake -E tar cf "$archive" --format=zip -- "$name"
else
  cmake -E chdir "$stage" cmake -E tar czf "$archive" -- "$name"
fi

cmake -E make_directory "$stage/extracted"
cmake -E chdir "$stage/extracted" cmake -E tar xf "$archive"
unpacked="$stage/extracted/$name"
cmake "-DROOT=$unpacked" -DPRODUCT=Relay -P "$source_dir/../packaging/check-product.cmake"
python3 "$source_dir/tests/http_smoke.py" "$unpacked/bin/$executable" "$unpacked"
cmake -E copy "$archive" "$artifacts/"
cmake -DARTIFACT="$artifacts/$name.$extension" -P "$source_dir/../packaging/generate-archive-checksum.cmake"
