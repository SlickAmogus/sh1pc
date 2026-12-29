#!/bin/bash
# Builds the libraries the Linux download carries beside SilentHillPC:
#   libSDL2-2.0.so.0 (sdl2-compat), libSDL3.so.0, libusb-1.0.so.0, libopenal.so.1
# Run on Ubuntu 22.04, like the CI:  bash tools/build_linux_libs.sh [workdir]
# The result lands in <workdir>/out, licence texts in <workdir>/out/licenses.
#
# Needs, besides what the game itself builds with (libsdl2-dev pulls in most of
# SDL3's headers):  curl g++-12 libpipewire-0.3-dev libxtst-dev
#
# Why not Ubuntu 22.04's packages: it has no SDL3, and its OpenAL Soft (1.19.1)
# knows no PipeWire and needs libsndio.so.7, so it would not load on SteamOS.
#
# The run path is DT_RPATH, not the newer DT_RUNPATH: Steam starts its shortcuts
# with an LD_LIBRARY_PATH full of its own SDL and OpenAL, and only DT_RPATH is
# searched before that.
set -euo pipefail

SDL_VER=3.4.18
COMPAT_VER=2.32.74
USB_VER=1.0.30
AL_VER=1.25.2
REPO="$(cd "$(dirname "$0")/.." && pwd)"
W="${1:-$REPO/pc_port/build/linux_libs}"
mkdir -p "$W"
W="$(cd "$W" && pwd)"
OUT="$W/out"
PREFIX="$W/prefix"
rm -rf "$OUT" "$PREFIX" "$W"/build-*
mkdir -p "$OUT/licenses"
cd "$W"

# fetch <file> <sha256> <url>
fetch() {
    [ -f "$1" ] || { curl -fsSL --retry 4 --retry-all-errors --connect-timeout 20 \
        --max-time 120 -o "$1.part" "$3" && mv "$1.part" "$1"; }
    echo "$2  $1" | sha256sum -c -
    tar xf "$1"
}
GH=https://github.com
fetch "SDL3-$SDL_VER.tar.gz" 9c75cf16330322c217dedd2e0609f1124f1b54b8633e763467b4684d0f4334a3 \
    "$GH/libsdl-org/SDL/releases/download/release-$SDL_VER/SDL3-$SDL_VER.tar.gz"
fetch "sdl2-compat-$COMPAT_VER.tar.gz" ec68abde77e2e459c8abc4f9587b8976b5d2a657b2bfda2fb3a079b0f8924588 \
    "$GH/libsdl-org/sdl2-compat/releases/download/release-$COMPAT_VER/sdl2-compat-$COMPAT_VER.tar.gz"
fetch "libusb-$USB_VER.tar.bz2" fea36f34f9156400209595e300840767ab1a385ede1dc7ee893015aea9c6dbaf \
    "$GH/libusb/libusb/releases/download/v$USB_VER/libusb-$USB_VER.tar.bz2"
fetch "openal-soft-$AL_VER.tar.gz" fb27e5839aa11f0e5b9d33756965291fad5d6909ab928ea1f796f4a1a6877894 \
    "$GH/kcat/openal-soft/archive/refs/tags/$AL_VER.tar.gz"

CMAKE_ARGS=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX"
    -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_PREFIX_PATH="$PREFIX"
    -DCMAKE_INSTALL_RPATH='$ORIGIN' -DCMAKE_SHARED_LINKER_FLAGS=-Wl,--disable-new-dtags)

# OpenAL Soft depends on none of the others, so it builds beside them. It does
# not compile with the default GCC 11. Ubuntu 22.04's own libstdc++ is GCC 12's,
# so this asks nothing newer of the player's system.
{
    cmake -S "openal-soft-$AL_VER" -B build-openal "${CMAKE_ARGS[@]}" \
        -DCMAKE_CXX_COMPILER=g++-12 \
        -DALSOFT_UTILS=OFF -DALSOFT_EXAMPLES=OFF -DALSOFT_BACKEND_SNDIO=OFF \
        -DALSOFT_REQUIRE_PIPEWIRE=ON -DALSOFT_REQUIRE_PULSEAUDIO=ON -DALSOFT_REQUIRE_ALSA=ON &&
        cmake --build build-openal --target install
} > openal.log 2>&1 &
OPENAL_PID=$!

