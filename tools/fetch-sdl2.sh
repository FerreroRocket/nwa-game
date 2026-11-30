#!/bin/sh
# Download the official SDL2 MinGW development package into third_party/.
# Only needed on Windows; on Linux/macOS install SDL2 with your package
# manager (libsdl2-dev / brew install sdl2) and the Makefile uses sdl2-config.
set -eu

VERSION=2.32.10
SHA256=83a5d74012311edc3c0d40ea6faecbe57ad692aa033fa5dc273cc937e3938ff2
URL="https://github.com/libsdl-org/SDL/releases/download/release-$VERSION/SDL2-devel-$VERSION-mingw.tar.gz"

ROOT=$(cd "$(dirname "$0")/.." && pwd)
DEST="$ROOT/third_party/SDL2"
STAMP="$DEST/.version"

if [ -f "$STAMP" ] && [ "$(cat "$STAMP")" = "$VERSION" ]; then
  exit 0
fi

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

echo "FETCH   SDL2 $VERSION (mingw)"
curl -sSfL -o "$TMP/sdl.tgz" "$URL"
echo "$SHA256  $TMP/sdl.tgz" | sha256sum -c --status || {
  echo "SDL2 download checksum mismatch" >&2
  exit 1
}

rm -rf "$DEST"
mkdir -p "$DEST"
tar -xzf "$TMP/sdl.tgz" -C "$TMP"
cp -R "$TMP/SDL2-$VERSION/x86_64-w64-mingw32/." "$DEST/"
cp "$TMP/SDL2-$VERSION/LICENSE.txt" "$DEST/LICENSE.txt"
echo "$VERSION" > "$STAMP"
