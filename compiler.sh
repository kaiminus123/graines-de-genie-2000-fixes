#!/bin/sh
# Compile src/ddraw.cpp vers jeu/ddraw.dll (32 bits).
# Usage : W64=<dossier w64devkit x86>/bin sh compiler.sh
# Test  : OPTIONS=-DTEST_BLOCAGE SORTIE=test.dll ... sh compiler.sh   (simule un son cale)
set -e
cd "$(dirname "$0")"
[ -n "$W64" ] && PATH="$W64:$PATH"
g++ -O2 -Wall -Wextra $OPTIONS -shared -static -s -Wl,--no-insert-timestamp \
    -o "${SORTIE:-jeu/ddraw.dll}" src/ddraw.cpp src/ddraw.def -ldxguid -lgdi32 -lwinmm -luser32
