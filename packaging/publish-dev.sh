#!/usr/bin/env bash
# Puts the packages of one system into the "dev" pre-release, which always has
# the newest build of main. dev-build.yml runs it once for each system.
#
# usage: publish-dev.sh <folder with the packages>
# needs: GH_TOKEN, GH_REPO, GITHUB_SHA and GITHUB_RUN_NUMBER
set -euo pipefail

TAG=dev
NUMBER="$GITHUB_RUN_NUMBER"

# The names never change, so links to them stay valid. What is inside is in the
# label, which the release page shows: "Windows (.zip), 0.0.3+1a2b3c4, build 12".
shopt -s nullglob
FILES=() NAMES=() LABELS=()
for file in "$1"/*; do
    base="$(basename "$file")"
    case "$base" in
        *.tar.gz)   name=opentm-dev-linux-x86_64.tar.gz     what="Linux (.tar.gz)" ;;
        *.AppImage) name=opentm-dev-linux-x86_64.AppImage   what="Linux (.AppImage)" ;;
        *.zip)      name=opentm-dev-windows-x64.zip         what="Windows (.zip)" ;;
        *.dmg)      name=opentm-dev-macos-universal.dmg     what="macOS (.dmg)" ;;
        SHA256SUMS) continue ;;   # has the other names; GitHub shows a checksum itself
        *) echo "publish-dev.sh: unexpected file: $base" >&2; exit 1 ;;
    esac
    version="$(sed -nE 's/^[Oo]pen[Tt][Mm]-([0-9][0-9.]*\+[0-9a-f]+)-.*/\1/p' <<< "$base")"
    [[ -n "$version" ]] || { echo "publish-dev.sh: no version in the name: $base" >&2; exit 1; }
    FILES+=("$file") NAMES+=("$name") LABELS+=("$what, $version, build $NUMBER")
done
[[ ${#FILES[@]} -gt 0 ]] || { echo "publish-dev.sh: no packages in $1" >&2; exit 1; }

if ! gh release view "$TAG" >/dev/null 2>&1; then
    # Another system may be faster, then its release is there now.
    gh release create "$TAG" --target "$GITHUB_SHA" --prerelease --title "Development build" --notes \
"The newest build of \`main\`, replaced after each change. It passed the automatic tests, but nobody has tried it yet: use a release if you want something that is known to work.

The name of each file below says which commit it was built from. A system can be behind the others for a while." \
        || gh release view "$TAG" >/dev/null
fi

# <build> <name> of each package that is there
published() {
    gh release view "$TAG" --json assets --jq \
        '.assets[] | ((.label // "") | capture("build (?<n>[0-9]+)$").n) + " " + .name'
}

before="$(published)"
for i in "${!FILES[@]}"; do
    there="$(awk -v name="${NAMES[$i]}" '$2 == name { print $1 }' <<< "$before")"
    if (( ${there:-0} > NUMBER )); then
        echo "${NAMES[$i]}: build $there is newer, keeping it"
        continue
    fi
    cp "${FILES[$i]}" "${NAMES[$i]}"
    gh release upload "$TAG" "${NAMES[$i]}#${LABELS[$i]}" --clobber
    rm "${NAMES[$i]}"
    echo "${NAMES[$i]}: ${LABELS[$i]}"
done

# The tag, and the source code that GitHub offers with it, follow the newest
# build. Look again: another system may have published a newer one meanwhile.
newest="$(published | sort -n | tail -n 1 | cut -d ' ' -f 1)"
if (( NUMBER >= ${newest:-0} )); then
    gh api -X PATCH "repos/$GH_REPO/git/refs/tags/$TAG" -f sha="$GITHUB_SHA" -F force=true --silent \
        || echo "::warning::The tag $TAG could not be moved to $GITHUB_SHA. The packages are up to date."
fi
