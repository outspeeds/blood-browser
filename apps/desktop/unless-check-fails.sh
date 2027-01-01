#!/usr/bin/env bash
# Run a command, and stop it early when the run's check job fails: there is no use in building what does not compile.
# Usage: apps/desktop/unless-check-fails.sh COMMAND ARGS... (in GitHub Actions, with GH_TOKEN set)
set -uo pipefail
setsid "$@" &
work=$!
watch() {
  while sleep 15; do
    # A failed question to GitHub is no reason to stop.
    check=$(gh api "repos/$GITHUB_REPOSITORY/actions/runs/$GITHUB_RUN_ID/jobs" \
      --jq '.jobs[] | select(.name == "check") | .conclusion' 2>/dev/null) || continue
    [ "$check" = failure ] || continue
    echo '::error::The check failed, so this build was stopped. See the check job.'
    kill -TERM -- "-$work"; sleep 5; kill -KILL -- "-$work"
    return
  done
}
watch 2>/dev/null &
watcher=$!
trap 'kill -TERM -- "-$work" 2>/dev/null' INT TERM
wait "$work"; status=$?
kill "$watcher" 2>/dev/null
exit "$status"
