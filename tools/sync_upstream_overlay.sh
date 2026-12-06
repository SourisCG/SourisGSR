#!/usr/bin/env bash
# Three-way merge upstream gpu-screen-recorder-ui changes (OLD..NEW) into overlay/.
# Usage: tools/sync_upstream_overlay.sh <upstream-clone> <old-tag> <new-tag>
set -euo pipefail
UP="$1"; OLD="$2"; NEW="$3"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OVERLAY="$ROOT/overlay"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

map_path() {
  case "$1" in
    gpu-screen-recorder-ui.desktop) echo "sourisgsr.desktop" ;;
    *) echo "$1" ;;
  esac
}

conflicts=()
while IFS=$'\t' read -r status path; do
  dst="$OVERLAY/$(map_path "$path")"
  case "$status" in
    A)
      mkdir -p "$(dirname "$dst")"
      git -C "$UP" show "$NEW:$path" > "$dst"
      echo "added    $path" ;;
    D)
      rm -f "$dst"; echo "deleted  $path" ;;
    M)
      if [ "$path" = "depends/mglpp" ]; then
        echo "skipped  submodule $path"; continue
      fi
      git -C "$UP" show "$OLD:$path" > "$TMP/base"
      git -C "$UP" show "$NEW:$path" > "$TMP/theirs"
      if [ ! -f "$dst" ]; then
        echo "MISSING  $path (skipped)"; continue
      fi
      if git merge-file -L souris -L "upstream-$OLD" -L "upstream-$NEW" "$dst" "$TMP/base" "$TMP/theirs"; then
        echo "merged   $path"
      else
        echo "CONFLICT $path"; conflicts+=("$dst")
      fi ;;
  esac
done < <(git -C "$UP" diff --no-renames --name-status "$OLD" "$NEW")

if [ ${#conflicts[@]} -gt 0 ]; then
  printf '\nConflicts:\n'; printf '  %s\n' "${conflicts[@]}"; exit 1
fi
