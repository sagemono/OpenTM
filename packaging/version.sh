#!/usr/bin/env bash
# Prints the version a package is named after: the tag, or the version in
# CMakeLists.txt with the commit, 0.0.3+1a2b3c4. For the build of a pull request
# OPENTM_PR and OPENTM_PR_HEAD are its number and commit: 0.0.3+pr2.1a2b3c4.
# Has to run under the bash 3.2 that macOS ships.
set -euo pipefail

cd "$(dirname "$0")/.."

# On GitHub only the tag that is being released counts, not one that happens to
# be on the same commit.
if [[ "${GITHUB_ACTIONS:-}" == "true" ]]; then
    tag=""
    [[ "${GITHUB_REF_TYPE:-}" == "tag" ]] && tag="$GITHUB_REF_NAME"
else
    # not "dev", which moves with main
    tag="$(git describe --tags --exact-match --match 'v*' 2>/dev/null || true)"
fi
if [[ -n "$tag" ]]; then
    echo "${tag#v}"
    exit
fi

version="$(sed -nE 's/^[[:space:]]*VERSION[[:space:]]+([0-9][^[:space:]]*).*/\1/p' CMakeLists.txt | head -1)"
if commit="$(git rev-parse --short "${OPENTM_PR_HEAD:-HEAD}" 2>/dev/null)"; then
    version="${version}+${OPENTM_PR:+pr${OPENTM_PR}.}${commit}"
fi
echo "$version"
