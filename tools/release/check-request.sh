#!/usr/bin/env bash
# What a run of .github/workflows/release.yml was asked for. No version: a dry run. v<project version>-dev.<N>: to
# publish, only from the default branch, with the owner's variable on and a tag that was never used. Anything else
# stops the run. Asked before the build, and again after the approval, right before publishing (publish.sh).
#
# usage: check-request.sh   (writes publish= and tag= to GITHUB_OUTPUT)
# Env: REQUESTED (the version, may be empty), DEFAULT_BRANCH, NOVA_PUBLISH_RELEASES, GH_TOKEN, and GitHub's
# GITHUB_REF, GITHUB_REPOSITORY and GITHUB_OUTPUT.
set -euo pipefail

fail() { echo "::error::$* Nothing was published."; exit 1; }

version=$(sed -nE 's/^project\(nova-hen VERSION ([0-9]+\.[0-9]+\.[0-9]+).*/\1/p' "$(dirname "$0")/../../CMakeLists.txt")
[ -n "$version" ] || fail "No project version in CMakeLists.txt."

publish=false tag="v$version-dry-run"
if [ -n "$REQUESTED" ]; then
    [[ $REQUESTED =~ ^v${version//./\\.}-dev\.[1-9][0-9]*$ ]] || fail "The version asked for is not v$version-dev.<N>."
    [ "$GITHUB_REF" = "refs/heads/$DEFAULT_BRANCH" ] || fail "Only the default branch ($DEFAULT_BRANCH) is published."
    [ "$NOVA_PUBLISH_RELEASES" = true ] || fail "The repository variable NOVA_PUBLISH_RELEASES is not true."
    publish=true tag=$REQUESTED
    # Of a release too: a published one always has its tag, and a deleted one leaves it.
    used=$(gh api "repos/$GITHUB_REPOSITORY/git/matching-refs/tags/$tag" --jq "any(.[]; .ref == \"refs/tags/$tag\")") ||
        fail "The repository's tags could not be read."
    [ "$used" = false ] || fail "The tag $tag already exists; a build never takes the place of another. Use the next <N>."
fi
printf 'publish=%s\ntag=%s\n' "$publish" "$tag" >> "$GITHUB_OUTPUT"
echo "$tag (publish: $publish)"
