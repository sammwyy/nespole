#!/usr/bin/env bash
set -euo pipefail

fail() { printf '%s\n' "$*" >&2; exit 1; }

dry_run=false
requested=
for arg in "$@"; do
    case "$arg" in
        --dry-run) dry_run=true ;;
        -h|--help)
            printf 'Usage: %s [--dry-run] [VERSION|patch|minor|major]\n' "$0"
            exit 0
            ;;
        -*) fail "Unknown option: $arg" ;;
        *) [[ -z "$requested" && -n "$arg" ]] || fail "Specify only one version or bump."; requested=$arg ;;
    esac
done

cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
[[ $(git symbolic-ref --quiet --short HEAD || true) == stable ]] || fail "Switch to stable before publishing."
[[ -z $(git status --porcelain) ]] || fail "Commit or remove working tree changes before publishing."

semver='^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$'
current=$(<VERSION)
current=${current%$'\r'}
[[ "$current" =~ $semver ]] || fail "VERSION must contain a stable semantic version (MAJOR.MINOR.PATCH)."
major=${BASH_REMATCH[1]} minor=${BASH_REMATCH[2]} patch=${BASH_REMATCH[3]}

increment() {
    local digits=$1 suffix=
    while [[ "$digits" == *9 ]]; do
        suffix=0$suffix
        digits=${digits%9}
    done
    if [[ -n "$digits" ]]; then
        printf '%s%s%s' "${digits%?}" "$(( ${digits: -1} + 1 ))" "$suffix"
    else
        printf '1%s' "$suffix"
    fi
}

case "$requested" in
    '') version=$current ;;
    major) version=$(increment "$major").0.0 ;;
    minor) version=$major.$(increment "$minor").0 ;;
    patch) version=$major.$minor.$(increment "$patch") ;;
    *) version=$requested ;;
esac
[[ "$version" =~ $semver ]] || fail "Invalid version: $version"
tag=v$version
ref=refs/tags/$tag
if git show-ref --verify --quiet "$ref"; then
    fail "Tag $tag already exists locally."
fi
if git ls-remote --exit-code --refs origin "$ref" >/dev/null; then
    fail "Tag $tag already exists on origin."
else
    [[ $? == 2 ]] || fail "Could not check tags on origin."
fi

if $dry_run; then
    if [[ "$version" != "$current" ]]; then
        printf 'Would update VERSION from %s to %s and commit it.\n' "$current" "$version"
    fi
    printf 'Would create annotated tag %s and push stable and %s to origin.\n' "$tag" "$tag"
    exit 0
fi

if [[ "$version" != "$current" ]]; then
    printf '%s\n' "$version" > VERSION
    git add -- VERSION
    git commit -m "Release $tag" -- VERSION
fi
git tag --annotate "$tag" --message "Release $tag"
git push --atomic origin refs/heads/stable "$ref"
