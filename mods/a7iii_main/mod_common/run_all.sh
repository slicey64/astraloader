#!/bin/bash
# Build the nine fixed mods from source and run every simulated test, JOBS (2) at a time. One result line per mod.
#   run_all.sh            build, then test
#   run_all.sh nobuild    test what is in build/
# Paths come from the environment (RE_PYTHON, BIONZ_ROOT, AVCAM, FW_LIB); the defaults fit the lab folder this copy lies in.
S=$(cd "$(dirname "$0")/.." && pwd); ROOT=$(cd "$S/../.." && pwd)
export RE_PYTHON=${RE_PYTHON:-$ROOT/re_venv/bin/python} BIONZ_ROOT=${BIONZ_ROOT:-$ROOT/ext/prism} AVCAM=${AVCAM:-$ROOT/fw404/av-cam.bin} \
       FW_LIB=${FW_LIB:-$ROOT/fw404/lib} OG_UPSTREAM_BIONZ=${OG_UPSTREAM_BIONZ:-$S/mod_common/og_standin} OG_SRC=${OG_SRC:-$S/opengate_7m3} PYTHONDONTWRITEBYTECODE=1 S
export O=$(mktemp -d); trap 'rm -rf "$O"' EXIT
export ZIG_LOCAL_CACHE_DIR=${ZIG_LOCAL_CACHE_DIR:-$O/zig} ZIG_GLOBAL_CACHE_DIR=${ZIG_GLOBAL_CACHE_DIR:-$O/zig}
MODS="sixk_2430:Sixk2430 opengate_7m3:OpenGate7M3 pro_422_advanced:Pro422Advanced face_120p:Face120p film_sims_3d:FilmSims3D recipe_lab:RecipeLab
      arri_curves:ArriCurves cinema_hud:CinemaHUD fn_tiles:FnTiles"
build() {
  local d=${1%%:*} f=; case $d in film_sims_3d|recipe_lab|sixk_2430) f=--no-install;; esac
  nice -n 10 "$RE_PYTHON" "$S/$d/build_$d.py" $f > "$O/b_$d" 2>&1 || { echo "BUILD FAILED: $d"; tail -5 "$O/b_$d"; }
}
tst() {
  local d=${1%%:*} n=${1##*:}
  case $d in random_users_*) nice -n 10 "$RE_PYTHON" "$S/$n" 0 40 > "$O/t_$d" 2>&1; echo $? > "$O/r_$d"; return;; esac
  cd "$S/$d" && MOD_PATH="$S/$d/build/$n.mod" nice -n 10 "$RE_PYTHON" "test_${d}_unicorn.py" > "$O/t_$d" 2>&1; echo $? > "$O/r_$d"
}
RND="random_users_4_mods:mod_common/clash_test.py random_users_opengate:opengate_7m3/random_test.py"
export -f build tst
[ "$1" = nobuild ] || printf '%s\n' $MODS | xargs -P "${JOBS:-2}" -I{} bash -c 'build {}'
printf '%s\n' $MODS $RND | xargs -P "${JOBS:-2}" -I{} bash -c 'tst {}'
for m in $MODS $RND; do
  d=${m%%:*}; n=${m##*:}; b="$S/$d/build/$n.mod"
  [ -f "$b" ] && printf '%-17s %7s B  %s  ' "$d" "$(($(wc -c < "$b")))" "$(shasum -a 256 "$b" | cut -c1-16)" || printf '%-46s  ' "$d"
  printf 'exit %s  %s\n' "$(cat "$O/r_$d")" "$(grep -E '^Ran|^OK|^FAILED|^FAIL|PASS|seeds' "$O/t_$d" | tail -2 | cut -c1-110 | tr '\n' ' ')"
done
