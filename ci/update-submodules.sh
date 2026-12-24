#!/usr/bin/env bash
# Points each allocator submodule at its latest version, and stages the change.
# Prints a Markdown list of what changed; prints nothing if all are current.
# Needs gh, with GH_TOKEN set. The submodules need not be checked out.

set -euo pipefail
cd "$(dirname "$0")/.."

update() { # path repository commit description
  local old
  old=$(git rev-parse ":allocators/$1")
  [[ $3 =~ ^[0-9a-f]{40}$ ]] || { echo "bad commit for $1: $3" >&2; exit 1; }
  if [ "$old" != "$3" ]; then
    git update-index --cacheinfo "160000,$3,allocators/$1"
    echo "- **$1**: [$4](https://github.com/$2/commit/$3) ([changes](https://github.com/$2/compare/$old...$3))"
  fi
}

release() { # path repository: use the latest release
  local tag commit
  tag=$(gh api "repos/$2/releases/latest" --jq .tag_name)
  commit=$(gh api "repos/$2/commits/$tag" --jq .sha)
  update "$1" "$2" "$commit" "$tag"
}

head() { # path repository: use the default branch
  local commit
  commit=$(gh api "repos/$2/commits/HEAD" --jq .sha)
  update "$1" "$2" "$commit" "${commit:0:10}"
}

release jemalloc jemalloc/jemalloc
release mimalloc microsoft/mimalloc
release snmalloc microsoft/snmalloc

# These have no recent releases.
head DieHard emeryberger/DieHard
head Hoard emeryberger/Hoard
head mesh plasma-umass/Mesh

# CAMA/Heap-Layers is left alone: CAMA needs that old version.
