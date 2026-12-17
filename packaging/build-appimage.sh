#!/usr/bin/env bash
# Build a portable TSBoss AppImage.
# Downloads linuxdeploy + the Qt plugin into packaging/tools/ on first run,
# builds & installs TSBoss into an AppDir, then bundles everything.
#
# Build on the OLDEST system the AppImage should run on, with Qt from qt.io:
# it cannot start on a system older than the one it was built on. 1.5.1 was
# built on Ubuntu 22.04 with Qt 6.8.3 (CMAKE_PREFIX_PATH=<Qt>/6.8.3/gcc_64).
# From that Qt remove the database plugins the app does not use, or linuxdeploy
# stops on the libraries they need: in plugins/sqldrivers all but libqsqlite.so,
# and their lib/cmake/Qt6Sql/Qt6Q{Mimer,MYSQL,ODBC,PSQL}* files.
set -euo pipefail

PROJECT_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TOOLS="$PROJECT_ROOT/packaging/tools"
BUILD="$PROJECT_ROOT/build-appimage"
APPDIR="$BUILD/AppDir"
ARCH="$(uname -m)"

mkdir -p "$TOOLS"

fetch() { # url dest
    if [ ! -x "$2" ]; then
        echo ">> downloading $(basename "$2")"
        curl -L --fail -o "$2" "$1"
        chmod +x "$2"
    fi
}

LD="$TOOLS/linuxdeploy-${ARCH}.AppImage"
LDQT="$TOOLS/linuxdeploy-plugin-qt-${ARCH}.AppImage"
fetch "https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-${ARCH}.AppImage" "$LD"
fetch "https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/continuous/linuxdeploy-plugin-qt-${ARCH}.AppImage" "$LDQT"

# Configure + build + install into AppDir
# LEGACY links libGL, which every desktop has; the default also asks for
# libOpenGL.so.0, which Ubuntu does not install unless something needs it.
cmake -S "$PROJECT_ROOT" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
    -DOpenGL_GL_PREFERENCE=LEGACY
cmake --build "$BUILD" --parallel
rm -rf "$APPDIR"
DESTDIR="$APPDIR" cmake --install "$BUILD"

# The Educate button opens this page from a Resources folder next to the program.
# Name each file: the source folder also holds working files that must not ship.
mkdir -p "$APPDIR/usr/bin/Resources"
cp "$PROJECT_ROOT/Resources/Thiele-Small Report (interactive).html" "$APPDIR/usr/bin/Resources/"

# Bundle Qt + dependencies and emit the AppImage
export QML_SOURCES_PATHS=""   # no QML in this app
export PATH="$TOOLS:$PATH"
cd "$BUILD"
OUTPUT="TSBoss-${ARCH}.AppImage" \
"$LD" --appdir "$APPDIR" \
    --plugin qt \
    --output appimage

echo
echo ">> done: $BUILD/TSBoss-${ARCH}.AppImage"
