#!/usr/bin/env bash
# Regenerates assets/number-lens.html from the sources in this folder. The input is the page of Beta 130,
# which stays in git history (88b2e66d). Never edit assets/number-lens.html by hand: change a source and run this.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
base=$(mktemp)
trap 'rm -f "$base"' EXIT
git -C "$root" show 88b2e66d:assets/number-lens.html > "$base"
node "$here/refaire.cjs" "$base" "$root/assets/number-lens.html"
