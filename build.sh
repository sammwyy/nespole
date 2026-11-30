#!/usr/bin/env bash
set -euo pipefail

fail() { printf '%s\n' "$*" >&2; exit 1; }

root_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"

detect_target() {
    case "$(uname -s)" in
        Linux*)               printf 'linux' ;;
        Darwin*)              printf 'mac' ;;
        MINGW*|MSYS*|CYGWIN*) printf 'windows' ;;
        *)                    printf 'linux' ;;
    esac
}

target=
if [[ $# -gt 0 && "$1" != -* ]]; then
    case "$1" in
        linux|windows|mac|wasm) target=$1; shift ;;
    esac
fi
[[ -n "$target" ]] || target=$(detect_target)

build_type="${CMAKE_BUILD_TYPE:-Release}"
clean=0
force_config=0
run_tests=0
core_only=OFF
extra_args=()

while [[ $# -gt 0 ]]; do
    case "$1" in
        --debug)        build_type=Debug; shift ;;
        --release)      build_type=Release; shift ;;
        --clean)        clean=1; shift ;;
        --reconfigure)  force_config=1; shift ;;
        --test|--tests) run_tests=1; shift ;;
        --no-tests)     run_tests=0; shift ;;
        --core-only)    core_only=ON; shift ;;
        -h|--help)
            printf 'Usage: %s [linux|windows] [--debug|--release] [--clean] [--test] [--core-only] [CMAKE_ARGS...]\n' "$0"
            exit 0
            ;;
        *)
            extra_args+=("$1")
            force_config=1
            shift
            ;;
    esac
done

command -v cmake >/dev/null 2>&1 || fail "cmake not found in PATH."

build_dir="${root_dir}/build/${target}"
[[ "$clean" -eq 0 ]] || rm -rf -- "${build_dir}"

cache_file="${build_dir}/CMakeCache.txt"
need_config=$force_config
if [[ ! -f "$cache_file" ]]; then
    need_config=1
elif ! grep -q "^NESPOLE_CORE_ONLY:BOOL=${core_only}$" "$cache_file"; then
    need_config=1
elif ! grep -q "^CMAKE_GENERATOR:INTERNAL=Visual Studio" "$cache_file" &&
     ! grep -q "^CMAKE_BUILD_TYPE:STRING=${build_type}$" "$cache_file"; then
    need_config=1
fi

if [[ "$need_config" -eq 1 ]]; then
    gen_args=()
    if [[ ! -f "$cache_file" ]]; then
        if command -v ninja >/dev/null 2>&1; then
            gen_args=(-G Ninja)
        elif command -v ninja-build >/dev/null 2>&1; then
            gen_args=(-G Ninja -DCMAKE_MAKE_PROGRAM=ninja-build)
        fi
    fi

    platform_args=()
    if [[ "$target" == windows ]]; then
        platform_args+=("-DBUILD_SHARED_LIBS=OFF")
        if [[ "$(uname -s)" == Linux* && -f "${root_dir}/cmake/toolchains/mingw-w64-x86_64.cmake" ]]; then
            platform_args+=("-DCMAKE_TOOLCHAIN_FILE=${root_dir}/cmake/toolchains/mingw-w64-x86_64.cmake")
        elif [[ ! -f "$cache_file" && "$(uname -s)" != MINGW* && "$(uname -s)" != MSYS* && "$(uname -s)" != CYGWIN* ]]; then
            gen_args=(-A x64)
        fi
    fi

    cmake -S "${root_dir}" -B "${build_dir}" "${gen_args[@]}" \
        "-DCMAKE_BUILD_TYPE=${build_type}" \
        "-DNESPOLE_CORE_ONLY=${core_only}" \
        "${platform_args[@]}" \
        "${extra_args[@]}"
fi

build_args=(--build "${build_dir}" --config "${build_type}" --parallel)
if [[ "$core_only" == OFF && "$run_tests" -eq 0 ]]; then
    build_args+=(--target nespole)
fi
cmake "${build_args[@]}"

if [[ "$target" == windows ]]; then
    printf '%s\n' "${build_type}" > "${build_dir}/.config"
fi

if [[ "$run_tests" -eq 1 ]]; then
    ctest --test-dir "${build_dir}" -C "${build_type}" --output-on-failure --parallel
fi
