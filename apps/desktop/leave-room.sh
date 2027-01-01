#!/usr/bin/env bash
# Run a compiler so that it swaps before the whole machine does. It wants more memory than a GitHub runner has, and a
# runner whose own programs are swapped out stops answering GitHub, which ends the job.
# Usage: apps/desktop/leave-room.sh COMMAND ARGS... (on Linux in GitHub Actions, where sudo asks nothing)
set -euo pipefail
# Compress pages in memory before they go to disk, where the kernel can.
for set in enabled=1 compressor=zstd max_pool_percent=40; do
  echo "${set#*=}" | sudo tee "/sys/module/zswap/parameters/${set%%=*}" >/dev/null 2>&1 || true
done
total=$(awk '/^MemTotal:/ { print $2 }' /proc/meminfo)
exec sudo -E systemd-run --quiet --scope --uid="$(id -u)" --gid="$(id -g)" -p "MemoryMax=$((total - 1572864))K" \
  env "PATH=$PATH" "HOME=$HOME" "$@"
