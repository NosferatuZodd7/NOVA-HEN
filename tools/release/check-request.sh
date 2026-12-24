#!/usr/bin/env bash
# What a run of .github/workflows/release.yml was asked for. No version: a dry run. v<project version>-dev.<N>: to
# publish, only from the default branch, with the owner's variable on, a `release` Environment that asks a reviewer,
# and a tag and release that do not exist. Anything else stops the run. Asked before the build, and again by the job
# that publishes (publish.sh): that one can be run again by itself, and GitHub makes an Environment that is missing,
# with no reviewer.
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
    [[ $REQUESTED =~ ^v${version//./\\.}-dev\.[1-9][0-9]{0,8}$ ]] || fail "The version asked for is not v$version-dev.<N>."
    [ "$GITHUB_REF" = "refs/heads/$DEFAULT_BRANCH" ] || fail "Only the default branch ($DEFAULT_BRANCH) is published."
    [ "$NOVA_PUBLISH_RELEASES" = true ] || fail "The repository variable NOVA_PUBLISH_RELEASES is not true."
    publish=true tag=$REQUESTED
    reviewed=$(gh api "repos/$GITHUB_REPOSITORY/environments/release" \
        --jq 'any(.protection_rules[]?; .type == "required_reviewers")') ||
        fail "The Environment 'release' does not exist or cannot be read. Create it with a required reviewer."
    [ "$reviewed" = true ] || fail "The Environment 'release' has no required reviewer."
    used=$(gh api "repos/$GITHUB_REPOSITORY/git/matching-refs/tags/$tag" --jq "any(.[]; .ref == \"refs/tags/$tag\")") ||
        fail "The repository's tags could not be read."
    [ "$used" = false ] || fail "The tag $tag already exists; a build never takes the place of another. Use the next <N>."
    # A draft too, for the job that publishes (the others do not see drafts): what a cancelled run leaves.
    used=$(gh api "repos/$GITHUB_REPOSITORY/releases?per_page=100" --jq "any(.[]; .tag_name == \"$tag\")") ||
        fail "The repository's releases could not be read."
    [ "$used" = false ] || fail "A release $tag already exists, maybe a draft of a cancelled run: look under Releases."
fi
printf 'publish=%s\ntag=%s\n' "$publish" "$tag" >> "$GITHUB_OUTPUT"
echo "$tag (publish: $publish)"
