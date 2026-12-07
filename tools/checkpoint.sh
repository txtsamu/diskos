#!/usr/bin/env bash
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cd "$root"

branch=$(git branch --show-current)
if [[ $branch != dev ]]; then
    echo "checkpoint: on '$branch', not dev; refusing to push" >&2
    exit 1
fi

echo "checkpoint: fast checks"
python3 -m unittest tests.test_source_hygiene tests.test_error_codes tests.test_agent_docs
( cd tests && python3 -m unittest test_windows_flash )
make -C ui check-theme

if [[ -z $(git status --porcelain --untracked-files=no) ]]; then
    echo "checkpoint: no tracked changes"
    exit 0
fi

echo "checkpoint: commit and push"
git add -u
git commit -m "${1:-Checkpoint verified changes}"
git push origin dev
