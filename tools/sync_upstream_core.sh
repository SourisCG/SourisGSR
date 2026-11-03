#!/usr/bin/env bash
# Three-way merge upstream gpu-screen-recorder changes (OLD..NEW) into core/.
# Usage: tools/sync_upstream_core.sh <upstream-clone> <old-tag> <new-tag>
# Handles SourisGSR file renames (man pages). Conflicts are left with markers.
set -euo pipefail
UP="$1"; OLD="$2"; NEW="$3"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CORE="$ROOT/core"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

map_path() {
  case "$1" in
    gpu-screen-recorder.1) echo "sgsr.1" ;;
    gsr-cli.1) echo "sgsr-cli.1" ;;
    gsr-kms-server.1) echo "sgsr-kms-server.1" ;;
    *) echo "$1" ;;
  esac
}

conflicts=()
while IFS=$'\t' read -r status path; do
  dst="$CORE/$(map_path "$path")"
  case "$status" in
    A)
      mkdir -p "$(dirname "$dst")"
      git -C "$UP" show "$NEW:$path" > "$dst"
      echo "added    $path" ;;
    D)
      rm -f "$dst"; echo "deleted  $path" ;;
    M)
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
done < <(git -C "$UP" diff --name-status "$OLD" "$NEW")

if [ ${#conflicts[@]} -gt 0 ]; then
  printf '\nConflicts:\n'; printf '  %s\n' "${conflicts[@]}"; exit 1
fi

