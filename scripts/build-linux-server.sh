#!/usr/bin/env bash
# On Ubuntu 26.04, run with bash scripts/build-linux-server.sh [output-directory] [cmake-options...].
# Optional first step: sudo bash scripts/build-linux-server.sh --install-deps
set -euo pipefail

if [[ ${1:-} == --install-deps ]]; then
    apt-get update
    apt-get install -y --no-install-recommends build-essential ninja-build cmake pkgconf \
        git ca-certificates python3 qt6-base-dev qt6-l10n-tools libboost-dev libssl-dev \
        libprotobuf-dev protobuf-compiler libprotoc-dev libcap-dev nlohmann-json3-dev \
        libavahi-compat-libdnssd-dev libzeroc-ice-dev libspdlog-dev libpq-dev \
        libmysqlclient-dev libsqlite3-dev
    exit
fi

. /etc/os-release
src=$(cd "$(dirname "$0")/.." && pwd)
out=$(realpath -m "${1:-$src/dist}")
build=${BUILD_DIR:-"$src/build-linux-server-$ID$VERSION_ID-$(uname -m)"}
revision=${SOURCE_REVISION:-$(git -C "$src" rev-parse HEAD)}
jobs=${JOBS:-6}
if [[ ! -f "$src/3rdparty/cmake-compiler-flags/CompilerFlags.cmake" || ! -f "$src/3rdparty/tracy/CMakeLists.txt" ]]; then
    git -C "$src" submodule update --init 3rdparty/cmake-compiler-flags 3rdparty/tracy
fi

cmake -S "$src" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PROJECT_TOP_LEVEL_INCLUDES="$src/cmake/mumble_dependency_provider.cmake" \
    -Dclient=OFF -Dserver=ON -Dplugins=OFF -Doverlay=OFF -Dlto=OFF \
    -Dtests=ON -Donline-tests=OFF -Ddatabase-sqlite-tests=ON \
    -Ddatabase-mysql-tests=OFF -Ddatabase-postgresql-tests=OFF \
    -DBoost_NO_BOOST_CMAKE=ON -DSOCI_SHARED=OFF -DSOCI_LTO=OFF -Dwarnings-as-errors=OFF \
    -DMUMBLE_DEP_CLI11_SKIP_FIND_PACKAGE=ON -DMUMBLE_DEP_SOCI_SKIP_FIND_PACKAGE=ON "${@:2}"
cmake --build "$build" --parallel "$jobs"
ctest --test-dir "$build" --output-on-failure --no-tests=error

source_dir() {
    sed -n "s/^$1_SOURCE_DIR:STATIC=//p" "$build/CMakeCache.txt"
}
version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build/CMakeCache.txt")
test -n "$version"
name="Mumble_Hoshi_Server_${version}_${ID}${VERSION_ID}_$(uname -m)_${revision:0:8}"
mkdir -p "$out"
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
pkg="$stage/$name"
mkdir "$pkg"
install -m755 "$build/mumble-server" "$pkg/"
strip --strip-unneeded "$pkg/mumble-server"
# Test without the old service's compatibility library overrides.
unset LD_LIBRARY_PATH LD_PRELOAD
LC_ALL=C ldd "$pkg/mumble-server" > "$stage/ldd.txt"
if grep -E 'not found|/opt/mumble-compat/' "$stage/ldd.txt"; then
    echo "Unresolved or non-native runtime dependencies" >&2
    exit 1
fi
LC_ALL=C readelf -d "$pkg/mumble-server" | awk -F '[][]' '/\(NEEDED\)/ {print $2}' | sort > "$pkg/runtime-libraries.txt"
if [[ "$ID:$VERSION_ID" == ubuntu:26.04 ]] &&
    grep -Fx -e libfmt.so.9 -e libspdlog.so.1.12 -e libmysqlclient.so.21 "$pkg/runtime-libraries.txt"; then
    echo "Unexpected Ubuntu 24.04 library dependency" >&2
    exit 1
fi
"$pkg/mumble-server" --version
install -m644 "$build/mumble-server.ini" "$pkg/mumble-server.ini.example"
install -m644 "$src/LICENSE" "$pkg/"
mkdir "$pkg/licenses"
install -m644 "$(source_dir CLI11)/LICENSE" "$pkg/licenses/CLI11.txt"
install -m644 "$(source_dir SOCI)/LICENSE_1_0.txt" "$pkg/licenses/SOCI.txt"
install -m644 "$src/3rdparty/tracy/LICENSE" "$pkg/licenses/Tracy.txt"
install -m644 "$src/scripts/linux-server-README.md" "$pkg/README.md"
if [[ -f "$build/MumbleServer.ice" ]]; then
    install -m644 "$build/MumbleServer.ice" "$pkg/"
fi
printf 'Mumble %s\nRevision %s\n%s %s\n' "$version" "$revision" "$PRETTY_NAME" "$(uname -m)" > "$pkg/BUILD.txt"

# Resolve the binary's direct dependencies using the distribution's package metadata.
mkdir "$stage/debian"
printf 'Source: mumble-server\nSection: sound\nPriority: optional\n' > "$stage/debian/control"
(
    cd "$stage"
    dpkg-shlibdeps -O "$pkg/mumble-server" > dependencies
    sed -E 's/^shlibs:Depends=//; s/ \([^)]*\)//g; s/, /\n/g' dependencies > "$pkg/runtime-packages.txt"
    test -s "$pkg/runtime-packages.txt"
    if grep -Ev '^[a-z0-9][a-z0-9+.-]+$' "$pkg/runtime-packages.txt"; then
        echo "Unexpected dependency format" >&2
        exit 1
    fi
)
tar -C "$stage" --owner=0 --group=0 -czf "$out/$name.tar.gz" "$name"
(cd "$out" && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")
echo "$out/$name.tar.gz"
