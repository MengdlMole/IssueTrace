#!/usr/bin/env bash
# Run inside the verified asset directory. Never overwrite or delete remote assets.
set -Eeuo pipefail
phase="find existing draft"
trap 'echo "::error::Draft release failed during $phase (line $LINENO)"' ERR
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
  phase="create unpublished prerelease"
  notes=(-F generate_release_notes=true)
  if [[ "${1:-}" == --notes ]]; then
    notes=(-f "body=$2")
  fi
  draft=$(gh api --method POST "repos/$repo/releases" -f "tag_name=$tag" -f "name=$title" \
    -F draft=true -F prerelease=true "${notes[@]}")
fi
phase="validate draft identity"
id=$(jq -er --arg tag "$tag" 'select(.tag_name == $tag and .draft and .prerelease) | .id' <<<"$draft")
phase="hash verified assets"
manifest=$(for file in ./*; do sha256sum "$file"; done |
  jq -Rn '[inputs | capture("^(?<hash>[a-f0-9]{64})  \\./(?<file>.+)$")] |
    map({key:.file,value:("sha256:" + .hash)}) | from_entries')
test "$(jq length <<<"$manifest")" -eq 10

missing_assets() {
  jq -er --argjson expected "$manifest" --argjson id "$id" '
    if .id != $id or .draft != true or .prerelease != true or any(.assets[];
       .state != "uploaded" or .digest == null or .digest != $expected[.name])
    then error("Unexpected draft, incomplete asset or SHA-256 mismatch. Inspect before retrying")
    else (($expected | keys) - [.assets[].name]) | join("\n") end' <<<"$1"
}

phase="compare draft assets"
missing=$(missing_assets "$draft")
if [[ -n "$missing" ]]; then
  while IFS= read -r name; do
    phase="upload $name"
    echo "Uploading $name"
    [[ "$name" =~ ^[A-Za-z0-9._-]+$ ]]
    curl --silent --show-error --fail-with-body -H "Authorization: Bearer $GH_TOKEN" \
      -H "Content-Type: application/octet-stream" --data-binary "@$name" \
      "https://uploads.github.com/repos/$repo/releases/$id/assets?name=$name" \
      | jq -e --arg name "$name" 'select(.name == $name and .state == "uploaded")' >/dev/null
  done <<<"$missing"
fi
phase="verify uploaded digests"
for delay in 0 2 5; do
  sleep "$delay"
  draft=$(gh api "repos/$repo/releases/$id")
  remaining=$(missing_assets "$draft")
  if [[ -z "$remaining" ]]; then break; fi
done
test -z "$remaining"
jq -er --arg title "$title" 'select(.assets | length == 10) | "[\($title) 草稿](\(.html_url))"' \
  <<<"$draft" | tee -a "$GITHUB_STEP_SUMMARY"
