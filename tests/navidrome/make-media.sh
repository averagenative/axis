#!/bin/sh
# make-media.sh - generate the small music tree the Navidrome check uses
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: tests/navidrome/make-media.sh DIR
#
# Writes two short tones as FLAC files under DIR/music with ffmpeg's test
# sources (no real music, nothing downloaded), tagged so that Navidrome
# files them without looking anything up:
#
#   music/Test Artist/Test Album (2024)/01 Test Tone.flac
#   music/Test Artist/Test Album (2024)/02 Test Tone Two.flac
#
# The tree is the user's own and no one else may write to it: a rootless
# podman runs the container's root as this user, and a rootful docker's root
# needs no permission.  The check adds its albums inside the mounted folder
# itself (a file made elsewhere and moved in keeps a label that SELinux does
# not let the container read).

set -eu

if [ $# -ne 1 ]; then
	echo "usage: $0 DIR" >&2
	exit 2
fi
dir=$1
album="$dir/music/Test Artist/Test Album (2024)"
ff="ffmpeg -hide_banner -loglevel error -y"

mkdir -p "$album"
$ff -f lavfi -i sine=frequency=440:duration=6 \
	-metadata artist="Test Artist" -metadata album="Test Album" -metadata title="Test Tone" \
	-metadata track=1 -metadata date=2024 "$album/01 Test Tone.flac"
$ff -f lavfi -i sine=frequency=660:duration=6 \
	-metadata artist="Test Artist" -metadata album="Test Album" -metadata title="Test Tone Two" \
	-metadata track=2 -metadata date=2024 "$album/02 Test Tone Two.flac"
