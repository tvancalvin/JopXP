#!/usr/bin/env bash
# Build JopXP as a 32-bit Windows executable (Windows XP / Vista / 7 compatible).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

CC="${CC:-i686-w64-mingw32-gcc}"
CXX="${CXX:-i686-w64-mingw32-g++}"
RC="${RC:-i686-w64-mingw32-windres}"
OBJ=build/obj
mkdir -p "$OBJ" dist

CFLAGS="-O2 -DUNICODE -D_UNICODE -DWINVER=0x0501 -D_WIN32_WINNT=0x0501 -DNTDDI_VERSION=0x05010000"
CXXFLAGS="$CFLAGS -std=gnu++17 -Wno-write-strings -Wall -Wextra -Wno-missing-field-initializers"
SQLITE_FLAGS="-O2 -DSQLITE_THREADSAFE=1 -DSQLITE_OS_WIN=1 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_DQS=0 -DSQLITE_ENABLE_FTS5 -DSQLITE_DEFAULT_MEMSTATUS=0 -DSQLITE_MAX_EXPR_DEPTH=0 -DSQLITE_USE_ALLOCA=1 -w"

compile_c() { # src obj [flags...]
    local src="$1" out="$2"; shift 2
    if [ ! -f "$out" ] || [ "$src" -nt "$out" ] || [ -n "${FORCE_REBUILD:-}" ]; then
        echo "CC  $src"
        "$CC" "$@" -c "$src" -o "$out"
    fi
}
compile_cxx() {
    local src="$1" out="$2"
    # Rebuild when the source or any header is newer than the object.
    # The project is small, so a conservative header check is cheaper to
    # maintain than generating per-file dependency lists.
    if [ ! -f "$out" ] || [ "$src" -nt "$out" ] || [ -n "${FORCE_REBUILD:-}" ] ||
       [ -n "$(find src -type f -name '*.h' -newer "$out" -print -quit)" ]; then
        echo "CXX $src"
        "$CXX" $CXXFLAGS -Isrc -c "$src" -o "$out"
    fi
}

compile_c third_party/sqlite/sqlite3.c "$OBJ/sqlite3.o" $SQLITE_FLAGS
compile_c third_party/md4c/md4c.c "$OBJ/md4c.o" -O2 -Ithird_party/md4c
compile_c third_party/md4c/md4c-html.c "$OBJ/md4c-html.o" -O2 -Ithird_party/md4c
compile_c third_party/md4c/entity.c "$OBJ/entity.o" -O2 -Ithird_party/md4c
# Core objects (portable, no Windows UI headers).
for f in util db markdown json crypto sync interop i18n; do
    compile_cxx "src/core/$f.cpp" "$OBJ/$f.o"
done
# Platform objects (Win32 services used by the core and UI).
for f in util_win32 http_winhttp printpdf folder_dialog; do
    compile_cxx "src/platform/win32/$f.cpp" "$OBJ/$f.o"
done
# UI objects (Win32 application layer).
for f in ui dialogs main; do
    compile_cxx "src/ui/win32/$f.cpp" "$OBJ/$f.o"
done
if [ ! -f "$OBJ/app.o" ] || [ resources/app.rc -nt "$OBJ/app.o" ] || [ resources/app.ico -nt "$OBJ/app.o" ] || [ resources/app.manifest -nt "$OBJ/app.o" ]; then
    echo "RC  resources/app.rc"
    "$RC" -I. resources/app.rc -o "$OBJ/app.o"
fi

echo "LINK dist/JopXP.exe"
"$CXX" -O2 -mwindows -municode -static -static-libgcc -static-libstdc++ \
    -Wl,--major-subsystem-version,5,--minor-subsystem-version,1 \
    -Wl,--major-os-version,5,--minor-os-version,1 \
    -o dist/JopXP.exe \
    "$OBJ/main.o" "$OBJ/ui.o" "$OBJ/dialogs.o" \
    "$OBJ/util.o" "$OBJ/db.o" "$OBJ/markdown.o" "$OBJ/json.o" "$OBJ/crypto.o" "$OBJ/sync.o" "$OBJ/interop.o" "$OBJ/i18n.o" \
    "$OBJ/util_win32.o" "$OBJ/http_winhttp.o" "$OBJ/printpdf.o" "$OBJ/folder_dialog.o" \
    "$OBJ/sqlite3.o" "$OBJ/md4c.o" "$OBJ/md4c-html.o" "$OBJ/entity.o" "$OBJ/app.o" \
    -lcomctl32 -lcomdlg32 -lshell32 -lshlwapi -lole32 -luuid -lgdiplus -lwinhttp -ladvapi32 -lcrypt32 -lgdi32 -luser32 -lwinmm -lkernel32
mkdir -p dist/lang
cp -f lang/*.ini dist/lang/
file dist/JopXP.exe
ls -la dist/JopXP.exe
if [ -f help/JopXP.chm ]; then cp -f help/JopXP.chm dist/JopXP.chm; fi
