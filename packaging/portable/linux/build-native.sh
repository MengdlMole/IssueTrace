#!/usr/bin/env bash
set -euo pipefail

script_dir="$(cd "$(dirname "$0")" && pwd)"
repo_dir="$(cd "$script_dir/../../.." && pwd)"
qt_prefix="${1:-/usr}"
version="${2:-$(sed -n 's/^project(IssueTrace VERSION \([^ ]*\).*/\1/p' "$repo_dir/CMakeLists.txt")}"
host_system="$(uname -s)"
if test "$host_system" != Linux; then
  printf '%s\n' \
    "This is a Linux native build script, but the current host is $host_system." \
    "Run it on Linux (physical machine, VM, or Linux CI). A macOS Qt prefix such as /usr cannot produce a Linux portable package." >&2
  exit 1
fi
machine="$(uname -m)"
case "$machine" in
  x86_64|amd64) architecture=x86_64 ;;
  arm64|aarch64) architecture=arm64 ;;
  *) printf 'Unsupported Linux architecture: %s\n' "$machine" >&2; exit 1 ;;
esac
build_dir="$repo_dir/build/linux-$architecture-release"
stage_name="IssueTrace-$version-linux-$architecture"
stage_dir="$repo_dir/build/desk/portable/$stage_name"
artifact_dir="$repo_dir/build/desk/artifacts"
artifact_suffix="${ISSUETRACE_ARTIFACT_SUFFIX:-}"
artifact="$artifact_dir/$stage_name$artifact_suffix.tar.gz"
cached_xlsxwriter="$repo_dir/build/core-debug/_deps/libxlsxwriter-src"

# CMake caches absolute source paths. If the repository was moved or renamed,
# discard only this generated build tree and configure it again at the current
# source location.
cache_file="$build_dir/CMakeCache.txt"
if test -f "$cache_file"; then
  cached_source="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$cache_file")"
  if test -n "$cached_source" && test "$cached_source" != "$repo_dir"; then
    printf 'Discarding stale Linux build cache (%s -> %s)\n' \
      "$cached_source" "$repo_dir"
    cmake -E rm -rf "$build_dir"
  fi
fi

configure_args=(-S "$repo_dir" -B "$build_dir" -G Ninja
  -DCMAKE_BUILD_TYPE=Release -DISSUETRACE_BUILD_DESKTOP=ON
  -DCMAKE_PREFIX_PATH="$qt_prefix")
xlsxwriter_source="$build_dir/_deps/libxlsxwriter-src"
if test -f "$cached_xlsxwriter/License.txt"; then
  configure_args+=("-DFETCHCONTENT_SOURCE_DIR_LIBXLSXWRITER=$cached_xlsxwriter")
  xlsxwriter_source="$cached_xlsxwriter"
fi
cmake "${configure_args[@]}"
cmake --build "$build_dir" --parallel
for test_workspace in \
    scroll-workspace status-workspace custom-reminder-workspace \
    description-image-workspace tracked-duration-workspace \
    metadata-save-workspace lifecycle-calendar-workspace \
    two-pane-navigation-workspace; do
  cmake -E rm -rf "$build_dir/$test_workspace"
done
ctest --test-dir "$build_dir" --output-on-failure
cmake -E rm -rf "$stage_dir"
cmake --install "$build_dir" --prefix "$stage_dir"
cmake -E rm -rf "$stage_dir/include" "$stage_dir/lib/cmake" \
  "$stage_dir/lib/pkgconfig"
for static_archive in "$stage_dir"/lib/*.a; do
  if test -f "$static_archive"; then
    cmake -E rm -f "$static_archive"
  fi
done
cmake -E copy "$repo_dir/README.md" "$stage_dir/README.md"
cmake -E copy_directory "$repo_dir/docs" "$stage_dir/docs"
cmake -E copy "$script_dir/README.md" "$stage_dir/PORTABLE_README.md"
cmake -E copy "$repo_dir/packaging/dependency-lock.linux.json" \
  "$stage_dir/dependency-lock.linux-$architecture.json"
cmake -E copy "$script_dir/IssueTrace" "$stage_dir/IssueTrace"
chmod 755 "$stage_dir/IssueTrace"
if test -x "$qt_prefix/bin/qtpaths6"; then
  qtpaths_command="$qt_prefix/bin/qtpaths6"
elif test -x "$qt_prefix/bin/qtpaths"; then
  qtpaths_command="$qt_prefix/bin/qtpaths"
elif command -v qtpaths6 >/dev/null; then
  qtpaths_command=qtpaths6
else
  qtpaths_command=qtpaths
fi
qt_version="$("$qtpaths_command" --query QT_VERSION)"
qt_plugins="$("$qtpaths_command" --query QT_INSTALL_PLUGINS)"
offscreen_plugin="$qt_plugins/platforms/libqoffscreen.so"
if test ! -f "$offscreen_plugin"; then
  printf 'Required Qt offscreen platform plugin was not found: %s\n' \
    "$offscreen_plugin" >&2
  exit 1
fi
cmake -E make_directory "$stage_dir/plugins/platforms"
cmake -E copy "$offscreen_plugin" "$stage_dir/plugins/platforms/libqoffscreen.so"
sqlite_version="$(sqlite3 --version 2>/dev/null | awk '{print $1}' || printf 'system')"
zlib_version="$(pkg-config --modversion zlib 2>/dev/null || printf 'system')"
cmake -E make_directory "$stage_dir/licenses/Qt"
qt_licenses=""
for candidate in "$qt_prefix/LICENSES" "$qt_prefix/licenses" \
    "$qt_prefix/share/qt6/LICENSES" "$qt_prefix/share/qt/LICENSES"; do
  if test -d "$candidate"; then
    qt_licenses="$candidate"
    break
  fi
done
if test -n "$qt_licenses"; then
  cmake -E copy_directory "$qt_licenses" "$stage_dir/licenses/Qt"
else
  printf 'Qt did not provide a separate LICENSES directory; using the root GPL license and THIRD_PARTY_NOTICES.md.\n' >&2
fi
cmake -E copy "$xlsxwriter_source/License.txt" \
  "$stage_dir/licenses/libxlsxwriter-License.txt"
cmake -E make_directory "$artifact_dir"
cmake -DOUTPUT="$stage_dir/IssueTrace-$version.cdx.json" -DVERSION="$version" \
  -DPLATFORM=linux -DARCHITECTURE="$architecture" -DQT_VERSION="$qt_version" \
  -DSQLITE_VERSION="$sqlite_version-system" -DZLIB_VERSION="$zlib_version-system" \
  -DTOOLCHAIN=GCC -P "$repo_dir/packaging/generate-sbom.cmake"
cmake -DPACKAGE_ROOT="$stage_dir" -DVERSION="$version" -DPLATFORM=linux \
  -DARCHITECTURE="$architecture" \
  -P "$repo_dir/packaging/generate-release-manifest.cmake"
cmake -E chdir "$(dirname "$stage_dir")" cmake -E tar czf "$artifact" \
  -- "$stage_name"
cmake -DARTIFACT="$artifact" \
  -P "$repo_dir/packaging/generate-archive-checksum.cmake"
cmake -DTEST_ROOT="$repo_dir/build/desk/portable-smoke/linux-$architecture" \
  -DARCHIVE="$artifact" -DPACKAGE_NAME="$stage_name" -DVERSION="$version" \
  -DEXECUTABLE_RELATIVE=bin/IssueTrace \
  -DUPDATER_RELATIVE=bin/IssueTraceUpdater \
  -P "$repo_dir/tests/portable_package_smoke.cmake"
