#!/usr/bin/env bash
# Builds the core's two dependencies from source, static and position
# independent, into one prefix: zlib 1.3.1 and HDF5 2.2.0. Packages link
# them into the core so that it cannot meet another HDF5 in the same process
# (an h5py's, a host program's); see tests/two_hdf5_linux.sh.
#
#   bash tools/build_deps.sh PREFIX [DOWNLOAD_DIR]
#
# then configure the core with
#   -DGAMUT_STATIC_HDF5=ON -DHDF5_ROOT=PREFIX -DZLIB_ROOT=PREFIX
#
# Needs cmake 3.26 or later (HDF5 2 does) and a C compiler; uses Ninja when present.
# Sources are checked against their published SHA-256 before use.
# licenses/ holds their licence texts, which a new version may change.
set -euo pipefail

prefix=${1:?usage: build_deps.sh PREFIX [DOWNLOAD_DIR]}
downloads=${2:-$prefix/src}
mkdir -p "$prefix" "$downloads"
# Absolute paths; on Windows (Git Bash) in the C:/... form CMake expects.
prefix=$(cd "$prefix" && { pwd -W 2>/dev/null || pwd; })
downloads=$(cd "$downloads" && { pwd -W 2>/dev/null || pwd; })
jobs=${GAMUT_BUILD_JOBS:-2}

generator=()
if command -v ninja > /dev/null 2>&1 && [ "${OS:-}" != "Windows_NT" ]; then
  generator=(-G Ninja)
fi
# On Windows the C runtime is linked statically into everything, so the
# core's DLL needs no Visual C++ redistributable (MATLAB and Julia load it
# too, without Python's copy of the runtime).
runtime=()
if [ "${OS:-}" = "Windows_NT" ]; then
  runtime=(-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded -DCMAKE_POLICY_DEFAULT_CMP0091=NEW)
fi

fetch() {  # url, file, sha256
  local url=$1 file=$downloads/$2 sum=$3
  [ -f "$file" ] || curl -sSfL -o "$file" "$url"
  local have
  if command -v sha256sum > /dev/null 2>&1; then
    have=$(sha256sum "$file" | cut -d' ' -f1)
  else
    have=$(shasum -a 256 "$file" | cut -d' ' -f1)
  fi
  if [ "$have" != "$sum" ]; then
    echo "build_deps: $2 has SHA-256 $have, expected $sum" >&2
    exit 1
  fi
  # Relative names: GNU tar reads "C:/..." as a remote host on Windows.
  (cd "$downloads" && tar -xzf "$2")
}

build() {  # source dir, build dir, cmake arguments...
  local src=$1 bin=$2
  shift 2
  cmake -S "$src" -B "$bin" ${generator[@]+"${generator[@]}"} ${runtime[@]+"${runtime[@]}"} \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_POSITION_INDEPENDENT_CODE=ON "$@"
  cmake --build "$bin" --config Release --parallel "$jobs"
  cmake --install "$bin" --config Release
}

correct() {  # file of HDF5's src/, lines to change, old text, new text
  local file=$downloads/hdf5-2.2.0/src/$1
  if [ "$(grep -c "$3" "$file")" != "$2" ]; then
    echo "build_deps: the text to correct in $file is not there" >&2
    exit 1
  fi
  sed "s/$3/$4/" "$file" > "$file.new"
  mv "$file.new" "$file"
}

if [ ! -f "$prefix/.zlib-1.3.1" ]; then
  fetch https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz \
        zlib-1.3.1.tar.gz 9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23
  build "$downloads/zlib-1.3.1" "$downloads/zlib-build"
  # zlib 1.3.1 always builds a shared library too; only the static one stays.
  rm -f "$prefix"/lib/libz.so* "$prefix"/lib/libz.*.dylib "$prefix"/lib/libz.dylib \
        "$prefix"/lib/zlib.lib "$prefix"/bin/zlib*.dll
  touch "$prefix/.zlib-1.3.1"
fi
zlib_lib=$prefix/lib/libz.a
[ -f "$zlib_lib" ] || zlib_lib=$prefix/lib/zlibstatic.lib

# HDF5_USE_GNU_DIRS=OFF installs into lib/ on every system, as zlib does
# (HDF5 2 would otherwise choose lib64/ on some Linux systems).
if [ ! -f "$prefix/.hdf5-2.2.0-corrected" ]; then
  fetch https://github.com/HDFGroup/hdf5/releases/download/2.2.0/hdf5-2.2.0.tar.gz \
        hdf5-2.2.0.tar.gz 1a1ab8209b35586fbc1aa279ba76d102130b95badcb20ca329587219112d8c16
  # Two faults of HDF5 2.2.0 that a damaged file meets, corrected until a
  # release does so: an object of a global heap shorter than its own header is
  # read for ever, and a node of an index is read past its end when it is said
  # to hold more records than fit. Both are refused as other damage there is.
  correct H5HGcache.c 1 'if (H5_IS_BUFFER_OVERFLOW(begin, need, p_end))' \
          'if (need < H5HG_SIZEOF_OBJHDR(f) || H5_IS_BUFFER_OVERFLOW(begin, need, p_end))'
  correct H5B2cache.c 2 'if (H5F_get_checksums(image, chk_size, ' \
          'if (chk_size > len || H5F_get_checksums(image, chk_size, '
  build "$downloads/hdf5-2.2.0" "$downloads/hdf5-2.2.0-build" \
        -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=OFF -DHDF5_BUILD_TOOLS=OFF \
        -DHDF5_BUILD_EXAMPLES=OFF -DHDF5_BUILD_CPP_LIB=OFF -DHDF5_BUILD_FORTRAN=OFF \
        -DHDF5_BUILD_JAVA=OFF -DHDF5_BUILD_HL_LIB=ON -DHDF5_ENABLE_ZLIB_SUPPORT=ON \
        -DHDF5_ENABLE_SZIP_SUPPORT=OFF -DHDF5_USE_GNU_DIRS=OFF -DZLIB_INCLUDE_DIR="$prefix/include" \
        -DZLIB_LIBRARY="$zlib_lib"
  touch "$prefix/.hdf5-2.2.0-corrected"
fi
echo "build_deps: zlib 1.3.1 and HDF5 2.2.0 (static) in $prefix"
