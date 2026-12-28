#!/usr/bin/env bash
# Builds OpenTM.app with its own Qt and wraps it in a .dmg.
# Has to run under the bash 3.2 that macOS ships.
set -euo pipefail

cd "$(dirname "$0")/.."
ROOT="$PWD"

BUILD_ROOT="${OPENTM_BUILD_ROOT:-$ROOT/build}"
DIST="${OPENTM_DIST_DIR:-$ROOT/dist}"

VERSION=""
ARCHS="$(uname -m)"
# Without --min-macos, claim only the macOS this is built on: a local Qt, such
# as Homebrew's, is not built for anything older.
MIN_MACOS="${MACOSX_DEPLOYMENT_TARGET:-$(sw_vers -productVersion | cut -d. -f1,2)}"
RUN_TESTS=0
JOBS="$(sysctl -n hw.logicalcpu)"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --universal)  ARCHS="arm64;x86_64"; shift ;;
        --min-macos)  MIN_MACOS="$2";  shift 2 ;;
        --test)       RUN_TESTS=1;     shift ;;
        --version)    VERSION="$2";    shift 2 ;;
        --jobs)       JOBS="$2";       shift 2 ;;
        --build-root) BUILD_ROOT="$2"; shift 2 ;;
        --dist)       DIST="$2";       shift 2 ;;
        *) echo "deploy-macos.sh: unknown argument: $1" >&2; exit 2 ;;
    esac
done

case "$ARCHS" in
    *\;*) ARCH_LABEL="universal" ;;
    *)    ARCH_LABEL="$ARCHS" ;;
esac

if [[ -z "$VERSION" ]]; then
    if git describe --tags --exact-match >/dev/null 2>&1; then
        VERSION="$(git describe --tags --exact-match | sed 's/^v//')"
    else
        VERSION="$(sed -nE 's/^[[:space:]]*VERSION[[:space:]]+([0-9][^[:space:]]*).*/\1/p' CMakeLists.txt | head -1)"
        if git rev-parse --short HEAD >/dev/null 2>&1; then
            VERSION="${VERSION}+$(git rev-parse --short HEAD)"
        fi
    fi
fi

MACDEPLOYQT="${MACDEPLOYQT:-$(command -v macdeployqt || true)}"
if [[ -z "$MACDEPLOYQT" ]]; then
    echo "[deploy] ERROR: macdeployqt not found. Put Qt's bin/ on PATH or set MACDEPLOYQT." >&2
    exit 1
fi

BUILD_DIR="$BUILD_ROOT/release-bundle-macos"
STAGE="$BUILD_ROOT/macos-stage"
APP="$STAGE/OpenTM.app"

echo "[deploy] version ${VERSION}, arch ${ARCH_LABEL}, jobs ${JOBS}"

TESTS=OFF
[[ "$RUN_TESTS" == "1" ]] && TESTS=ON

echo "[deploy] configuring"
cmake -S "$ROOT" -B "$BUILD_DIR" -G Ninja \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_OSX_ARCHITECTURES="$ARCHS" \
      -DCMAKE_OSX_DEPLOYMENT_TARGET="$MIN_MACOS" \
      -DOPENTM_BUILD_TESTS="$TESTS"

echo "[deploy] building"
cmake --build "$BUILD_DIR" --parallel "$JOBS"

if [[ "$RUN_TESTS" == "1" ]]; then
    echo "[deploy] testing"
    ctest --test-dir "$BUILD_DIR" --output-on-failure --parallel "$JOBS"
fi

echo "[deploy] staging OpenTM.app"
rm -rf "$STAGE"
cmake --install "$BUILD_DIR" --prefix "$STAGE" --strip
mv "$STAGE/opentm_app.app" "$APP"

echo "[deploy] bundling Qt"
EXTRA=()
for b in "$APP"/Contents/MacOS/*; do
    [[ "$(basename "$b")" == "opentm_app" ]] || EXTRA+=("-executable=$b")
done
"$MACDEPLOYQT" "$APP" -verbose=1 "${EXTRA[@]}"

echo "[deploy] checking the bundle is self-contained"
for b in "$APP"/Contents/MacOS/*; do
    for a in ${ARCHS//;/ }; do
        lipo "$b" -verify_arch "$a" || {
            echo "[deploy] ERROR: $(basename "$b") has no $a slice" >&2; exit 1; }
    done
done
[[ -f "$APP/Contents/PlugIns/platforms/libqcocoa.dylib" ]] || {
    echo "[deploy] ERROR: the cocoa platform plugin was not bundled" >&2; exit 1; }

# Prints what a Mach-O file loads ($1 = LOAD) or searches ($1 = RPATH) at an
# absolute path that is not part of macOS.
outside_refs() {
    otool -l "$2" | awk -v want="$1" '
        $1 == "cmd" { cmd = $2 }
        want == "LOAD"  && $1 == "name" && cmd ~ /^LC_(LOAD|REEXPORT)/ { print $2 }
        want == "RPATH" && $1 == "path" && cmd == "LC_RPATH"           { print $2 }
    ' | grep -E '^/' | grep -vE '^/(usr/lib|System)/' | sort -u || true
}

# macdeployqt leaves search paths into the build machine's Qt, and can exit 0
# with a library still loaded from there. Either only goes wrong on another Mac.
BAD=0
while IFS= read -r -d '' f; do
    file -b "$f" | grep -q 'Mach-O' || continue
    while IFS= read -r p; do
        [[ -n "$p" ]] || continue
        # Quiet unless it fails: it warns about every signature it invalidates,
        # and the bundle is signed again below.
        if ! out="$(install_name_tool -delete_rpath "$p" "$f" 2>&1)"; then
            echo "[deploy] ERROR: could not remove rpath $p from ${f#"$APP"/}:" >&2
            echo "$out" >&2
            exit 1
        fi
    done <<< "$(outside_refs RPATH "$f")"

    refs="$(outside_refs LOAD "$f")"
    if [[ -n "$refs" ]]; then
        echo "[deploy] ERROR: ${f#"$APP"/} loads from outside the bundle:" >&2
        echo "$refs" >&2
        BAD=1
    fi
done < <(find "$APP" -type f -print0)
[[ "$BAD" == "0" ]] || exit 1

# Ad-hoc: Apple silicon refuses unsigned code. It is not a Developer ID, so
# Gatekeeper still asks on first launch.
echo "[deploy] signing (ad-hoc)"
codesign --force --deep --sign - "$APP"
codesign --verify --deep --strict "$APP"

echo "[deploy] writing dmg"
mkdir -p "$DIST"
DMG="$DIST/OpenTM-${VERSION}-macos-${ARCH_LABEL}.dmg"
ln -s /Applications "$STAGE/Applications"
hdiutil create -volname OpenTM -srcfolder "$STAGE" -format UDZO -ov -quiet "$DMG"

echo "[deploy] done:"
ls -lh "$DMG"
