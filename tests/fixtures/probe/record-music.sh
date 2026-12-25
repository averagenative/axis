#!/bin/sh
# record-music.sh - generates short tones with the tags of music files and
# records what the probe's ffprobe call prints for them (add-music-module,
# stage 1c: the values of an audio file's tags).
# SPDX-License-Identifier: AGPL-3.0-or-later
#
#   sh tests/fixtures/probe/record-music.sh OUTDIR WORKDIR
#
# OUTDIR gets NAME.json for each file, as record.sh writes them, and
# VERSION with the first line of `ffprobe -version`; WORKDIR holds the
# generated files and should be a new directory.  The call below must be
# kept the same as record.sh's record(), which is axis_probe_build_argv()'s.
# Every artist, album, title and id is made up: an id is a UUID of the
# tests' patterns, an ISRC starts with XX, which is no country's code.
#
# What ffmpeg cannot write: an MP4 freeform atom ("----:com.apple.iTunes:")
# and an ID3 UFID frame.  The MP4 file here has the atoms ffmpeg writes;
# ffprobe does not print a UFID frame at all.

set -eu

out=${1:?output directory}
work=${2:?work directory}
ffmpeg=${FFMPEG:-ffmpeg}
ffprobe=${FFPROBE:-ffprobe}

mkdir -p "$out" "$work"
"$ffprobe" -version | head -n 1 > "$out/VERSION"

WL="matroska,webm,mov,mp4,m4a,3gp,3g2,mj2,avi,mpegts,mpegtsraw,mpeg,mpegvideo,asf,asf_o,flv,ogg,flac,mp3,wav,w64,aiff,aac,ac3,eac3,ac4,dts,dtshd,truehd,mlp,ape,wv,tta,tak,caf,amr"

A="-f lavfi -i sine=frequency=440:duration=1"

R1=c7000000-0000-4000-8000-000000000001
G1=b7000000-0000-4000-8000-000000000001
A1=a7000000-0000-4000-8000-000000000011
A2=a7000000-0000-4000-8000-000000000012
E1=e7000000-0000-4000-8000-000000000004
D1=d7100000-0000-4000-8000-000000000004

gen() {
	name=$1
	shift
	"$ffmpeg" -v error -y "$@" "$work/$name"
}

record() {
	"$ffprobe" -v error -hide_banner -protocol_whitelist fd -format_whitelist "$WL" -fd 3 -threads 1 \
		-print_format json -show_error -show_format -show_streams -show_chapters -i fd: \
		3< "$work/$1" > "$out/$2.json" || true
}

# 1. MP3 with ID3v2.3, as MusicBrainz's tagger writes it for players: TRCK
# and TPOS with their totals, the ids in TXXX frames (two artists' ids in
# one), TSRC, the year and the original year.
gen music-id3v23.mp3 $A -c:a libmp3lame -b:a 128k -id3v2_version 3 \
	-metadata title="Example Light" -metadata artist="Ann Example feat. Bo Sample" \
	-metadata album="Copperfen Nights" -metadata album_artist="Ann Example" \
	-metadata track=4/9 -metadata disc=1/2 -metadata date=2019 -metadata TSRC=XX0001900004 \
	-metadata "MusicBrainz Album Id=$R1" -metadata "MusicBrainz Release Group Id=$G1" \
	-metadata "MusicBrainz Artist Id=$A1; $A2" -metadata "MusicBrainz Album Artist Id=$A1" \
	-metadata "MusicBrainz Release Track Id=$D1" -metadata "originalyear=2019"
record music-id3v23.mp3 music-id3v23-mp3

# 2. FLAC with Vorbis comments: the numbers and their totals in comments of
# their own, every id, an ISRC with hyphens, the date and the original date.
gen music-vorbis.flac $A -c:a flac \
	-metadata TITLE="Example Light" -metadata ARTIST="Ann Example" -metadata ALBUM="Copperfen Nights" \
	-metadata ALBUMARTIST="Ann Example" -metadata TRACKNUMBER=4 -metadata TRACKTOTAL=9 \
	-metadata DISCNUMBER=1 -metadata TOTALDISCS=2 -metadata DATE=2019-05-03 -metadata ORIGINALDATE=2019-04-12 \
	-metadata ISRC=XX-000-19-00004 -metadata MUSICBRAINZ_ALBUMID=$R1 -metadata MUSICBRAINZ_RELEASEGROUPID=$G1 \
	-metadata MUSICBRAINZ_TRACKID=$E1 -metadata MUSICBRAINZ_RELEASETRACKID=$D1 \
	-metadata MUSICBRAINZ_ARTISTID=$A1 -metadata MUSICBRAINZ_ALBUMARTISTID=$A1
record music-vorbis.flac music-vorbis-flac

# 3. FLAC whose values break the bounds: an album of 5,000 bytes, a track
# number that is no number, a release id that is not a UUID, a date of
# another form; its title and artist are kept.
long=$(printf '%5000s' '' | tr ' ' 'x')
gen music-bounds.flac $A -c:a flac \
	-metadata TITLE="Example Light" -metadata ARTIST="Ann Example" -metadata ALBUM="$long" \
	-metadata TRACKNUMBER=abc -metadata DISCNUMBER=1/two -metadata MUSICBRAINZ_ALBUMID=not-an-id \
	-metadata MUSICBRAINZ_RELEASEGROUPID=$G1 -metadata DATE="April 2019" -metadata ISRC=XX00019
record music-bounds.flac music-bounds-flac

# 4. Opus in Ogg, whose comments ffprobe gives with the audio stream.
gen music-stream-tags.opus $A -c:a libopus -b:a 64k \
	-metadata TITLE="Saltmere Road" -metadata TRACKNUMBER=03/12 -metadata MUSICBRAINZ_ALBUMID=$R1
record music-stream-tags.opus music-stream-tags-opus

# 5. AAC in M4A with the atoms ffmpeg writes: trkn and disk with totals.
gen music-atoms.m4a $A -c:a aac -b:a 96k \
	-metadata title="Example Light" -metadata artist="Ann Example" -metadata album="Copperfen Nights" \
	-metadata album_artist="Ann Example" -metadata track=4/9 -metadata disc=1/2 -metadata date=2019
record music-atoms.m4a music-atoms-m4a

echo "recorded in $out"
