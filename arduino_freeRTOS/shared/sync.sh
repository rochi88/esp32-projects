#!/usr/bin/env bash
# The files in this folder are used by more than one sketch. Arduino only
# compiles files inside a sketch's own folder, so each sketch keeps a copy.
# Edit the copy here, then run this script to update the sketches.
#
# Usage:
#   shared/sync.sh           # copy changed files into the sketches
#   shared/sync.sh --check   # only report sketches whose copy differs (exit 1 if any)
set -euo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")"

RELAY=relay_board_api_server
SMS=rest_api_sms_server
NODE=esp32c3_supermini_weather_node

# file -> sketches that use it
declare -A USERS=(
  [link.h]="$RELAY $SMS"
  [link.cpp]="$RELAY $SMS"
  [sensor.h]="$RELAY $SMS $NODE"
  [sensor.cpp]="$RELAY $SMS $NODE"
  [node_protocol.h]="$SMS $NODE"
  [node_protocol.cpp]="$SMS $NODE"
)

CHECK=0
case "${1:-}" in
  --check) CHECK=1 ;;
  "") ;;
  *) echo "Unknown option: $1" >&2; exit 1 ;;
esac

differ=0
for file in "${!USERS[@]}"; do
  for sketch in ${USERS[$file]}; do
    target="../$sketch/$file"
    if cmp -s "$file" "$target"; then
      continue
    fi
    if [ "$CHECK" -eq 1 ]; then
      echo "differs: $sketch/$file (edit shared/$file, then run shared/sync.sh)"
      differ=1
    else
      cp "$file" "$target"
      echo "updated: $sketch/$file"
    fi
  done
done

if [ "$CHECK" -eq 1 ]; then
  [ "$differ" -eq 0 ] && echo "shared files match"
  exit "$differ"
fi
