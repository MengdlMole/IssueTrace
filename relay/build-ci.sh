#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

version=$(sed -nE 's/^project\(IssueTraceRelay VERSION ([0-9]+\.[0-9]+\.[0-9]+) LANGUAGES .*/\1/p' relay/CMakeLists.txt)
test -n "$version"
if [[ "${GITHUB_REF_TYPE:-}" == tag ]]; then
  test "$GITHUB_REF_NAME" = "relay-v$version"
fi
cmake_args=(-S relay -B build/relay -G Ninja -DCMAKE_BUILD_TYPE=Release)
if [[ "$(uname -s)" == Darwin ]]; then
  cmake_args+=(-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0)
fi
cmake "${cmake_args[@]}"
cmake --build build/relay --parallel 2
ctest --test-dir build/relay --output-on-failure
bash relay/package.sh build/relay

if [[ "$(uname -s)-$(uname -m)" == Linux-x86_64 ]]; then
  archive="build/relay/artifacts/IssueTrace-Relay-$version-source.tar.gz"
  git archive --format=tar.gz --prefix="IssueTrace-Relay-$version-source/" \
    -o "$archive" HEAD relay LICENSE docs/user-manual.md packaging/generate-archive-checksum.cmake packaging/check-product.cmake
  cmake -DARTIFACT="$archive" -P packaging/generate-archive-checksum.cmake
fi
