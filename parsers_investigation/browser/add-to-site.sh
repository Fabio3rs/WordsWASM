#!/usr/bin/env bash
# add-to-site.sh SITE: builds the experiment into SITE/sieve, tests it there and
# only then shows its link on the main page. SITE is the assembled product page;
# its database is reused. Needs emcmake, ninja and node.
set -euo pipefail

site=$(realpath "$1")
here=$(cd "$(dirname "$0")" && pwd)
build="${here}/../../build/sieve-pages"

emcmake cmake -S "${here}" -B "${build}" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DSIEVE_DATABASE="${site}/engine/words-full.wwdb" \
  -DSIEVE_DATABASE_URL=../engine/words-full.wwdb
cmake --build "${build}" --parallel
mkdir "${site}/sieve"
cp -r "${build}/site/." "${site}/sieve/"
node "${here}/check.mjs" "${site}/sieve"

link='id="experiment" hidden>'
grep -qF "${link}" "${site}/index.html"
sed -i "s/${link}/id=\"experiment\">/" "${site}/index.html"
