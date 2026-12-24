#!/bin/sh
# Builds PowerArmorVoice.dll. Needs MinGW-w64 for 32-bit Windows (i686-w64-mingw32-g++).
set -e
i686-w64-mingw32-g++ -std=c++11 -O2 -Wall -Wextra -msse2 -mfpmath=sse -ffp-contract=off -mstackrealign \
    -fno-exceptions -fno-rtti -shared -static -s -o PowerArmorVoice.dll plugin.cpp PowerArmorVoice.def \
    -Wl,--dynamicbase -Wl,--nxcompat
