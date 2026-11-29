#!/usr/bin/env bash
set -euo pipefail

script_dir="$(cd "$(dirname "$0")" && pwd)"
repo_dir="$(cd "$script_dir/../../.." && pwd)"
target_architecture="${1:-x86_64}"
version="${2:-$(sed -n 's/^project(IssueTrace VERSION \([^ ]*\).*/\1/p' "$repo_dir/CMakeLists.txt")}"
qt_version="${ISSUETRACE_QT_VERSION:-6.11.1}"

if test "$(uname -s)" != Darwin; then
  printf 'This macOS cross-build entry point must run on macOS.\n' >&2
  exit 1
fi

case "$target_architecture" in
  x86_64)
    container_platform=linux/amd64
    qt_host=linux
    qt_arch=linux_gcc_64
    qt_dir=gcc_64
    qt_prefix="/opt/Qt/$qt_version/gcc_64"
    ;;
  arm64|aarch64)
    target_architecture=arm64
    container_platform=linux/arm64
    qt_host=linux_arm64
    qt_arch=linux_gcc_arm64
    qt_dir=gcc_arm64
    qt_prefix="/opt/Qt/$qt_version/gcc_arm64"
    ;;
  *)
    printf 'Unsupported Linux target architecture: %s (use x86_64 or arm64)\n' \
      "$target_architecture" >&2
    exit 1
    ;;
esac

container_engine=""
if test -n "${ISSUETRACE_CONTAINER_ENGINE:-}"; then
  container_engine="$ISSUETRACE_CONTAINER_ENGINE"
  if ! command -v "$container_engine" >/dev/null 2>&1; then
    printf 'Requested container engine was not found: %s\n' \
      "$container_engine" >&2
    exit 1
  fi
elif command -v podman >/dev/null 2>&1 && podman info >/dev/null 2>&1; then
  container_engine=podman
elif command -v docker >/dev/null 2>&1 && docker info >/dev/null 2>&1; then
  container_engine=docker
fi

if test -z "$container_engine"; then
  printf '%s\n' \
    'No running supported container engine was found.' \
    'Install and start the open-source Podman machine, or install Docker CLI with Colima.' \
    'Examples: brew install podman && podman machine init && podman machine start' \
    '          brew install docker colima && colima start' >&2
  exit 1
fi

if ! "$container_engine" info >/dev/null 2>&1; then
  printf '%s is installed but its Linux VM is not running.\n' \
    "$container_engine" >&2
  exit 1
fi

image="issuetrace-linux-build:qt-$qt_version-$target_architecture"
"$container_engine" build \
  --platform "$container_platform" \
  --build-arg "QT_VERSION=$qt_version" \
  --build-arg "QT_HOST=$qt_host" \
  --build-arg "QT_ARCH=$qt_arch" \
  --build-arg "QT_DIR=$qt_dir" \
  --file "$script_dir/Containerfile.cross" \
  --tag "$image" \
  "$script_dir"

"$container_engine" run --rm \
  --platform "$container_platform" \
  --user "$(id -u):$(id -g)" \
  --env HOME=/tmp \
  --env "CMAKE_BUILD_PARALLEL_LEVEL=${ISSUETRACE_BUILD_JOBS:-2}" \
  --env ISSUETRACE_ARTIFACT_SUFFIX=-dev \
  --volume "$repo_dir:/workspace" \
  --workdir /workspace \
  "$image" \
  ./packaging/portable/linux/build-native.sh "$qt_prefix" "$version"

printf 'Linux cross-build artifact: %s\n' \
  "$repo_dir/build/desk/artifacts/IssueTrace-$version-linux-$target_architecture-dev.tar.gz"
