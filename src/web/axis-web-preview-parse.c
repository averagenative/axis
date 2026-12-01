/*
 * axis-web-preview-parse.c - the Range header, If-Range, the text of a
 * link for a media player, content types and what a browser probably plays
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "web/axis-web-preview-parse.h"

#include <string.h>

/* ── Range ──────────────────────────────────────────────────────── */

static const gchar *
skip_blanks(const gchar *p)
{
	while (*p == ' ' || *p == '\t')
		p++;
	return p;
}

/* One or more digits at *@p, saturating at G_MAXUINT64 (beyond the end of
 * any file); %FALSE when there is no digit. */
static gboolean
read_position(
	const gchar **p,
	guint64      *value
){
	const gchar *q = *p;
	guint64 v = 0;

	if (!g_ascii_isdigit(*q))
		return FALSE;
	for (; g_ascii_isdigit(*q); q++) {
		guint digit = (guint)(*q - '0');

		if (v > (G_MAXUINT64 - digit) / 10)
			v = G_MAXUINT64;
		else
			v = v * 10 + digit;
	}
	*p = q;
	*value = v;
	return TRUE;
}

AxisPreviewRange
axis_preview_range_parse(
	const gchar *header,
	guint64      size,
	guint64     *first,
	guint64     *last
){
	const gchar *p;
	guint64 a = 0;
	guint64 b = 0;
	gboolean suffix = FALSE;
	gboolean has_last = FALSE;
	guint count = 0;

	*first = 0;
	*last = 0;
	if (header == NULL || strnlen(header, AXIS_PREVIEW_RANGE_HEADER_MAX + 1) > AXIS_PREVIEW_RANGE_HEADER_MAX)
		return AXIS_PREVIEW_RANGE_WHOLE;

	p = skip_blanks(header);
	if (g_ascii_strncasecmp(p, "bytes=", 6) != 0)
		return AXIS_PREVIEW_RANGE_WHOLE;
	p += 6;

	/* A list: empty elements are allowed and ignored (RFC 9110 5.6.1). */
	for (;;) {
		p = skip_blanks(p);
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p == '\0')
			break;

		if (*p == '-') {
			p++;
			if (!read_position(&p, &b))
				return AXIS_PREVIEW_RANGE_WHOLE;
			suffix = TRUE;
		} else {
			if (!read_position(&p, &a) || *p != '-')
				return AXIS_PREVIEW_RANGE_WHOLE;
			p++;
			has_last = read_position(&p, &b);
			/* A last position before the first: not a range. */
			if (has_last && b < a)
				return AXIS_PREVIEW_RANGE_WHOLE;
			suffix = FALSE;
		}
		count++;

		p = skip_blanks(p);
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p != '\0')
			return AXIS_PREVIEW_RANGE_WHOLE;
		break;
	}
	/* None, or several: the whole file. */
	if (count != 1)
		return AXIS_PREVIEW_RANGE_WHOLE;

	if (suffix) {
		if (b == 0 || size == 0)
			return AXIS_PREVIEW_RANGE_UNSATISFIABLE;
		*first = b >= size ? 0 : size - b;
		*last = size - 1;
		return AXIS_PREVIEW_RANGE_PART;
	}
	if (a >= size)
		return AXIS_PREVIEW_RANGE_UNSATISFIABLE;
	*first = a;
	*last = has_last && b < size - 1 ? b : size - 1;
	return AXIS_PREVIEW_RANGE_PART;
}

gboolean
axis_preview_if_range_holds(
	const gchar *if_range,
	const gchar *etag
){
	g_autofree gchar *value = NULL;

	if (if_range == NULL)
		return TRUE;
	value = g_strstrip(g_strdup(if_range));
	if (g_str_has_prefix(value, "W/"))
		return FALSE;
	/* A date never holds: a conversion's replacement is given the original's
	 * modification time, so a date names the old file as well as the new one
	 * and a player could stitch two files together.  The whole file is sent. */
	if (value[0] != '"')
		return FALSE;
	return etag != NULL && strcmp(value, etag) == 0;
}

/* ── The text of a link ─────────────────────────────────────────── */

