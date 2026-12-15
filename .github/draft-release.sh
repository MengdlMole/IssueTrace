#!/usr/bin/env bash
# Run inside the verified asset directory. Never overwrite or delete remote assets.
set -euo pipefail
tag=$1
title=$2
shift 2
repo=${GITHUB_REPOSITORY:?}

read_draft() {
  gh api --paginate "repos/$repo/releases?per_page=100" |
    jq -ces --arg tag "$tag" '
      [ .[][] | select(.tag_name == $tag) ] |
      if length == 0 then {}
      elif length == 1 and .[0].draft and .[0].prerelease then .[0]
      else error("Expected a unique unpublished prerelease draft") end'
}

draft=$(read_draft)
if [[ "$draft" == '{}' ]]; then
  gh release create "$tag" --repo "$repo" --verify-tag --draft --prerelease --title "$title" "$@"
  draft=$(read_draft)
fi
id=$(jq -er '.id' <<<"$draft")
manifest=$(for file in ./*; do sha256sum "$file"; done |
  jq -Rn '[inputs | capture("^(?<hash>[a-f0-9]{64})  \\./(?<file>.+)$")] |
    map({key:.file,value:("sha256:" + .hash)}) | from_entries')
test "$(jq length <<<"$manifest")" -eq 10

missing_assets() {
  jq -er --argjson expected "$manifest" --argjson id "$id" '
    if .id != $id or any(.assets[];
       .state != "uploaded" or .digest == null or .digest != $expected[.name])
    then error("Unexpected draft, incomplete asset or SHA-256 mismatch. Inspect before retrying")
    else (($expected | keys) - [.assets[].name]) | join("\n") end' <<<"$1"
}

missing=$(missing_assets "$draft")
if [[ -n "$missing" ]]; then
  names=()
  while IFS= read -r name; do names+=("$name"); done <<<"$missing"
  gh release upload "$tag" --repo "$repo" "${names[@]}"
fi
draft=$(read_draft)
remaining=$(missing_assets "$draft")
test -z "$remaining"
jq -er --arg title "$title" 'select(.assets | length == 10) | "[\($title) 草稿](\(.html_url))"' \
  <<<"$draft" | tee -a "$GITHUB_STEP_SUMMARY"
