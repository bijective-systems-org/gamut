#!/usr/bin/env bash
# A customer build with the files in a release archive. Run from the checkout.
set -euo pipefail
core=${1:?usage: check_core.sh CORE}
: "${RUNNER_TEMP:?set RUNNER_TEMP to a scratch directory}"
mkdir "$RUNNER_TEMP/consumer"
work=$(cd "$RUNNER_TEMP/consumer" && { pwd -W 2>/dev/null || pwd; })
exe=
case $(uname -s) in
  MINGW*|MSYS*|CYGWIN*)
    exe=.exe
    7z x "dist/$core.zip" "-o$work" >/dev/null
    bindir=$(cygpath -u "$work")/$core/bin
    export PATH="$bindir:$PATH"
    ;;
  *) tar -xzf "dist/$core.tar.gz" -C "$work" ;;
esac
prefix=$work/$core
cp examples/c/one_mesh.c examples/cpp/one_mesh.cpp formats/gamut2/examples/receiver.cpp \
   formats/gamut2/examples/identify.c "$work/"
cat > "$work/CMakeLists.txt" <<'CMAKE'
cmake_minimum_required(VERSION 3.16)
project(consumer LANGUAGES C CXX)
find_package(gamut 3.0 REQUIRED COMPONENTS exchange CONFIG PATHS "${CMAKE_PREFIX_PATH}" NO_DEFAULT_PATH)
add_executable(one_mesh one_mesh.cpp)
add_executable(one_mesh_c one_mesh.c)
if(UNIX)
  target_link_libraries(one_mesh_c PRIVATE m)
endif()
add_executable(receiver receiver.cpp)
add_executable(identify identify.c)
foreach(target IN ITEMS one_mesh one_mesh_c receiver identify)
  target_link_libraries(${target} PRIVATE gamut::gamut)
endforeach()
CMAKE
cmake -S "$work" -B "$work/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$prefix"
cmake --build "$work/build" --config Release -j2
programs=$work/build
[ -d "$programs/Release" ] && programs=$programs/Release   # a multi-config generator
cd "$work"
"$programs/one_mesh$exe"
# Both examples write cylinder.gamut. Only the original C calls write gamut/1.
mkdir legacy
(cd legacy && "$programs/one_mesh_c$exe")
"$prefix/bin/exchange_migrate$exe" lift legacy/cylinder.gamut cylinder.nc cylinder-1
"$programs/receiver$exe" duct
identify() {
  local report
  report=$("$programs/identify$exe" "$1" | tr -d '\r')
  printf '%s\n' "$report"
  test "${report%%$'\n'*}" = "$2"
}
identify legacy/cylinder.gamut "gamut/1 data file. Use gamut_open."
identify cylinder.gamut "gamut/2 study or prediction. Use gamut_exchange_open."
identify cylinder.nc "gamut/2 study or prediction. Use gamut_exchange_open."
identify duct/model.nc "gamut/2 model contract. Use gamut_exchange_open_contract."
identify duct/prediction.nc "gamut/2 study or prediction. Use gamut_exchange_open."