/* 1 to 18 digits without a leading zero, ended by @end; the value. */
static gboolean
read_number(
	const gchar **p,
	gchar         end,
	gint64       *value
){
	const gchar *q = *p;
	gint64 v = 0;
	guint n = 0;

	if (*q == '0')
		return FALSE;
	for (; g_ascii_isdigit(*q); q++) {
		if (++n > 18)
			return FALSE;
		v = v * 10 + (*q - '0');
	}
	if (n == 0 || *q != end)
		return FALSE;
	*p = q + 1;
	*value = v;
	return TRUE;
}

gboolean
axis_preview_link_parse(
	const gchar  *text,
	gint64       *id,
	gint64       *until,
	const gchar **mac
){
	const gchar *p = text;
	gint64 read_id = 0;
	gint64 read_until = 0;
	guint i;

	*id = 0;
	*until = 0;
	*mac = NULL;
	if (text == NULL || !read_number(&p, '.', &read_id) || !read_number(&p, '.', &read_until))
		return FALSE;
	for (i = 0; i < AXIS_PREVIEW_LINK_MAC_LEN; i++) {
		if (!g_ascii_isalnum(p[i]) && p[i] != '-' && p[i] != '_')
			return FALSE;
	}
	if (p[AXIS_PREVIEW_LINK_MAC_LEN] != '\0')
		return FALSE;
	*id = read_id;
	*until = read_until;
	*mac = p;
	return TRUE;
}

/* ── Containers ─────────────────────────────────────────────────── */

typedef enum
{
	FAMILY_UNKNOWN,
	FAMILY_MATROSKA,
	FAMILY_WEBM,
	FAMILY_MP4,
	FAMILY_QUICKTIME,
	FAMILY_M4A,
	FAMILY_MPEGTS,
	FAMILY_AVI,
	FAMILY_OGG,
	FAMILY_FLAC,
	FAMILY_MP3,
	FAMILY_WAV,
	FAMILY_AAC,
	FAMILY_ASF,
	FAMILY_MPEG,
	FAMILY_FLV
} Family;

static const struct
{
	const gchar *extension;
	Family       family;
} extensions[] = {
	{ "mkv", FAMILY_MATROSKA }, { "mka", FAMILY_MATROSKA }, { "mk3d", FAMILY_MATROSKA },
	{ "webm", FAMILY_WEBM },
	{ "mp4", FAMILY_MP4 }, { "m4v", FAMILY_MP4 },
	{ "mov", FAMILY_QUICKTIME },
	{ "m4a", FAMILY_M4A }, { "m4b", FAMILY_M4A },
	{ "ts", FAMILY_MPEGTS }, { "m2ts", FAMILY_MPEGTS }, { "mts", FAMILY_MPEGTS },
	{ "avi", FAMILY_AVI },
	{ "ogg", FAMILY_OGG }, { "ogv", FAMILY_OGG }, { "oga", FAMILY_OGG }, { "opus", FAMILY_OGG },
	{ "flac", FAMILY_FLAC },
	{ "mp3", FAMILY_MP3 },
	{ "wav", FAMILY_WAV },
	{ "aac", FAMILY_AAC },
	{ "wmv", FAMILY_ASF }, { "wma", FAMILY_ASF }, { "asf", FAMILY_ASF },
	{ "mpg", FAMILY_MPEG }, { "mpeg", FAMILY_MPEG },
	{ "flv", FAMILY_FLV },
	{ NULL, FAMILY_UNKNOWN }
};

/* The first of ffprobe's names of a container, by the family it is of. */
static const struct
{
	const gchar *name;
	Family       family;
} containers[] = {
	{ "mpegts", FAMILY_MPEGTS }, { "avi", FAMILY_AVI }, { "ogg", FAMILY_OGG }, { "flac", FAMILY_FLAC },
	{ "mp3", FAMILY_MP3 }, { "wav", FAMILY_WAV }, { "aac", FAMILY_AAC }, { "asf", FAMILY_ASF },
	{ "mpeg", FAMILY_MPEG }, { "flv", FAMILY_FLV },
	{ NULL, FAMILY_UNKNOWN }
};

