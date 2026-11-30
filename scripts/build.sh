#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

TARGET="${1:-}"
if [[ -z "${TARGET}" || "${TARGET}" == --* ]]; then
    case "$(uname -s)" in
        Linux*)   TARGET="linux" ;;
        Darwin*)  TARGET="mac" ;;
        MINGW*|MSYS*|CYGWIN*) TARGET="windows" ;;
        *)        TARGET="linux" ;;
    esac
else
    shift
fi

BUILD_TYPE="${CMAKE_BUILD_TYPE:-Release}"
RUN_TESTS=1
EXTRA_CMAKE_ARGS=()

while [[ $# -gt 0 ]]; do
    case "$1" in
        --debug)
            BUILD_TYPE="Debug"
            shift
            ;;
        --release)
            BUILD_TYPE="Release"
            shift
            ;;
        --no-tests)
            RUN_TESTS=0
            shift
            ;;
        --core-only)
            EXTRA_CMAKE_ARGS+=("-DNESPOLE_CORE_ONLY=ON")
            shift
            ;;
        *)
            EXTRA_CMAKE_ARGS+=("$1")
            shift
            ;;
    esac
done

BUILD_DIR="${ROOT_DIR}/build/${TARGET}"
GENERATOR_ARGS=(-G Ninja)

case "${TARGET}" in
    linux)
        ;;
    windows)
        if [[ "$(uname -s)" == Linux* ]] && [[ -f "${ROOT_DIR}/cmake/toolchains/mingw-w64-x86_64.cmake" ]]; then
            EXTRA_CMAKE_ARGS+=("-DCMAKE_TOOLCHAIN_FILE=${ROOT_DIR}/cmake/toolchains/mingw-w64-x86_64.cmake")
        elif [[ "$(uname -s)" != MINGW* && "$(uname -s)" != MSYS* && "$(uname -s)" != CYGWIN* ]]; then
            GENERATOR_ARGS=(-A x64)
        fi
        ;;
    mac|wasm)
        echo "Target '${TARGET}' build directory prepared at ${BUILD_DIR} (currently only linux and windows are officially supported)." >&2
        ;;
    *)
        echo "Unknown build target: ${TARGET} (expected: linux | windows | mac | wasm)" >&2
        exit 2
        ;;
esac

cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" "${GENERATOR_ARGS[@]}" \
    "-DCMAKE_BUILD_TYPE=${BUILD_TYPE}" "${EXTRA_CMAKE_ARGS[@]}"
cmake --build "${BUILD_DIR}" --config "${BUILD_TYPE}" --parallel

if [[ "${RUN_TESTS}" -eq 1 && "${TARGET}" == "linux" ]]; then
    ctest --test-dir "${BUILD_DIR}" -C "${BUILD_TYPE}" --output-on-failure --parallel
fi
