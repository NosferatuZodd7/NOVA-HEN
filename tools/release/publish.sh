#!/usr/bin/env bash
# Publishes the pre-release that make-release.sh assembled in DIST, after the approval of the `release` Environment.
# Nobody pushes the tag: GitHub makes it with the release, on GITHUB_SHA, the commit that was built. gh keeps the
# release a draft (which has no tag) until every file is up.
#
# usage: publish.sh DIST   Env: that of check-request.sh, and GITHUB_SHA
set -euo pipefail

dist=$1
fail() { echo "::error::$*"; exit 1; }

bash "$(dirname "$0")/check-request.sh"
tag=$REQUESTED
[ -n "$tag" ] || fail "No version was asked for. Nothing was published."
[ "$(jq -r '.tag + " " + .commit' "$dist/nova-hen-manifest.json")" = "$tag $GITHUB_SHA" ] ||
    fail "The files are not those of $tag at $GITHUB_SHA. Nothing was published."
(cd "$dist" && jq -r '.files[] | .sha256 + "  " + .name' nova-hen-manifest.json | sha256sum -c --quiet &&
    sha256sum -c --quiet nova-hen-ps4.elf.sha256 nova-hen-ps5.elf.sha256) ||
    fail "An ELF is not the one that was assembled. Nothing was published."
for name in nova-hen-ps4.elf nova-hen-ps5.elf; do
    [ "$(jq -r --arg name "$name" '.files[] | select(.name == $name) | .size' "$dist/nova-hen-manifest.json")" = \
        "$(stat -c %s "$dist/$name")" ] || fail "The manifest gives $name another size. Nothing was published."
done

gh release create "$tag" --repo "$GITHUB_REPOSITORY" --target "$GITHUB_SHA" --prerelease \
    --title "NOVA Runtime ${tag#v} (versão de teste)" --notes-file "$dist/notes.md" \
    "$dist/nova-hen-ps4.elf" "$dist/nova-hen-ps4.elf.sha256" "$dist/nova-hen-ps5.elf" "$dist/nova-hen-ps5.elf.sha256" \
    "$dist/nova-hen-manifest.json" \
    "$dist/LICENSE" "$dist/THIRD_PARTY_NOTICES.md" "$dist/LICENSE.NOVA-SDK" "$dist/LICENSE.nlohmann-json"

at=$(gh api "repos/$GITHUB_REPOSITORY/git/ref/tags/$tag" --jq .object.sha) ||
    fail "$tag was published, but its tag could not be read: check that it is at $GITHUB_SHA."
[ "$at" = "$GITHUB_SHA" ] || fail "$tag was published, but its tag is at $at, not $GITHUB_SHA: delete that release."
echo "$tag published at $GITHUB_SHA"
