#!/usr/bin/env sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
if [ "$(id -u)" -eq 0 ]; then
    SHARE_DIR="/usr/local/share"
else
    SHARE_DIR="${XDG_DATA_HOME:-$HOME/.local/share}"
fi

mkdir -p "$SHARE_DIR/thumbnailers" "$SHARE_DIR/mime/packages"
cp "$SCRIPT_DIR/frame3d.thumbnailer" "$SHARE_DIR/thumbnailers/frame3d.thumbnailer"
cp "$SCRIPT_DIR/frame3d-mime.xml" "$SHARE_DIR/mime/packages/frame3d.xml"

if command -v update-mime-database >/dev/null 2>&1; then
    update-mime-database "$SHARE_DIR/mime"
fi

echo "Installed Frame3D thumbnailer into $SHARE_DIR"
echo "Clear failed thumbnails with: rm -rf ~/.cache/thumbnails/fail"
