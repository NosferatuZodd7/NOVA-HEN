#!/usr/bin/env bash
# Assembles a NOVA Runtime pre-release in OUT: both console ELFs with their .sha256, nova-hen-manifest.json, the
# licences, the third-party notices and notes.md. Used by .github/workflows/release.yml; runs the same way locally.
#
# usage: make-release.sh TAG ELF_DIR NOVA_SDK_DIR OUT
#   TAG           v<project version>-dev.<N>, e.g. v0.1.0-dev.1 (or -dry-run, which publish.sh never takes)
#   ELF_DIR       holds nova-hen-ps4.elf, nova-hen-ps5.elf and their .sha256 (the CI artifacts)
#   NOVA_SDK_DIR  NOVA-SDK checkout at the pinned commit (its LICENSE and nlohmann's licence ship with the ELFs; its
#                 protocol version goes in the manifest)
# Each ELF must announce that very version (a dry run's: <project version>-local), as cmake/release.cmake puts it in.
# Env: GITHUB_REPOSITORY (default NosferatuZodd7/NOVA-HEN), GITHUB_SHA (default: git HEAD of this repository).
# The per-release hardware results come from docs/releases/TAG.md; without it the notes say "not tested on hardware".
set -euo pipefail

[ $# -eq 4 ] || { echo "usage: $0 TAG ELF_DIR NOVA_SDK_DIR OUT" >&2; exit 2; }
tag=$1 elfs=$2 sdk=$3 out=$4
root=$(cd "$(dirname "$0")/../.." && pwd)
repo=${GITHUB_REPOSITORY:-NosferatuZodd7/NOVA-HEN}
sha=${GITHUB_SHA:-$(git -C "$root" rev-parse HEAD)}
fail() { echo "make-release: $*" >&2; exit 1; }

version=$(sed -nE 's/^project\(nova-hen VERSION ([0-9]+\.[0-9]+\.[0-9]+).*/\1/p' "$root/CMakeLists.txt")
[ -n "$version" ] || fail "no project version in CMakeLists.txt"
[[ $tag =~ ^v${version//./\\.}-dev\.[1-9][0-9]{0,8}$ ]] || [ "$tag" = "v$version-dry-run" ] ||
    fail "tag $tag is not v$version-dev.<N>"
release=${tag#v}
[ "$tag" != "v$version-dry-run" ] || release=$version-local
# The checkout's HEAD: the manifest and the source link must name what was built.
[ "$(git -C "$root" rev-parse HEAD)" = "$sha" ] || fail "$root is not at GITHUB_SHA $sha"

sdk_commit=$(sed -nE 's/^set\(NOVA_SDK_COMMIT "?([0-9a-f]{40})"?.*/\1/p' "$root/CMakeLists.txt")
[ -n "$sdk_commit" ] || fail "no NOVA_SDK_COMMIT in CMakeLists.txt"
[ "$(git -C "$sdk" rev-parse HEAD)" = "$sdk_commit" ] || fail "$sdk is not at NOVA_SDK_COMMIT $sdk_commit"
protocol=$(sed -nE 's/.*\bkProtocolVersion = "([0-9]+\.[0-9]+)";.*/\1/p' "$sdk/protocol/include/nova/protocol/version.hpp")
[[ $protocol =~ ^[0-9]+\.[0-9]+$ ]] || fail "no kProtocolVersion in the NOVA-SDK checkout"

rm -rf "$out" && mkdir -p "$out"
for c in ps4 ps5; do
    elf=nova-hen-$c.elf
    [ -f "$elfs/$elf" ] && [ -f "$elfs/$elf.sha256" ] || fail "$elfs lacks $elf or $elf.sha256"
    [ "$(cat "$elfs/$elf.sha256")" = "$(cd "$elfs" && sha256sum "$elf")" ] || fail "$elf does not match its .sha256"
    [ "$(head -c4 "$elfs/$elf" | od -An -tx1 | tr -d ' \n')" = 7f454c46 ] || fail "$elf is not an ELF file"
    # The whole string, up to its NUL: 0.1.0-dev.1 is also how 0.1.0-dev.12 starts.
    announced=$(LC_ALL=C tr '\0' '\n' < "$elfs/$elf" | LC_ALL=C grep -ao 'bridge_release=.*' | sort -u) || true
    [ "$announced" = "bridge_release=$release" ] || fail "$elf does not announce $release (found: ${announced:-nothing})"
    cp "$elfs/$elf" "$elfs/$elf.sha256" "$out/"
done

# What an app reads to pick, check and accept the ELF of its console.
entry() { printf '"%s": { "name": "%s", "size": %d, "sha256": "%s" }' "$1" "nova-hen-$1.elf" \
    "$(stat -c %s "$out/nova-hen-$1.elf")" "$(cut -d' ' -f1 "$out/nova-hen-$1.elf.sha256")"; }
cat > "$out/nova-hen-manifest.json" <<EOF
{
  "schema": 1,
  "name": "nova-hen",
  "tag": "$tag",
  "version": "$version",
  "commit": "$sha",
  "nova_sdk": {
    "commit": "$sdk_commit",
    "protocol": "$protocol"
  },
  "files": {
    $(entry ps4),
    $(entry ps5)
  }
}
EOF

cp "$root/LICENSE" "$out/LICENSE"
cp "$root/THIRD_PARTY_NOTICES.md" "$out/THIRD_PARTY_NOTICES.md"
cp "$sdk/LICENSE" "$out/LICENSE.NOVA-SDK"
cp "$sdk/third_party/nlohmann/LICENSE.MIT" "$out/LICENSE.nlohmann-json"

results="$root/docs/releases/$tag.md"
# A copied template still holds "<...>" placeholders or its comment.
[ ! -f "$results" ] || ! grep -q '<' "$results" || fail "$results still has a '<' placeholder or comment"
{
    echo "**Versão de teste.** Test build of the NOVA Runtime $tag, for testing only."
    echo
    echo "The NOVA Runtime is **not an activator** (not a HEN or jailbreak). It runs only on a console that is already in"
    echo "homebrew state by an activator you use; it does not include, install or replace one, and it exploits nothing."
    echo
    echo "## What was tested"
    echo
    if [ -f "$results" ]; then
        cat "$results"
    else
        echo "Not tested on hardware. Every console statement is build verified only: the payloads compile and link."
    fi
    echo
    echo "## Files"
    echo
    echo "| File | SHA-256 |"
    echo "|---|---|"
    for c in ps4 ps5; do echo "| \`nova-hen-$c.elf\` | \`$(cut -d' ' -f1 "$out/nova-hen-$c.elf.sha256")\` |"; done
    echo
    echo "Send \`nova-hen-ps4.elf\` only to a PS4 and \`nova-hen-ps5.elf\` only to a PS5. Check the file with"
    echo "\`sha256sum -c nova-hen-ps4.elf.sha256\` before sending it. \`nova-hen-manifest.json\` has the version,"
    echo "both commits, the protocol version and each file's size and SHA-256, for apps to read."
    echo "How to run and stop it: docs/HARDWARE_TEST_PLAN.md."
    echo
    echo "## Licence and source"
    echo
    echo "GPL-3.0-or-later (\`LICENSE\`). Third-party parts and their licences: \`THIRD_PARTY_NOTICES.md\`,"
    echo "\`LICENSE.NOVA-SDK\` (Apache-2.0) and \`LICENSE.nlohmann-json\` (MIT)."
    echo
    echo "Corresponding source:"
    echo
    echo "- NOVA Runtime: https://github.com/$repo/tree/$tag (commit \`$sha\`)"
    echo "- NOVA-SDK: https://github.com/NosferatuZodd7/NOVA-SDK/tree/$sdk_commit"
    echo "- Payload SDKs (versions and checksums in \`THIRD_PARTY_NOTICES.md\`): https://github.com/ps4-payload-dev/sdk/tree/v0.9"
    echo "  and https://github.com/ps5-payload-dev/sdk/tree/v0.50"
    echo "  (PS5 start-up code: https://github.com/ps5-payload-dev/sdk/tree/dfcd88c5b30c6afd60a8ee771e46fef23e6a6aa0/crt)"
} > "$out/notes.md"

[ -f "$results" ] || echo "make-release: no $results: the notes say the build was not tested on hardware" >&2
echo "make-release: $tag assembled in $out"
