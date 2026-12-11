#!/bin/bash
# Publish a CI output folder (logs, screenshots) as a single-commit branch, so results
# can be read with plain git or raw.githubusercontent.com without logging in.
#   ci/publish.sh DIR BRANCH      (needs GITHUB_TOKEN with contents: write)
set -e
DIR=$1
BR=$2
cd "$DIR"
printf 'run: %s/%s/actions/runs/%s\ncommit: %s\n' "$GITHUB_SERVER_URL" "$GITHUB_REPOSITORY" "$GITHUB_RUN_ID" "$GITHUB_SHA" > RUN.txt
git init -q -b "$BR"
git config user.name "ltsim-ci"
git config user.email "ltsim-ci@users.noreply.github.com"
git add -A
git commit -qm "CI output for $GITHUB_SHA"
git push -qf "https://x-access-token:${GITHUB_TOKEN}@github.com/${GITHUB_REPOSITORY}.git" "$BR"