static Family
family_by_extension(const gchar *name)
{
	const gchar *slash;
	const gchar *dot;
	guint i;

	if (name == NULL)
		return FAMILY_UNKNOWN;
	slash = strrchr(name, '/');
	dot = strrchr(slash != NULL ? slash + 1 : name, '.');
	if (dot == NULL)
		return FAMILY_UNKNOWN;
	for (i = 0; extensions[i].extension != NULL; i++) {
		if (g_ascii_strcasecmp(dot + 1, extensions[i].extension) == 0)
			return extensions[i].family;
	}
	return FAMILY_UNKNOWN;
}

static Family
family_of(
	const gchar *container,
	const gchar *name
){
	Family by_name = family_by_extension(name);
	g_autofree gchar *first = NULL;
	guint i;

	if (container == NULL || container[0] == '\0')
		return by_name;
	first = g_strndup(container, strcspn(container, ","));
	/* Matroska and WebM, and MP4 and its kin, are one name each in ffprobe:
	 * the extension tells them apart. */
	if (strcmp(first, "matroska") == 0)
		return by_name == FAMILY_WEBM ? FAMILY_WEBM : FAMILY_MATROSKA;
	if (strcmp(first, "mov") == 0)
		return by_name == FAMILY_QUICKTIME || by_name == FAMILY_M4A ? by_name : FAMILY_MP4;
	for (i = 0; containers[i].name != NULL; i++) {
		if (strcmp(first, containers[i].name) == 0)
			return containers[i].family;
	}
	return by_name;
}

const gchar *
axis_preview_content_type(
	const gchar *container,
	const gchar *name,
	gboolean     has_video
){
	switch (family_of(container, name)) {
	case FAMILY_MATROSKA:
		return has_video ? "video/x-matroska" : "audio/x-matroska";
	case FAMILY_WEBM:
		return has_video ? "video/webm" : "audio/webm";
	case FAMILY_MP4:
		return has_video ? "video/mp4" : "audio/mp4";
	case FAMILY_QUICKTIME:
		return "video/quicktime";
	case FAMILY_M4A:
		return has_video ? "video/mp4" : "audio/mp4";
	case FAMILY_MPEGTS:
		return "video/mp2t";
	case FAMILY_AVI:
		return "video/x-msvideo";
	case FAMILY_OGG:
		return has_video ? "video/ogg" : "audio/ogg";
	case FAMILY_FLAC:
		return "audio/flac";
	case FAMILY_MP3:
		return "audio/mpeg";
	case FAMILY_WAV:
		return "audio/wav";
	case FAMILY_AAC:
		return "audio/aac";
	case FAMILY_ASF:
		return has_video ? "video/x-ms-asf" : "audio/x-ms-wma";
	case FAMILY_MPEG:
		return "video/mpeg";
	case FAMILY_FLV:
		return "video/x-flv";
	default:
		return "application/octet-stream";
	}
}

/* ── What a browser plays ───────────────────────────────────────── */

#define USE_A_LINK "Use a link for a media player, such as VLC or mpv."

/* @text with every @from replaced by @to. */
static gchar *
replace_all(
	const gchar *text,
	const gchar *from,
	const gchar *to
){
	g_auto(GStrv) parts = g_strsplit(text, from, -1);

	return g_strjoinv(to, parts);
}

static gboolean
is_one_of(
	const gchar        *codec,
	const gchar *const *names
){
	guint i;

	for (i = 0; codec != NULL && names[i] != NULL; i++) {
		if (strcmp(codec, names[i]) == 0)
			return TRUE;
	}
	return FALSE;
}

static gboolean
browser_sound(const gchar *codec)
{
	static const gchar *const sounds[] = { "aac", "mp3", "opus", "vorbis", "flac", NULL };

	return is_one_of(codec, sounds) || g_str_has_prefix(codec, "pcm_");
}

/* The sentence that most browsers do not play files of @family. */
static void
append_not_played(
	GString *note,
	Family   family
){
	const gchar *label;

	switch (family) {
	case FAMILY_MPEGTS:
		label = "MPEG transport stream";
		break;
	case FAMILY_AVI:
		label = "AVI";
		break;
	case FAMILY_OGG:
		label = "Ogg video";
		break;
	case FAMILY_ASF:
		label = "Windows Media";
		break;
	case FAMILY_MPEG:
		label = "MPEG";
		break;
	case FAMILY_FLV:
		label = "Flash video";
		break;
	default:
		g_string_append(note, "Most browsers cannot play this kind of file. " USE_A_LINK);
		return;
	}
	g_string_append_printf(note, "Most browsers cannot play %s files. " USE_A_LINK, label);
}

