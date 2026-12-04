#!/usr/bin/env bash
# Keeps a rolling GitHub release with one file: made the first time (as a pre-release, so it is never the repository's
# "latest" release), and after that renamed, its tag moved to the new commit and its file replaced. Used by CI for the
# launcher's own download and for each pull request's build (docs/launcher.md).
#
#   launcher_release.sh TAG FILE [--name NAME] [--body TEXT] [--commit SHA]
#
# Needs GH_TOKEN (contents: write) and REPO (owner/name).
set -euo pipefail
tag=$1; file=$2; shift 2
name=$tag; body=""; commit=${GITHUB_SHA:-}
while [ $# -gt 0 ]; do
  case $1 in
    --name) name=$2; shift 2 ;;
    --body) body=$2; shift 2 ;;
    --commit) commit=$2; shift 2 ;;
    *) echo "Unknown option $1" >&2; exit 2 ;;
  esac
done
[ -f "$file" ] || { echo "No file $file" >&2; exit 1; }

if gh api "repos/$REPO/releases/tags/$tag" > release.json 2>/dev/null; then
  id=$(jq -r .id release.json)
  gh api -X PATCH "repos/$REPO/releases/$id" -f name="$name" -f body="$body" > /dev/null
  if [ -n "$commit" ]; then
    gh api -X PATCH "repos/$REPO/git/refs/tags/$tag" -f sha="$commit" -F force=true > /dev/null || echo "The tag $tag stays where it was."
  fi
  for asset in $(jq -r '.assets[].id' release.json); do
    gh api -X DELETE "repos/$REPO/releases/assets/$asset"
  done
else
  id=$(gh api "repos/$REPO/releases" -f tag_name="$tag" ${commit:+-f target_commitish="$commit"} -f name="$name" \
         -F prerelease=true -f body="$body" --jq .id)
fi
gh api -X POST "https://uploads.github.com/repos/$REPO/releases/$id/assets?name=$(basename "$file")" \
  -H 'Content-Type: application/octet-stream' --input "$file" > /dev/null
rm -f release.json
echo "https://github.com/$REPO/releases/download/$tag/$(basename "$file")"
