#!/bin/sh
# Downloads the three libraries the build uses into deps/: Dear ImGui 1.91.9b (MIT), MinHook (BSD 2-clause)
# and SDL 3.4.22 (zlib).
set -e
cd "$(dirname "$0")"; mkdir -p deps; cd deps
if [ ! -f imgui/imgui.cpp ]; then
  git clone -q --branch v1.91.9b --depth 1 https://github.com/ocornut/imgui.git imgui
fi
if [ ! -f minhook/src/hook.c ]; then
  git clone -q https://github.com/TsudaKageyu/minhook.git minhook
  git -C minhook checkout -q 6c159f4e551edaff1bc00b4dd267fa53bfabca74
fi
# SDL 3 has no ready-made static library for MinGW, so its source is built here (needs cmake and ninja): only the
# controller part of it, without sound, video and the rest.
if [ ! -f sdl3/lib/libSDL3.a ]; then
  V=3.4.22
  curl -sSL -o sdl.tar.gz https://github.com/libsdl-org/SDL/releases/download/release-$V/SDL3-$V.tar.gz
  echo "60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427  sdl.tar.gz" | sha256sum -c -
  tar xzf sdl.tar.gz && rm sdl.tar.gz
  cmake -S SDL3-$V -B SDL3-$V/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$(pwd)/sdl3" \
    -DCMAKE_TOOLCHAIN_FILE="$(pwd)/SDL3-$V/build-scripts/cmake-toolchain-mingw64-i686.cmake" \
    -DCMAKE_C_FLAGS="-mincoming-stack-boundary=2 -msse2" \
    -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST_LIBRARY=OFF -DSDL_AUDIO=OFF -DSDL_VIDEO=OFF -DSDL_GPU=OFF \
    -DSDL_RENDER=OFF -DSDL_CAMERA=OFF -DSDL_SENSOR=OFF -DSDL_DIALOG=OFF -DSDL_TRAY=OFF -DSDL_POWER=OFF
  cmake --build SDL3-$V/build && cmake --install SDL3-$V/build && rm -r SDL3-$V
fi
echo "deps ready"
