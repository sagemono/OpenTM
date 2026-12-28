#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")"

if command -v nproc >/dev/null 2>&1; then
    JOBS="$(nproc)"
elif [[ "$(uname -s)" == "Darwin" ]]; then
    JOBS="$(sysctl -n hw.logicalcpu)"
else
    JOBS=8
fi
echo "[build.sh] parallel jobs: ${JOBS}"

OS="linux"
[[ "$(uname -s)" == "Darwin" ]] && OS="macos"

PRESET="${OS}-debug"
RUN_AFTER=0
DO_CLEAN=0

for arg in "$@"; do
    # tr, not ${arg,,}: macOS ships bash 3.2
    case "$(printf '%s' "${arg}" | tr '[:upper:]' '[:lower:]')" in
        release) PRESET="${OS}-release" ;;
        debug)   PRESET="${OS}-debug" ;;
        vcpkg)   PRESET="linux-debug-vcpkg" ;;
        run)     RUN_AFTER=1 ;;
        clean)   DO_CLEAN=1 ;;
        *)       echo "[build.sh] unknown arg: ${arg}"; exit 2 ;;
    esac
done

if [[ "${PRESET}" == "linux-debug-vcpkg" && "${OS}" != "linux" ]]; then
    echo "[build.sh] ERROR: the vcpkg preset is Linux only. Run without 'vcpkg' to use Homebrew's Qt."
    exit 1
fi

if [[ "${PRESET}" == "linux-debug-vcpkg" && -z "${VCPKG_ROOT:-}" ]]; then
    echo "[build.sh] ERROR: vcpkg preset selected but VCPKG_ROOT is not set."
    exit 1
fi
 
if [[ "${DO_CLEAN}" == "1" && -d build ]]; then
    echo "[build.sh] removing build/"
    rm -rf build
fi

echo "[build.sh] cmake --preset ${PRESET}"
cmake --preset "${PRESET}"

echo "[build.sh] cmake --build --preset ${PRESET} --parallel ${JOBS}"
cmake --build --preset "${PRESET}" --parallel "${JOBS}"

echo "[build.sh] ctest --preset ${PRESET} --parallel ${JOBS}"
ctest --preset "${PRESET}" --parallel "${JOBS}" || true

if [[ "${RUN_AFTER}" == "1" ]]; then
    EXE="build/${PRESET}/bin/opentm_app"
    [[ "${OS}" == "macos" ]] && EXE="build/${PRESET}/bin/opentm_app.app/Contents/MacOS/opentm_app"
    if [[ -x "${EXE}" ]]; then
        echo "[build.sh] launching ${EXE}"
        "${EXE}" &
    else
        echo "[build.sh] WARNING: ${EXE} not found"
        exit 3
    fi
fi
