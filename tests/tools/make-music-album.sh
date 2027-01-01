#!/bin/sh
# make-music-album.sh - makes a made-up album of silent tracks with ffmpeg,
# with the tags a test needs (add-music-module, stage 1c, task 3.13)
# SPDX-License-Identifier: AGPL-3.0-or-later
#
#   sh tests/tools/make-music-album.sh [options] DIR TRACK...
#
# Each TRACK is NUMBER:SECONDS:TITLE, written to DIR as "NN - TITLE.EXT":
# SECONDS of silence at 8 kHz, mono, which every codec below makes small
# and fast.  Options, before DIR:
#
#   -f FORMAT   flac (the default), mp3, mp3-160, mp3-320, m4a, ogg, opus or
#               opus-96 (mp3-160, mp3-320 and opus-96 at a constant rate of
#               160, 320 and 96 kbit/s, mp3-160 and mp3-320 at the 22.05
#               and 44.1 kHz those rates need)
#   -e EXT      the files' extension instead of the format's (a name that
#               claims what the stream is not)
#   -a ARTIST   the artist and album artist tags
#   -A ALBUM    the album tag
#   -g ID       the MusicBrainz release group id tag
#   -R ID       the MusicBrainz release id tag (stage 4)
#   -t TITLE    the title tag of every track instead of its own (a file
#               whose tags hold what the test makes up, such as a newline)
#   -r PREFIX   the MusicBrainz recording id of track N is PREFIX followed
#               by N in 12 digits (the stand-in's e1000000-0000-4000-8000-)
#   -d DISC     the disc number tag
#   -T TOTAL    the track number tag says "N of TOTAL" (stage 4)
#   -b ARTIST   the album artist tag instead of -a's (a compilation's
#               "Various Artists", stage 4)
#   -y YEAR     the date tag
#   -n          no tags at all: a file is known by its name only
#   -N          no track number: neither a track tag nor a number in the
#               file's name, which is "TITLE.EXT" (stage 4)
#
# Every value is made up by the test that asks for it; the tones are
# silence, so no file holds music of anyone's.  The tests run it with the
# ffmpeg of FFMPEG, or the one on PATH, and skip without one.

set -eu

ffmpeg=${FFMPEG:-ffmpeg}
format=flac
ext=
artist=
album=
group=
release=
fixed_title=
recording=
disc=
total=
album_artist=
year=
tags=yes
numbered=yes

while getopts f:e:a:A:g:R:t:r:d:T:b:y:nN opt; do
	case $opt in
	f) format=$OPTARG ;;
	e) ext=$OPTARG ;;
	a) artist=$OPTARG ;;
	A) album=$OPTARG ;;
	g) group=$OPTARG ;;
	R) release=$OPTARG ;;
	t) fixed_title=$OPTARG ;;
	r) recording=$OPTARG ;;
	d) disc=$OPTARG ;;
	T) total=$OPTARG ;;
	b) album_artist=$OPTARG ;;
	y) year=$OPTARG ;;
	n) tags=no ;;
	N) numbered=no ;;
	*) echo "usage: $0 [-f format] [-e ext] [-a artist] [-A album] [-g id] [-R id] [-t title] [-r prefix] [-d disc] [-T total] [-b album-artist] [-y year] [-n] [-N] DIR TRACK..." >&2
	   exit 2 ;;
	esac
done
shift $((OPTIND - 1))
dir=${1:?directory}
shift

case $format in
flac)    codec="-c:a flac"; own=flac ;;
mp3)     codec="-c:a libmp3lame -b:a 64k -id3v2_version 3"; own=mp3 ;;
mp3-160) codec="-c:a libmp3lame -b:a 160k -id3v2_version 3"; own=mp3 ;;
mp3-256) codec="-c:a libmp3lame -b:a 256k -id3v2_version 3"; own=mp3 ;;
mp3-320) codec="-c:a libmp3lame -b:a 320k -id3v2_version 3"; own=mp3 ;;
m4a)     codec="-c:a aac -b:a 64k"; own=m4a ;;
m4a-256) codec="-c:a aac -b:a 256k"; own=m4a ;;
ogg)     codec="-c:a libvorbis -q:a 0"; own=ogg ;;
opus)    codec="-c:a libopus -b:a 32k"; own=opus ;;
opus-96) codec="-c:a libopus -b:a 96k -vbr off"; own=opus ;;
*)       echo "$0: unknown format $format" >&2; exit 2 ;;
esac
ext=${ext:-$own}
# (Opus is 48 kHz only; MP3 at 160 and 320 kbit/s needs 22.05 and 44.1 kHz.)
rate=8000
case $format in opus|opus-96) rate=48000 ;; esac
[ "$format" = mp3-160 ] && rate=22050
[ "$format" = mp3-320 ] && rate=44100
[ "$format" = mp3-256 ] && rate=44100
[ "$format" = m4a-256 ] && rate=44100

mkdir -p "$dir"
for track in "$@"; do
	number=${track%%:*}
	rest=${track#*:}
	seconds=${rest%%:*}
	title=${rest#*:}
	if [ "$numbered" = yes ]; then
		name=$(printf '%02d - %s.%s' "$number" "$title" "$ext")
	else
		name=$(printf '%s.%s' "$title" "$ext")
	fi
	source="anullsrc=r=$rate:cl=mono"
	# (AAC of silence has next to no bits.)
	[ "$format" = m4a-256 ] && source="anoisesrc=r=$rate:a=0.3"
	set -- -v error -y -f lavfi -i "$source" -t "$seconds" -map_metadata -1
	if [ "$tags" = yes ]; then
		set -- "$@" -metadata "title=${fixed_title:-$title}"
		[ "$numbered" = yes ] && set -- "$@" -metadata "track=$number${total:+/$total}"
		[ -n "$artist" ] && set -- "$@" -metadata "artist=$artist" -metadata "album_artist=${album_artist:-$artist}"
		[ -n "$album" ] && set -- "$@" -metadata "album=$album"
		[ -n "$disc" ] && set -- "$@" -metadata "disc=$disc"
		[ -n "$year" ] && set -- "$@" -metadata "date=$year"
		if [ -n "$group" ]; then
			case $format in
			flac|ogg|opus|opus-96) set -- "$@" -metadata "MUSICBRAINZ_RELEASEGROUPID=$group" ;;
			*) set -- "$@" -metadata "MusicBrainz Release Group Id=$group" ;;
			esac
		fi
		if [ -n "$release" ]; then
			case $format in
			flac|ogg|opus) set -- "$@" -metadata "MUSICBRAINZ_ALBUMID=$release" ;;
			*) set -- "$@" -metadata "MusicBrainz Album Id=$release" ;;
			esac
		fi
		if [ -n "$recording" ]; then
			id=$(printf '%s%012d' "$recording" "$number")
			case $format in
			flac|ogg|opus|opus-96) set -- "$@" -metadata "MUSICBRAINZ_TRACKID=$id" ;;
			# (An MP3's recording id is in a UFID frame, which ffmpeg
			# neither writes nor shows: A11.)
			*) ;;
			esac
		fi
	fi
	# shellcheck disable=SC2086
	"$ffmpeg" "$@" $codec -f "$(case $format in mp3|mp3-160|mp3-256|mp3-320) echo mp3 ;; m4a|m4a-256) echo ipod ;; ogg|opus|opus-96) echo ogg ;; *) echo flac ;; esac)" \
		"$dir/$name"
done
