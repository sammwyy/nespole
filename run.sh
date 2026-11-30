#!/usr/bin/env bash
set -euo pipefail

root_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"

case "$(uname -s)" in
    Linux*)               target=linux ;;
    Darwin*)              target=mac ;;
    MINGW*|MSYS*|CYGWIN*) target=windows ;;
    *)                    target=linux ;;
esac

build_dir="${root_dir}/build/${target}"

find_bin() {
    if [[ "$target" == windows ]]; then
        local cfg=""
        if [[ -n "${CMAKE_BUILD_TYPE:-}" ]]; then
            cfg="${CMAKE_BUILD_TYPE}"
        elif [[ -f "${build_dir}/.config" ]]; then
            cfg="$(<"${build_dir}/.config")"
            cfg="${cfg%$'\r'}"
        fi
        if [[ -n "$cfg" && -f "${build_dir}/${cfg}/nespole.exe" ]]; then
            printf '%s' "${build_dir}/${cfg}/nespole.exe"
            return 0
        fi
        for candidate in \
            "${build_dir}/nespole.exe" \
            "${build_dir}/Release/nespole.exe" \
            "${build_dir}/Debug/nespole.exe"; do
            if [[ -f "$candidate" ]]; then
                printf '%s' "$candidate"
                return 0
            fi
        done
        return 1
    fi

    if [[ -x "${build_dir}/nespole" ]]; then
        printf '%s' "${build_dir}/nespole"
        return 0
    fi
    return 1
}

if ! bin="$(find_bin)"; then
    "${root_dir}/build.sh" >&2
    bin="$(find_bin)" || {
        printf 'Executable not found in %s\n' "${build_dir}" >&2
        exit 1
    }
fi

exec "${bin}" "$@"