gchar *
axis_preview_playable_note(const AxisPreviewMedia *media)
{
	static const gchar *const pictures[] = { "h264", "hevc", "vp8", "vp9", "av1", NULL };
	g_autoptr(GString) note = g_string_new("");
	Family family;
	gboolean told_link = FALSE;

	g_return_val_if_fail(media != NULL, NULL);

	if (!media->known)
		return g_strdup("Axis has not read what is inside this file yet, so it cannot say whether a browser plays "
			"it.");

	family = family_of(media->container, media->name);
	if (media->has_video) {
		g_autofree gchar *codec = media->video_codec != NULL ? g_ascii_strup(media->video_codec, -1) : NULL;

		if (media->video_codec == NULL) {
			g_string_append(note, "Axis does not know this file's kind of picture, so it cannot say whether a "
				"browser plays it.");
		} else if (family != FAMILY_MP4 && family != FAMILY_QUICKTIME && family != FAMILY_M4A &&
		           family != FAMILY_WEBM && family != FAMILY_MATROSKA) {
			append_not_played(note, family);
			told_link = TRUE;
		} else if (!is_one_of(media->video_codec, pictures)) {
			g_string_append_printf(note, "Browsers cannot play this kind of picture (%s). " USE_A_LINK, codec);
			told_link = TRUE;
		} else if (strcmp(media->video_codec, "hevc") == 0 && family == FAMILY_MATROSKA) {
			g_string_append(note, "Most browsers cannot play HEVC in Matroska. " USE_A_LINK);
			told_link = TRUE;
		} else if (strcmp(media->video_codec, "hevc") == 0) {
			g_string_append(note, "Many browsers cannot play HEVC: Safari can, and Chrome and Edge can on a "
				"computer that decodes it in hardware. If the player stays black or shows an error, " USE_A_LINK);
			told_link = TRUE;
		} else if (strcmp(media->video_codec, "h264") == 0 && media->bit_depth > 8) {
			g_string_append(note, "Browsers cannot play H.264 of more than 8 bits. " USE_A_LINK);
			told_link = TRUE;
		} else if (family == FAMILY_MATROSKA) {
			g_string_append(note, "Chrome and Edge on a computer can usually play Matroska (.mkv) files. Safari "
				"cannot, and neither can any browser on an iPhone or iPad. If it does not play, use a "
				"link for a media player, such as VLC or mpv.");
			told_link = TRUE;
		}
	} else if (family == FAMILY_MATROSKA) {
		g_string_append(note, "Some browsers cannot play Matroska audio (.mka) files. If it does not play, "
			USE_A_LINK);
		told_link = TRUE;
	} else if (family == FAMILY_ASF || family == FAMILY_AVI || family == FAMILY_MPEGTS || family == FAMILY_MPEG) {
		append_not_played(note, family);
		told_link = TRUE;
	}

	if (media->audio_codec != NULL && !browser_sound(media->audio_codec)) {
		g_autofree gchar *codec = g_ascii_strup(media->audio_codec, -1);

		if (note->len > 0)
			g_string_append_c(note, ' ');
		if (media->has_video)
			g_string_append_printf(note, "Most browsers cannot play this file's sound (%s), so the picture may "
				"play without it.%s", codec, told_link ? "" : " " USE_A_LINK);
		else
			g_string_append_printf(note, "Browsers cannot play this kind of sound (%s).%s", codec,
				told_link ? "" : " " USE_A_LINK);
	}

	if (note->len > 0 && media->no_link) {
		g_autofree gchar *capital = replace_all(note->str, USE_A_LINK, "Open the file in a media player, such as "
			"VLC or mpv, from where it is on the disk.");

		return replace_all(capital, "use a link for a media player, such as VLC or mpv.", "open the file in a media "
			"player, such as VLC or mpv, from where it is on the disk.");
	}
	return note->len > 0 ? g_strdup(note->str) : NULL;
}
