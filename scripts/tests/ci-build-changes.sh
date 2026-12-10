#!/usr/bin/env bash
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
git init -q
git config user.name "CI Test"
git config user.email "ci@example.invalid"
git commit --allow-empty -qm initial
base="$(git rev-parse HEAD)"
mkdir -p docs src_assets/common/assets/web src
check() {
    local event="$1" ref="$2" before="$3" expected="$4"
    : > output
    EVENT="$event" REF="$ref" BASE="$before" BEFORE="$before" HEAD="$(git rev-parse HEAD)" GITHUB_OUTPUT="$tmp/output" \
        bash "$root/scripts/ci/classify-build-changes.sh"
    if [[ "$(cat output)" != "$expected" ]]; then
        printf 'Unexpected CI plan for %s %s (base %s)\nExpected:\n%s\nActual:\n%s\n' "$event" "$ref" "$before" "$expected" "$(cat output)" >&2
        return 1
    fi
}
commit_path() {
    git reset --hard -q "$base"
    mkdir -p "$(dirname "$1")"
    printf 'change\n' > "$1"
    git add -- "$1"
    git commit -qm change
}
full=$'full=true\nweb=false'
docs=$'full=false\nweb=false'
web=$'full=false\nweb=true'
commit_path docs/test.md
check pull_request refs/pull/1/merge "$base" "$docs"
check push refs/heads/main "$base" "$docs"
check push refs/tags/v1 "$base" "$full"
check push refs/heads/release/1-rc1 "$base" "$full"
check workflow_dispatch refs/heads/main "$base" "$full"
check push refs/heads/main 0000000000000000000000000000000000000000 "$full"
commit_path src_assets/common/assets/web/test.ts
check pull_request refs/pull/1/merge "$base" "$web"
check push refs/heads/main "$base" "$full"
commit_path src/test.cpp
check pull_request refs/pull/1/merge "$base" "$full"
mkdir -p docs
git mv src/test.cpp docs/test.cpp
git commit -qm rename
check pull_request refs/pull/1/merge "$base" "$docs"
# A deletion of native code in a rename must force full CI.
native="$(git rev-parse HEAD^)"
check pull_request refs/pull/1/merge "$native" "$full"
echo "CI path classification tests passed"