mkdir build-usb
(cd build-usb && "../libusb-$USB_VER/configure" -q --prefix="$PREFIX" --disable-static &&
    make -s -j"$(nproc)" install)

cmake -S "SDL3-$SDL_VER" -B build-sdl3 "${CMAKE_ARGS[@]}" \
    -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_TEST_LIBRARY=OFF \
    -DSDL_HIDAPI_LIBUSB=ON -DSDL_HIDAPI_LIBUSB_SHARED=ON \
    -DLibUSB_LIBRARY="$PREFIX/lib/libusb-1.0.so" \
    -DLibUSB_INCLUDE_PATH="$PREFIX/include/libusb-1.0"
# SDL leaves a feature out without an error when its headers are missing.
for def in SDL_VIDEO_DRIVER_X11_DYNAMIC SDL_VIDEO_DRIVER_X11_XRANDR \
    SDL_VIDEO_DRIVER_X11_XINPUT2 SDL_VIDEO_DRIVER_X11_XTEST \
    SDL_VIDEO_DRIVER_WAYLAND_DYNAMIC SDL_VIDEO_DRIVER_WAYLAND_DYNAMIC_LIBDECOR \
    SDL_AUDIO_DRIVER_PIPEWIRE_DYNAMIC SDL_AUDIO_DRIVER_PULSEAUDIO_DYNAMIC \
    SDL_AUDIO_DRIVER_ALSA_DYNAMIC SDL_UDEV_DYNAMIC SDL_LIBUSB_DYNAMIC \
    HAVE_DBUS_DBUS_H HAVE_IBUS_IBUS_H; do
    grep -q "^#define $def\b" build-sdl3/include-config-release/build_config/SDL_build_config.h \
        || { echo "SDL3 was configured without $def; a -dev package is missing" >&2; exit 1; }
done
cmake --build build-sdl3 --target install

cmake -S "sdl2-compat-$COMPAT_VER" -B build-sdl2 "${CMAKE_ARGS[@]}" -DSDL2COMPAT_TESTS=OFF
cmake --build build-sdl2 --target install

wait "$OPENAL_PID" || { cat openal.log; echo "OpenAL Soft did not build" >&2; exit 1; }

for so in libSDL2-2.0.so.0 libSDL3.so.0 libusb-1.0.so.0 libopenal.so.1; do
    cp -L "$PREFIX/lib/$so" "$OUT/$so"
    strip --strip-unneeded "$OUT/$so"
    # Everything else has to be opened at run time, or the download is back to
    # not starting where that library is missing.
    if objdump -p "$OUT/$so" | awk '$1 == "NEEDED" { print $2 }' |
        grep -vE '^(libc|libm|libdl|libpthread|librt|libgcc_s|libstdc\+\+|ld-linux-x86-64|libudev)\.so'; then
        echo "$so links the libraries above directly" >&2; exit 1
    fi
done

cp "SDL3-$SDL_VER/LICENSE.txt" "$OUT/licenses/LICENSE-SDL3.txt"
cp "sdl2-compat-$COMPAT_VER/LICENSE.txt" "$OUT/licenses/LICENSE-sdl2-compat.txt"
{
    printf 'libusb %s, unmodified. Source: %s\n\n' "$USB_VER" \
        "$GH/libusb/libusb/releases/tag/v$USB_VER"
    cat "libusb-$USB_VER/COPYING"
} > "$OUT/licenses/LICENSE-libusb.txt"
{
    printf 'OpenAL Soft %s, unmodified. Source: %s\n' "$AL_VER" \
        "$GH/kcat/openal-soft/releases/tag/$AL_VER"
    for f in COPYING BSD-3Clause LICENSE-pffft fmt-*/LICENSE gsl/LICENSE; do
        printf '\n----------------------------------------\n\n'
        # Unquoted on purpose: fmt's folder carries its version.
        cat "openal-soft-$AL_VER"/$f
    done
} > "$OUT/licenses/LICENSE-openal-soft.txt"

ls -l "$OUT"
echo "Built SDL $SDL_VER, sdl2-compat $COMPAT_VER, libusb $USB_VER, OpenAL Soft $AL_VER"
