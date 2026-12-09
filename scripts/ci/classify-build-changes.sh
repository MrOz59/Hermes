#!/usr/bin/env bash
# The default is full CI: unknown paths, missing history, manual runs, tags and
# release branches must never accidentally bypass the native test/package gate.
set -euo pipefail

emit() {
    printf 'full=%s\nweb=%s\n' "$1" "$2" >> "${GITHUB_OUTPUT:?}"
}
case "${EVENT:-}" in
    pull_request) base="${BASE:-}" ;;
    push)
        case "${REF:-}" in refs/tags/*|refs/heads/release/*) emit true false; exit 0 ;; esac
        base="${BEFORE:-}"
        ;;
    *) emit true false; exit 0 ;;
esac
head="${HEAD:-}"
if [[ ! "$base" =~ ^[0-9a-f]{40}$ || ! "$head" =~ ^[0-9a-f]{40}$ ]] ||
   ! git cat-file -e "$base^{commit}" 2>/dev/null ||
   ! git cat-file -e "$head^{commit}" 2>/dev/null; then
    emit true false
    exit 0
fi
changes="$(mktemp)"
trap 'rm -f "$changes"' EXIT
if ! git diff --no-renames --name-only -z "$base" "$head" -- > "$changes"; then
    emit true false
    exit 0
fi
web=false
seen=false
while IFS= read -r -d '' path; do
    seen=true
    case "$path" in
        docs/*|README.md|CHANGELOG.md|.github/workflows/documentation.yml) ;;
        src_assets/common/assets/web/*) web=true ;;
        *) emit true false; exit 0 ;;
    esac
done < "$changes"
if [[ "$seen" == false ]]; then
    emit true false
elif [[ "$web" == true && "${EVENT:-}" != pull_request ]]; then
    # Web assets ship with the native host; a push still publishes a full nightly.
    emit true false
else
    emit false "$web"
fi
