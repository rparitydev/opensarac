#!/usr/bin/env bash
# Local release check (needs the original game data; the CI only runs the data-free tests):
#   1. optimised build + the full self test (8 shards, game data from SARAC_DATA_DIR / OPENSARAC_DATA)
#   2. sanitizer build (ASan + UBSan) + the full self test - every finding fails a shard
#   3. the protocol fuzz section once more on its own in the sanitizer build
#   4. no original files in the published paths
#   5. a trial package of this platform (tools/package_release.py) into build-rel/release-trial
# Usage: tools/release_check.sh [<game dir>]
set -euo pipefail
cd "$(dirname "$0")/.."
data="${1:-${OPENSARAC_DATA:-assets/GameFiles/Sarac}}"
[ -f "$data/DATA.ALL" ] || [ -f "$data/data.all" ] || { echo "no game data in $data (argument or OPENSARAC_DATA)"; exit 2; }
jobs="${JOBS:-8}"

echo "== 1. build-rel + full self test"
cmake -S . -B build-rel -DCMAKE_BUILD_TYPE=RelWithDebInfo -DSARAC_DATA_DIR="$data" >/dev/null
cmake --build build-rel -j
(cd build-rel && ctest -j"$jobs" --output-on-failure)

echo "== 2. build-asan + full self test"
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=RelWithDebInfo -DSARAC_SANITIZE=ON -DSARAC_DATA_DIR="$data" >/dev/null
cmake --build build-asan -j
(cd build-asan && ctest -j"$jobs" --output-on-failure)

echo "== 3. fuzz (sanitizer build)"
ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  build-asan/sarac_selftest --require-data --only fuzz "$data"

echo "== 4. public check"
pub=(src tests config CMakeLists.txt README.md NOTICE.md CONTRIBUTING.md CHANGELOG.md .github docs/gameplay docs/formats
     docs/server.md docs/protocol.md docs/database.md docs/deviations.md tools/package_release.py tools/check_public.py)
[ -d public ] && pub+=(public)
# OPENSARAC_CHECK_ARGS: extra arguments of check_public.py (private pattern/symbol files on a developer machine)
read -r -a extra <<< "${OPENSARAC_CHECK_ARGS:-}"
python3 -I tools/check_public.py ${extra[@]+"${extra[@]}"} "${pub[@]}"

echo "== 5. trial package"
version=$(sed -n 's/^project(OpenSARAC VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
rm -rf build-rel/release-trial
cmake --install build-rel --prefix build-rel/release-trial/stage >/dev/null
python3 -I tools/package_release.py --prefix build-rel/release-trial/stage --out build-rel/release-trial/dist \
  --version "$version"
echo "release check passed: OpenSARAC $version"
