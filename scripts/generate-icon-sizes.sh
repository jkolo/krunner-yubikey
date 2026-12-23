#!/bin/bash
# Make the icons in icons/hicolor from the pictures in icons/source, with ImageMagick 7.
# Run it after a picture has changed and commit the result.

set -euo pipefail
cd "$(dirname "$0")/../icons"

for picture in source/*.png; do
    for size in 16 22 32 48 64 128 256; do
        icon="hicolor/${size}x$size/devices/${picture##*/}"
        mkdir -p "${icon%/*}"
        magick "$picture" -resize "${size}x$size" -quality 95 -strip "$icon"
    done
done
