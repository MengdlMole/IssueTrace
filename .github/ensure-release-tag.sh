#!/usr/bin/env bash
# Use the GitHub API for private and public repositories. Never move an existing tag.
set -euo pipefail
tag=${1:?}
sha=${2:?}
create=${3:?}
repo=${GITHUB_REPOSITORY:?}
[[ "$tag" =~ ^(relay-)?v[0-9]+\.[0-9]+\.[0-9]+$ || "$tag" =~ ^v[0-9]+\.[0-9]+\.[0-9]+-r[1-9][0-9]*$ ]] || exit 1
[[ "$sha" =~ ^[0-9a-f]{40}$ ]] || exit 1
ref="refs/tags/$tag"
existing=$(gh api "repos/$repo/git/matching-refs/tags/$tag" | jq -r --arg ref "$ref" '.[] | select(.ref == $ref) | .ref')
if [[ -z "$existing" && "$create" == true ]]; then
  gh api --method POST "repos/$repo/git/refs" -f "ref=$ref" -f "sha=$sha" --silent
fi
# Resolve annotated tags as well as lightweight tags.
object=$(gh api "repos/$repo/git/ref/tags/$tag" --jq .object)
if [[ "$(jq -r .type <<<"$object")" == tag ]]; then
  object=$(gh api "repos/$repo/git/tags/$(jq -er .sha <<<"$object")" --jq .object)
fi
actual=$(jq -er 'select(.type == "commit") | .sha' <<<"$object")
if [[ "$actual" != "$sha" ]]; then
  echo "::error::$tag does not point to the verified build commit. Choose a new version."
  exit 1
fi
