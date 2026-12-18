#!/bin/sh
set -eu
# Copyright 2019 Casper Meijn <casper@meijn.net>
# SPDX-License-Identifier: CC0-1.0
#
# Regenerates the PNG and ICO files from ApplicationIcon.svg.
# Needs Inkscape 1.x; the Windows .ico also needs ImageMagick ("magick").

generate_application_icon() {
  SIZE=$1
  inkscape ApplicationIcon.svg --export-type=png --export-filename="ApplicationIcon-$SIZE.png" --export-width="$SIZE"
}

for size in 16 22 24 32 48 64 128 256; do
  generate_application_icon "$size"
done

# Windows icon (embedded by windows/onvifviewer.rc). Every size is rendered
# from the SVG rather than scaled down from 256 px, so small sizes stay sharp.
if command -v magick >/dev/null 2>&1; then
  magick ApplicationIcon-16.png ApplicationIcon-24.png ApplicationIcon-32.png ApplicationIcon-48.png \
         ApplicationIcon-64.png ApplicationIcon-128.png ApplicationIcon-256.png ApplicationIcon.ico
else
  echo "ImageMagick not found: ApplicationIcon.ico was not regenerated" >&2
fi

generate_android_icon() {
  SIZE=$1
  DENSITY=$2
  inkscape ApplicationIcon.svg --export-type=png --export-filename="../android/res/drawable-$DENSITY/icon.png" --export-width="$SIZE"
}

generate_android_icon 48 mdpi
generate_android_icon 72 hdpi
generate_android_icon 96 xhdpi
generate_android_icon 144 xxhdpi
generate_android_icon 192 xxxhdpi

generate_android_splash() {
  SIZE=$1
  DENSITY=$2
  inkscape ApplicationIcon.svg --export-type=png --export-filename="../android/res/drawable-$DENSITY/onvifviewer_splash.png" --export-width="$SIZE" --export-background="#2C7C90"
}

generate_android_splash 200 mdpi
generate_android_splash 300 hdpi
generate_android_splash 400 xhdpi
generate_android_splash 600 xxhdpi
generate_android_splash 800 xxxhdpi
