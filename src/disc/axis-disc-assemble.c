/*
 * axis-disc-assemble.c - one Matroska file from a DVD title, and its checks
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The two ways' vectors (after the command):
 *
 *   the DVD reader (its working directory the scratch directory, which
 *   holds the private folder "dvd"; the parts as descriptors 5 onwards):
 *     -nostdin -hide_banner -loglevel error -nostats -progress pipe:1
 *     -format_whitelist dvdvideo,mpeg -f dvdvideo -title N -i dvd
 *     -map 0:v:0 -map 0:a? -map 0:s? -map_metadata -1 -map_chapters 0
 *     -c copy [-c:a:K flac] -disposition:a 0 -disposition:a:0 default
 *     -disposition:s 0 -avoid_negative_ts make_zero
 *     -default_mode passthrough -f matroska -protocol_whitelist fd -fd 4 fd:
 *
 *   the cells (descriptor 3 is a socket this side feeds):
 *     ... -fflags +genpts -analyzeduration 120000000 -probesize 500000000
 *     -protocol_whitelist fd -format_whitelist mpeg -f mpeg -fd 3 -i fd:
 *     [-protocol_whitelist file -format_whitelist ffmetadata -f ffmetadata
 *      -i chapters.txt]
 *     -map 0:v:0 -map 0:i:0x80 ... (each audio, then each subtitle, by its id)
 *     -map_metadata -1 -map_chapters 1|-1 -c copy [-c:a:K flac]
 *     -metadata:s:a:K language=L ... -metadata:s:s:K language=L ...
 *     (the same dispositions and output)
 *
 * LPCM audio cannot be copied into Matroska; it is stored as FLAC, which
 * keeps every sample.  Everything else is copied as it is.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "disc/axis-disc-assemble.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <glib/gstdio.h>

#include "library/axis-library-name.h"
#include "probe/axis-probe-model.h"
#include "probe/axis-probe-run.h"
#include "probe/axis-probe-sniff.h"
#include "probe/axis-sandbox.h"

#define FEED_SECTORS      512	/* a megabyte at a time */
#define ERROR_CAP         (64 * 1024)
#define MEMORY_LIMIT      (G_GUINT64_CONSTANT(4) * 1024 * 1024 * 1024)
#define CHAPTERS_NAME     "chapters.txt"
/* The folder in the scratch directory that the DVD reader is given: copies
 * of the information files Axis read, and links to the parts the caller
 * opened (/proc/self/fd/N in the tool's own process). */
#define DVD_DIR           "dvd"

static guint skipped_checks;

void
axis_disc_test_skip_check(guint number)
{
	skipped_checks = number == 0 ? 0 : skipped_checks | (1u << number);
}

const gchar *
axis_disc_method_name(AxisDiscMethod method)
{
	return method == AXIS_DISC_METHOD_DVDVIDEO ? "dvdvideo" : "cells";
}

gboolean
axis_disc_method_from_name(
	const gchar    *name,
	AxisDiscMethod *method
){
	if (g_strcmp0(name, "dvdvideo") == 0)
		*method = AXIS_DISC_METHOD_DVDVIDEO;
	else if (g_strcmp0(name, "cells") == 0)
		*method = AXIS_DISC_METHOD_CELLS;
	else
		return FALSE;
	return TRUE;
}

/* ── The plan ───────────────────────────────────────────────────── */

static void
part_free(gpointer data)
{
	AxisDiscPart *part = data;

	g_free(part->name);
	g_free(part);
}

AxisDiscPlan *
axis_disc_plan_new(void)
{
	AxisDiscPlan *plan = g_new0(AxisDiscPlan, 1);

	plan->ranges = g_array_new(FALSE, TRUE, sizeof(AxisDiscRange));
	plan->parts = g_ptr_array_new_with_free_func(part_free);
	plan->audio = g_array_new(FALSE, TRUE, sizeof(AxisDiscStream));
	plan->subtitles = g_array_new(FALSE, TRUE, sizeof(AxisDiscStream));
	plan->chapters = g_array_new(FALSE, TRUE, sizeof(gint64));
	plan->ifos = g_ptr_array_new_with_free_func((GDestroyNotify)axis_disc_ifo_free);
	plan->dvd_subtitles = g_array_new(FALSE, TRUE, sizeof(AxisDiscStream));
	return plan;
}

void
axis_disc_plan_free(AxisDiscPlan *plan)
{
	if (plan == NULL)
		return;
	g_array_unref(plan->ranges);
	g_ptr_array_unref(plan->parts);
	g_array_unref(plan->audio);
	g_array_unref(plan->subtitles);
	g_array_unref(plan->chapters);
	g_ptr_array_unref(plan->ifos);
	g_array_unref(plan->dvd_subtitles);
	g_free(plan);
}

AxisDiscPlan *
axis_disc_plan_for(
	const AxisDisc      *disc,
	const AxisDiscTitle *title,
	guint                timeout_ms
){
	const AxisDiscSet *set = NULL;
	AxisDiscPlan *plan;
	guint i;

	if (title->refusal != NULL || title->first_part == 0)
		return NULL;
	for (i = 0; i < disc->sets->len; i++) {
		const AxisDiscSet *s = g_ptr_array_index(disc->sets, i);

		if (s != NULL && s->number == title->title_set)
			set = s;
	}
	if (set == NULL || set->parts->len == 0)
		return NULL;
	plan = axis_disc_plan_new();
	plan->title = title->number;
	plan->duration_ms = title->duration_ms;
	plan->bytes = title->bytes;
	plan->width = title->width;
	plan->height = title->height;
	g_array_append_vals(plan->ranges, title->ranges->data, title->ranges->len);
	g_array_append_vals(plan->audio, title->audio->data, title->audio->len);
	g_array_append_vals(plan->subtitles, title->subtitles->data, title->subtitles->len);
	g_array_append_vals(plan->chapters, title->chapters->data, title->chapters->len);
	if (title->dvd_subtitles != NULL)
		g_array_append_vals(plan->dvd_subtitles, title->dvd_subtitles->data, title->dvd_subtitles->len);
	plan->dvd_chapters = title->dvd_chapters;
	/* The DVD reader gets what Axis read, or nothing. */
	if (disc->vmg != NULL && set->ifo != NULL) {
		g_ptr_array_add(plan->ifos, axis_disc_ifo_copy(disc->vmg));
		g_ptr_array_add(plan->ifos, axis_disc_ifo_copy(set->ifo));
	}
	for (i = 0; i < set->parts->len; i++) {
		const AxisDiscPart *from = g_ptr_array_index(set->parts, i);
		AxisDiscPart *part = g_new0(AxisDiscPart, 1);

		*part = *from;
		part->name = g_strdup(from->name);
		g_ptr_array_add(plan->parts, part);
	}
	plan->timeout_ms = timeout_ms != 0 ? timeout_ms :
		(guint)MIN((guint64)AXIS_DISC_MAX_TIMEOUT_MS, 3600000 + title->bytes / (100 * 1024 * 1024) * 60000);
	return plan;
}

static gboolean
refuse(
	gchar      **problem,
	const gchar *text
){
	if (problem != NULL)
		*problem = g_strdup(text);
	return FALSE;
}

/* The part that holds @sector, or -1. */
static gint
part_at(
	const AxisDiscPlan *plan,
	guint64             sector
){
	guint i;

	for (i = 0; i < plan->parts->len; i++) {
		const AxisDiscPart *part = g_ptr_array_index(plan->parts, i);

		if (sector >= part->first_sector && sector < part->first_sector + part->size / AXIS_DISC_SECTOR)
			return (gint)i;
	}
	return -1;
}

gboolean
axis_disc_plan_check(
	const AxisDiscPlan  *plan,
	gchar              **problem
){
	guint64 sector = 0;
	guint64 bytes = 0;
	gint64 last = -1;
	guint sets_seen = 0;
	guint i;

	if (problem != NULL)
		*problem = NULL;
	if (plan->title < 1 || plan->title > AXIS_DISC_MAX_TITLES)
		return refuse(problem, "the title's number is out of range");
	if (plan->duration_ms <= 0 || plan->duration_ms > G_GINT64_CONSTANT(86400000))
		return refuse(problem, "the title's length is out of range");
	if (plan->timeout_ms < AXIS_DISC_MIN_TIMEOUT_MS || plan->timeout_ms > AXIS_DISC_MAX_TIMEOUT_MS)
		return refuse(problem, "the time limit is out of range");
	if (plan->width > 4096 || plan->height > 4096)
		return refuse(problem, "the picture's size is out of range");
	if (plan->parts->len == 0 || plan->parts->len > AXIS_DISC_MAX_PARTS)
		return refuse(problem, "the plan has no parts, or too many");
	for (i = 0; i < plan->parts->len; i++) {
		const AxisDiscPart *part = g_ptr_array_index(plan->parts, i);
		guint set = 0;
		guint number = 0;

		if (part->number != i + 1 || part->size == 0 || part->size > AXIS_DISC_MAX_PART_BYTES ||
		    part->first_sector != sector || part->name == NULL ||
		    axis_disc_file_name(part->name, &set, &number) != AXIS_DISC_FILE_VTS_PART || number != part->number)
			return refuse(problem, "a part is out of order or out of range");
		if (i == 0)
			sets_seen = set;
		else if (set != sets_seen)
			return refuse(problem, "the parts are not of one title set");
		sector += part->size / AXIS_DISC_SECTOR;
	}
	if (plan->ranges->len == 0 || plan->ranges->len > AXIS_DISC_PLAN_MAX_RANGES)
		return refuse(problem, "the plan has no cells, or too many");
	for (i = 0; i < plan->ranges->len; i++) {
		const AxisDiscRange *r = &g_array_index(plan->ranges, AxisDiscRange, i);

		if (r->last < r->first || part_at(plan, r->first) < 0 || part_at(plan, r->last) < 0)
			return refuse(problem, "a cell is outside the parts");
		bytes += ((guint64)r->last - r->first + 1) * AXIS_DISC_SECTOR;
	}
	if (bytes != plan->bytes)
		return refuse(problem, "the cells' size is not the plan's");
	if (plan->audio->len > AXIS_DISC_MAX_AUDIO || plan->subtitles->len > AXIS_DISC_MAX_SUBPICTURES)
		return refuse(problem, "the plan has too many streams");
	for (i = 0; i < plan->audio->len; i++) {
		const AxisDiscStream *a = &g_array_index(plan->audio, AxisDiscStream, i);
		gboolean id_ok = (a->coding == AXIS_DISC_AUDIO_AC3 && a->ps_id >= 0x80 && a->ps_id <= 0x87) ||
			(a->coding == AXIS_DISC_AUDIO_DTS && a->ps_id >= 0x88 && a->ps_id <= 0x8F) ||
			(a->coding == AXIS_DISC_AUDIO_LPCM && a->ps_id >= 0xA0 && a->ps_id <= 0xA7) ||
			((a->coding == AXIS_DISC_AUDIO_MPEG1 || a->coding == AXIS_DISC_AUDIO_MPEG2) && a->ps_id >= 0x1C0 &&
			 a->ps_id <= 0x1C7);

		if (!id_ok || a->channels < 1 || a->channels > 8)
			return refuse(problem, "an audio stream is out of range");
	}
	for (i = 0; i < plan->subtitles->len; i++) {
		const AxisDiscStream *s = &g_array_index(plan->subtitles, AxisDiscStream, i);

		if (s->ps_id < 0x20 || s->ps_id > 0x3F)
			return refuse(problem, "a subtitle stream is out of range");
	}
	for (i = 0; i < plan->audio->len + plan->subtitles->len; i++) {
		const AxisDiscStream *s = i < plan->audio->len ? &g_array_index(plan->audio, AxisDiscStream, i) :
			&g_array_index(plan->subtitles, AxisDiscStream, i - plan->audio->len);
		guint k;

		if (strlen(s->language) != 0 && strlen(s->language) != 3)
			return refuse(problem, "a language is not a three-letter code");
		for (k = 0; s->language[k] != '\0'; k++) {
			if (s->language[k] < 'a' || s->language[k] > 'z')
				return refuse(problem, "a language is not a three-letter code");
		}
	}
	if (plan->dvd_subtitles->len > AXIS_DISC_MAX_SUBPICTURES || plan->dvd_chapters > AXIS_DISC_PLAN_MAX_CHAPTERS)
		return refuse(problem, "the DVD reader's streams or chapters are out of range");
	for (i = 0; i < plan->dvd_subtitles->len; i++) {
		const AxisDiscStream *s = &g_array_index(plan->dvd_subtitles, AxisDiscStream, i);
		guint k;

		if (s->ps_id < 0x20 || s->ps_id > 0x3F || (strlen(s->language) != 0 && strlen(s->language) != 3))
			return refuse(problem, "a subtitle stream of the DVD reader is out of range");
		for (k = 0; s->language[k] != '\0'; k++) {
			if (s->language[k] < 'a' || s->language[k] > 'z')
				return refuse(problem, "a language is not a three-letter code");
		}
	}
	/* The information files: none, or the manager's and the set's own. */
	if (plan->ifos->len != 0 && plan->ifos->len != 2)
		return refuse(problem, "the information files are not the manager's and the set's");
	for (i = 0; i < plan->ifos->len; i++) {
		const AxisDiscIfo *ifo = g_ptr_array_index(plan->ifos, i);
		guint set = 0;
		guint part = 0;
		guint set_of_parts = 0;
		AxisDiscFileName kind = ifo->name != NULL ? axis_disc_file_name(ifo->name, &set, &part) :
			AXIS_DISC_FILE_NONE;
		guint k;

		(void)axis_disc_file_name(((const AxisDiscPart *)g_ptr_array_index(plan->parts, 0))->name, &set_of_parts,
			&part);
		if (i == 0 ? (kind != AXIS_DISC_FILE_VMG_IFO && kind != AXIS_DISC_FILE_VMG_BUP) :
		    ((kind != AXIS_DISC_FILE_VTS_IFO && kind != AXIS_DISC_FILE_VTS_BUP) || set != set_of_parts))
			return refuse(problem, "an information file's name is not the manager's or the set's");
		if (ifo->size == 0 || ifo->size > AXIS_DISC_IFO_MAX_BYTES || strlen(ifo->digest) != 64)
			return refuse(problem, "an information file's size or digest is out of range");
		for (k = 0; k < 64; k++) {
			if (!g_ascii_isxdigit(ifo->digest[k]) || g_ascii_isupper(ifo->digest[k]))
				return refuse(problem, "an information file's digest is not a SHA-256");
		}
	}
	if (plan->chapters->len > AXIS_DISC_PLAN_MAX_CHAPTERS)
		return refuse(problem, "the plan has too many chapters");
	for (i = 0; i < plan->chapters->len; i++) {
		gint64 at = g_array_index(plan->chapters, gint64, i);

		if (at <= last || at < 0 || at >= plan->duration_ms || (i == 0 && at != 0))
			return refuse(problem, "the chapters are out of order or out of range");
		last = at;
	}
	return TRUE;
}

/* ── The evidence ───────────────────────────────────────────────── */

static void
seen_free(gpointer data)
{
	AxisDiscSeen *seen = data;

	g_free(seen->codec);
	g_free(seen->language);
	g_free(seen);
}

AxisDiscEvidence *
axis_disc_evidence_new(void)
{
	AxisDiscEvidence *evidence = g_new0(AxisDiscEvidence, 1);

	evidence->method = AXIS_DISC_METHOD_CELLS;
	evidence->streams = g_ptr_array_new_with_free_func(seen_free);
	evidence->duration_ms = -1;
	return evidence;
}

void
axis_disc_evidence_free(AxisDiscEvidence *evidence)
{
	if (evidence == NULL)
		return;
	axis_verify_run_clear(&evidence->dvdvideo);
	axis_verify_run_clear(&evidence->assemble);
	axis_verify_run_clear(&evidence->probe);
	axis_verify_run_clear(&evidence->decode);
	g_ptr_array_unref(evidence->streams);
	g_free(evidence);
}

void
axis_disc_evidence_add_stream(
	AxisDiscEvidence *evidence,
	gchar             kind,
	const gchar      *codec,
	const gchar      *language,
	gint              width,
	gint              height
){
	AxisDiscSeen *seen = g_new0(AxisDiscSeen, 1);

	seen->kind = kind;
	seen->codec = g_strdup(codec != NULL ? codec : "");
	seen->language = language != NULL && language[0] != '\0' ? g_strdup(language) : NULL;
	seen->width = width;
	seen->height = height;
	g_ptr_array_add(evidence->streams, seen);
}

/* ── The vectors ────────────────────────────────────────────────── */

static void
arg(
	GPtrArray   *args,
	const gchar *value
){
	g_ptr_array_add(args, g_strdup(value));
}

static void
arg_take(
	GPtrArray *args,
	gchar     *value
){
	g_ptr_array_add(args, value);
}

static void
head(GPtrArray *args)
{
	arg(args, "-nostdin");
	arg(args, "-hide_banner");
	arg(args, "-loglevel");
	arg(args, "error");
	arg(args, "-nostats");
	arg(args, "-progress");
	arg(args, "pipe:1");
}

/* What both ways write: the codecs, the dispositions, the output. */
static void
tail(
	GPtrArray          *args,
	const AxisDiscPlan *plan
){
	guint k;

	arg(args, "-c");
	arg(args, "copy");
	for (k = 0; k < plan->audio->len; k++) {
		if (g_array_index(plan->audio, AxisDiscStream, k).coding == AXIS_DISC_AUDIO_LPCM) {
			arg_take(args, g_strdup_printf("-c:a:%u", k));
			arg(args, "flac");
		}
	}
	arg(args, "-disposition:a");
	arg(args, "0");
	arg(args, "-disposition:a:0");
	arg(args, "default");
	arg(args, "-disposition:s");
	arg(args, "0");
	arg(args, "-avoid_negative_ts");
	arg(args, "make_zero");
	arg(args, "-default_mode");
	arg(args, "passthrough");
	arg(args, "-f");
	arg(args, "matroska");
	arg(args, "-protocol_whitelist");
	arg(args, "fd");
	arg(args, "-fd");
	arg(args, "4");
	arg(args, "fd:");
}

gchar **
axis_disc_assemble_argv(
	const AxisDiscPlan *plan,
	AxisDiscMethod      method,
	const gchar        *chapters
){
	GPtrArray *args = g_ptr_array_new_with_free_func(g_free);
	guint k;

	head(args);
	if (method == AXIS_DISC_METHOD_DVDVIDEO) {
		arg(args, "-format_whitelist");
		arg(args, "dvdvideo,mpeg");
		arg(args, "-f");
		arg(args, "dvdvideo");
		arg(args, "-title");
		arg_take(args, g_strdup_printf("%u", plan->title));
		/* The private folder in the tool's working directory (a name that
		 * cannot be read as an option or a protocol). */
		arg(args, "-i");
		arg(args, DVD_DIR);
		arg(args, "-map");
		arg(args, "0:v:0");
		arg(args, "-map");
		arg(args, "0:a?");
		arg(args, "-map");
		arg(args, "0:s?");
		arg(args, "-map_metadata");
		arg(args, "-1");
		arg(args, "-map_chapters");
		arg(args, "0");
	} else {
		arg(args, "-fflags");
		arg(args, "+genpts");
		arg(args, "-analyzeduration");
		arg(args, "120000000");
		arg(args, "-probesize");
		arg(args, "500000000");
		arg(args, "-protocol_whitelist");
		arg(args, "fd");
		arg(args, "-format_whitelist");
		arg(args, "mpeg");
		arg(args, "-f");
		arg(args, "mpeg");
		arg(args, "-fd");
		arg(args, "3");
		arg(args, "-i");
		arg(args, "fd:");
		if (chapters != NULL) {
			arg(args, "-protocol_whitelist");
			arg(args, "file");
			arg(args, "-format_whitelist");
			arg(args, "ffmetadata");
			arg(args, "-f");
			arg(args, "ffmetadata");
			arg(args, "-i");
			arg(args, chapters);
		}
		arg(args, "-map");
		arg(args, "0:v:0");
		for (k = 0; k < plan->audio->len; k++) {
			arg(args, "-map");
			arg_take(args, g_strdup_printf("0:i:0x%x", g_array_index(plan->audio, AxisDiscStream, k).ps_id));
		}
		for (k = 0; k < plan->subtitles->len; k++) {
			arg(args, "-map");
			arg_take(args, g_strdup_printf("0:i:0x%x", g_array_index(plan->subtitles, AxisDiscStream, k).ps_id));
		}
		arg(args, "-map_metadata");
		arg(args, "-1");
		arg(args, "-map_chapters");
		arg(args, chapters != NULL ? "1" : "-1");
		for (k = 0; k < plan->audio->len; k++) {
			const AxisDiscStream *a = &g_array_index(plan->audio, AxisDiscStream, k);

			arg_take(args, g_strdup_printf("-metadata:s:a:%u", k));
			arg_take(args, g_strdup_printf("language=%s", a->language[0] != '\0' ? a->language : "und"));
		}
		for (k = 0; k < plan->subtitles->len; k++) {
			const AxisDiscStream *s = &g_array_index(plan->subtitles, AxisDiscStream, k);

			arg_take(args, g_strdup_printf("-metadata:s:s:%u", k));
			arg_take(args, g_strdup_printf("language=%s", s->language[0] != '\0' ? s->language : "und"));
		}
	}
	tail(args, plan);
	g_ptr_array_add(args, NULL);
	return (gchar **)g_ptr_array_free(args, FALSE);
}

gchar *
axis_disc_chapters_text(const AxisDiscPlan *plan)
{
	GString *text = g_string_new(";FFMETADATA1\n");
	guint i;

	for (i = 0; i < plan->chapters->len; i++) {
		gint64 start = g_array_index(plan->chapters, gint64, i);
		gint64 end = i + 1 < plan->chapters->len ? g_array_index(plan->chapters, gint64, i + 1) : plan->duration_ms;

		g_string_append_printf(text, "[CHAPTER]\nTIMEBASE=1/1000\nSTART=%" G_GINT64_FORMAT "\nEND=%" G_GINT64_FORMAT
			"\ntitle=Chapter %u\n", start, MAX(end, start + 1), i + 1);
	}
	return g_string_free(text, FALSE);
}

/* ── Running ────────────────────────────────────────────────────── */

static gchar **
command(
	const gchar *const *prefix,
	gchar             **args
){
	GPtrArray *argv = g_ptr_array_new();
	guint i;

	for (i = 0; prefix[i] != NULL; i++)
		g_ptr_array_add(argv, g_strdup(prefix[i]));
	for (i = 0; args != NULL && args[i] != NULL; i++)
		g_ptr_array_add(argv, g_strdup(args[i]));
	g_ptr_array_add(argv, NULL);
	return (gchar **)g_ptr_array_free(argv, FALSE);
}

gboolean
axis_disc_tool_has_dvdvideo(const gchar *const *ffmpeg)
{
	static const gchar *const ask[] = { "-hide_banner", "-h", "demuxer=dvdvideo", NULL };
	g_auto(GStrv) argv = command(ffmpeg, (gchar **)ask);
	AxisProbeRunSpec spec;
	AxisProbeRunResult result;
	gboolean has;

	memset(&spec, 0, sizeof(spec));
	spec.sandbox.profile = AXIS_SANDBOX_PROBE;
	spec.sandbox.command = ffmpeg;
	spec.argv = (const gchar *const *)argv;
	spec.fd = -1;
	spec.timeout_ms = 10000;
	spec.output_cap = 256 * 1024;
	spec.error_cap = 16 * 1024;
	spec.memory_limit = MEMORY_LIMIT;
	axis_probe_run(&spec, &result);
	has = result.status == AXIS_PROBE_RUN_OK && result.output != NULL && result.output->len > 0 &&
		g_strstr_len((const gchar *)result.output->data, result.output->len, "Demuxer dvdvideo") != NULL;
	axis_probe_run_result_clear(&result);
	return has;
}

static void
keep_run(
	const AxisProbeRunResult *result,
	AxisVerifyRun            *run
){
	axis_verify_run_clear(run);
	run->status = result->status;
	run->code = result->exit_status;
	run->error_bytes = result->errors != NULL ? result->errors->len : 0;
	if (result->errors != NULL && result->errors->len > 0) {
		g_autofree gchar *raw = g_strndup((const gchar *)result->errors->data, result->errors->len);

		run->said = axis_library_text_clean(raw, AXIS_VERIFY_SAID_MAX_CHARS);
		if (run->said != NULL)
			g_strstrip(run->said);
		if (run->said != NULL && run->said[0] == '\0')
			g_clear_pointer(&run->said, g_free);
	}
}

typedef struct
{
	const AxisDiscTools *tools;
	gint64               duration_ms;
	gdouble              best;
	GString             *line;
} Progress;

/* ffmpeg's -progress lines: out_time_us=N. */
static void
progress_output(
	const guint8 *data,
	gsize         length,
	gpointer      user_data
){
	Progress *p = user_data;
	gsize i;

	if (p->tools->progress == NULL)
		return;
	for (i = 0; i < length; i++) {
		if (data[i] != '\n') {
			if (p->line->len < 200)
				g_string_append_c(p->line, (gchar)data[i]);
			continue;
		}
		if (g_str_has_prefix(p->line->str, "out_time_us=") && p->duration_ms > 0) {
			gint64 us = g_ascii_strtoll(p->line->str + 12, NULL, 10);
			gdouble fraction = CLAMP((gdouble)us / 1000.0 / (gdouble)p->duration_ms, 0.0, 0.99);

			if (fraction > p->best + 0.01) {
				g_autofree gchar *message = g_strdup_printf("assembling: %.0f%% of the title", fraction * 100);

				p->best = fraction;
				p->tools->progress(fraction * 0.6, message, p->tools->progress_data);
			}
		}
		g_string_truncate(p->line, 0);
	}
}

static void
run_ffmpeg(
	const AxisDiscTools *tools,
	const AxisDiscPlan  *plan,
	gchar              **args,
	gint                 in,
	const gint          *extra,
	guint                n_extra,
	gint                 out,
	AxisProbeRunResult  *result
){
	g_auto(GStrv) argv = command(tools->ffmpeg, args);
	const gchar *read[] = { tools->scratch, NULL };
	AxisProbeRunSpec spec;
	Progress progress;

	memset(&progress, 0, sizeof(progress));
	progress.tools = tools;
	progress.duration_ms = plan->duration_ms;
	progress.line = g_string_new(NULL);
	memset(&spec, 0, sizeof(spec));
	/* It reads its input (a socket this side feeds, or the parts, which
	 * the DVD reader opens again by their /proc/self/fd links) and the
	 * scratch directory (the DVD reader's folder, the cells' chapters),
	 * and writes only the output descriptor: the probe profile, with the
	 * scratch directory to read. */
	spec.sandbox.profile = AXIS_SANDBOX_PROBE;
	spec.sandbox.command = tools->ffmpeg;
	spec.sandbox.read = read;
	spec.sandbox.write = tools->sandbox_write;
	spec.argv = (const gchar *const *)argv;
	spec.fd = in;
	spec.output_fd = out;
	spec.file_size_limit = plan->bytes + plan->bytes / 20 + 64 * 1024 * 1024;
	spec.timeout_ms = plan->timeout_ms;
	spec.output_cap = 16 * 1024 * 1024;
	spec.error_cap = ERROR_CAP;
	spec.cancellable = tools->cancellable;
	spec.memory_limit = MEMORY_LIMIT;
	spec.working_directory = tools->scratch;
	spec.cpu_seconds = plan->timeout_ms / 1000 * 4 + 60;
	spec.output_func = progress_output;
	spec.output_data = &progress;
	spec.extra_fds = extra;
	spec.n_extra_fds = n_extra;
	axis_probe_run(&spec, result);
	g_string_free(progress.line, TRUE);
}

typedef struct
{
	const AxisDiscPlan *plan;
	const gint         *parts;
	guint               n_parts;
	gint                sock;
	gint                stop;	/* atomic */
	guint64             fed;
	gint                err;
	gboolean            short_part;
	/* After a cut: how many packs are still looked at, and the audio
	 * streams whose first packet is still to be dropped. */
	guint               cut_packs;
	guint               cut_waiting;	/* bit per audio stream of the plan */
} Feed;

/* How far after a cut its audio streams' first packets are looked for, and
 * how far before one their last packets (no more than FEED_SECTORS). */
#define CUT_PACKS 256
#define TAIL_SECTORS 256

/* The audio stream a pack's PES packet belongs to, as the plan numbers
 * them, or -1; *@pes where the packet starts. */
static gint
pack_audio(
	const AxisDiscPlan *plan,
	const guint8       *pack,
	gsize              *pes
){
	gsize at;
	guint id;
	guint i;

	if (pack[0] != 0 || pack[1] != 0 || pack[2] != 1 || pack[3] != 0xBA || (pack[4] & 0xC0) != 0x40)
		return -1;
	at = 14 + (pack[13] & 7);
	if (at + 9 > AXIS_DISC_SECTOR || pack[at] != 0 || pack[at + 1] != 0 || pack[at + 2] != 1)
		return -1;
	id = pack[at + 3];
	if (id == 0xBD) {
		gsize sub = at + 9 + pack[at + 8];

		if (sub >= AXIS_DISC_SECTOR)
			return -1;
		id = pack[sub];
	} else if (id >= 0xC0 && id <= 0xC7) {
		id = 0x100 + id;
	} else {
		return -1;
	}
	for (i = 0; i < plan->audio->len && i < 32; i++) {
		if (g_array_index(plan->audio, AxisDiscStream, i).ps_id == id) {
			*pes = at;
			return (gint)i;
		}
	}
	return -1;
}

/* The packet's private stream 1 header: where its PES header ends, where
 * the packet ends, and where the stream's own bytes start (after the
 * substream id, the number of frame headers and the first access unit
 * pointer: 4 bytes; LPCM has 3 more, its own header).  FALSE when it is not
 * such a packet in this pack. */
static gboolean
private_packet(
	const guint8 *pack,
	gsize         pes,
	gboolean      lpcm,
	gsize        *header_end,
	gsize        *end,
	gsize        *data
){
	guint length = ((guint)pack[pes + 4] << 8) | pack[pes + 5];

	if (pack[pes + 3] != 0xBD || (pack[pes + 6] & 0xC0) != 0x80)
		return FALSE;
	*end = pes + 6 + length;
	*header_end = pes + 9 + pack[pes + 8];
	*data = *header_end + (lpcm ? 7 : 4);
	return *end <= AXIS_DISC_SECTOR && *data <= *end;
}

/* The first access unit pointer, as the bytes of the stream's data before
 * its first frame (or -1 when the packet says no frame starts in it, -2 when
 * the pointer cannot be: an LPCM pointer counts the three header bytes after
 * it, so 4 is a frame at the first sample byte). */
static gint
leading_bytes(
	const guint8 *pack,
	gsize         header_end,
	gboolean      lpcm
){
	guint pointer = ((guint)pack[header_end + 2] << 8) | pack[header_end + 3];

	if (pointer == 0)
		return -1;
	if (lpcm)
		return pointer >= 4 ? (gint)(pointer - 4) : -2;
	return (gint)(pointer - 1);
}

/* Makes the packet at @pes @cut bytes shorter at @at (its bytes from @at to
 * @at + @cut taken out), filling the room so that the pack stays 2048 bytes:
 * a padding packet after it, or, under six bytes, stuffing in its PES header
 * (which moves the bytes before @at along).  FALSE when neither fits. */
static gboolean
shorten(
	guint8 *pack,
	gsize   pes,
	gsize   at,
	gsize   cut,
	gsize   end
){
	guint length = ((guint)pack[pes + 4] << 8) | pack[pes + 5];
	gsize header_end = pes + 9 + pack[pes + 8];

	if (cut == 0)
		return TRUE;
	if (cut >= 6) {
		gsize pad;

		memmove(pack + at, pack + at + cut, end - at - cut);
		length -= (guint)cut;
		pack[pes + 4] = (guint8)(length >> 8);
		pack[pes + 5] = (guint8)length;
		pad = end - cut;
		pack[pad] = 0x00;
		pack[pad + 1] = 0x00;
		pack[pad + 2] = 0x01;
		pack[pad + 3] = 0xBE;
		pack[pad + 4] = (guint8)((cut - 6) >> 8);
		pack[pad + 5] = (guint8)(cut - 6);
		memset(pack + pad + 6, 0xFF, cut - 6);
		return TRUE;
	}
	if ((gsize)pack[pes + 8] + cut > 255 || at < header_end)
		return FALSE;
	/* What lies between the PES header and @at moves over the bytes taken
	 * out; stuffing takes its place at the end of the PES header. */
	memmove(pack + header_end + cut, pack + header_end, at - header_end);
	memset(pack + header_end, 0xFF, cut);
	pack[pes + 8] = (guint8)(pack[pes + 8] + cut);
	return TRUE;
}

/*
 * Takes the start of an audio frame cut off by a jump out of one DVD audio
 * packet (private stream 1: AC-3, DTS or LPCM) at @pes in @pack.  The
 * packet's own header says where its first whole frame starts (the "first
 * access unit pointer", counted from the byte after it: 1 for AC-3's first
 * data byte, 4 for LPCM's, after its three header bytes); the bytes before
 * it are the end of a frame the jump cut, which no decoder takes (and which
 * would put LPCM's sample groups out of step for the rest of the title).
 * They are taken out (shorten()).  Returns 1 when the packet now starts
 * with a whole frame, 0 when no frame starts in it (the caller makes it
 * padding), -1 when it cannot be read as such a packet (left alone).
 */
static gint
trim_fragment(
	guint8  *pack,
	gsize    pes,
	gboolean lpcm
){
	gsize header_end;
	gsize end;
	gsize data;
	gint lead;

	if (!private_packet(pack, pes, lpcm, &header_end, &end, &data))
		return -1;
	lead = leading_bytes(pack, header_end, lpcm);
	if (lead == -1)
		return 0;
	if (lead < 0)
		return -1;
	if (data + (gsize)lead >= end)
		return 0;
	if (!shorten(pack, pes, data, (gsize)lead, end))
		return -1;
	/* The frame is at the first data byte now. */
	header_end = pes + 9 + pack[pes + 8];
	pack[header_end + 2] = 0x00;
	pack[header_end + 3] = lpcm ? 0x04 : 0x01;
	return 1;
}

/* The AC-3 bit rates by frmsizecod / 2 (kb/s); a frame at 48 kHz takes
 * four bytes a kb/s. */
static const guint ac3_rates[19] = {
	32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 448, 512, 576, 640
};

/* The size of the AC-3 or DTS frame that starts at @p (with @have bytes of
 * it in reach), or 0 when no frame of a size Axis knows starts there. */
static gsize
frame_size(
	const guint8 *p,
	gsize         have,
	guint         coding
){
	if (coding == AXIS_DISC_AUDIO_AC3) {
		guint code;

		if (have < 5 || p[0] != 0x0B || p[1] != 0x77 || (p[4] >> 6) != 0)
			return 0;
		code = p[4] & 0x3F;
		return code < 38 ? (gsize)ac3_rates[code >> 1] * 4 : 0;
	}
	if (coding == AXIS_DISC_AUDIO_DTS) {
		gsize size;

		if (have < 8 || p[0] != 0x7F || p[1] != 0xFE || p[2] != 0x80 || p[3] != 0x01)
			return 0;
		size = (((gsize)p[5] & 0x03) << 12 | (gsize)p[6] << 4 | p[7] >> 4) + 1;
		return size >= 96 ? size : 0;
	}
	return 0;
}

/* The bytes of one LPCM block as ffmpeg's decoder groups them
 * (libavcodec/pcm-dvd.c), from the packet's own header: what is left over
 * at a packet's end is carried to the next. */
static gsize
lpcm_block(const guint8 *header)
{
	guint bits = 16 + ((header[1] >> 6) & 3) * 4;
	guint channels = 1 + (header[1] & 7);

	if (bits == 28)
		return 0;
	if (bits == 16)
		return channels * 2;
	if (channels == 1 || channels == 2 || channels == 4)
		return 4 * bits / 8;
	if (channels == 8)
		return 8 * bits / 8;
	return 4 * channels * bits / 8;
}

/*
 * The other side of a jump: the last packet of an audio stream before it
 * ends inside a frame (or, for LPCM, inside a sample block), whose rest is
 * not played; a decoder would join that start to whatever follows.  The
 * frame begun last is taken out (AC-3 and DTS frames are walked from the
 * packet's first one by their own sizes); LPCM is cut after its last whole
 * block, counted from its first frame (frames start on blocks).  Returns 1
 * when done (cut, or the packet ends on a frame), 0 when no frame starts in
 * the packet (the caller makes it padding and looks at the stream's packet
 * before), -1 when it cannot be read (left alone).
 */
static gint
trim_last(
	guint8  *pack,
	gsize    pes,
	guint    coding
){
	gboolean lpcm = coding == AXIS_DISC_AUDIO_LPCM;
	gsize header_end;
	gsize end;
	gsize data;
	gsize first;
	gsize keep;
	gint lead;

	if (!private_packet(pack, pes, lpcm, &header_end, &end, &data))
		return -1;
	lead = leading_bytes(pack, header_end, lpcm);
	if (lead == -1)
		return 0;
	if (lead < 0 || data + (gsize)lead > end)
		return -1;
	first = data + (gsize)lead;
	if (first == end)
		return 1;
	if (lpcm) {
		gsize block = lpcm_block(pack + header_end + 4);

		if (block == 0)
			return -1;
		keep = first + (end - first) / block * block;
	} else {
		gsize at = first;

		for (;;) {
			gsize size = frame_size(pack + at, end - at, coding);

			/* A frame whose header is cut too: from it. */
			if (size == 0 && end - at < 8)
				break;
			if (size == 0)
				return -1;
			if (at + size >= end) {
				if (at + size == end)
					at = end;
				break;
			}
			at += size;
		}
		keep = at;
		if (keep < end && pack[header_end + 1] > 0)
			pack[header_end + 1] = (guint8)(pack[header_end + 1] - 1);
	}
	if (keep == end)
		return 1;
	return shorten(pack, pes, keep, end - keep, end) ? 1 : -1;
}

/*
 * Where the feed jumps (a cell that does not follow the one before), each
 * audio stream's first packet after the jump begins inside a frame:
 * trim_fragment() takes that piece out (a packet in which no frame starts
 * becomes padding, and the next one is looked at).  MPEG audio has no such
 * pointer and is left as it is.
 */
static void
trim_cut(
	Feed   *feed,
	guint8 *data,
	gsize   length
){
	gsize at;

	for (at = 0; at + AXIS_DISC_SECTOR <= length && feed->cut_packs > 0 && feed->cut_waiting != 0;
	     at += AXIS_DISC_SECTOR) {
		gsize pes = 0;
		gint stream = pack_audio(feed->plan, data + at, &pes);
		const AxisDiscStream *s;
		gint done;

		feed->cut_packs--;
		if (stream < 0 || (feed->cut_waiting & (1u << stream)) == 0)
			continue;
		s = &g_array_index(feed->plan->audio, AxisDiscStream, stream);
		if (s->coding == AXIS_DISC_AUDIO_MPEG1 || s->coding == AXIS_DISC_AUDIO_MPEG2) {
			feed->cut_waiting &= ~(1u << stream);
			continue;
		}
		done = trim_fragment(data + at, pes, s->coding == AXIS_DISC_AUDIO_LPCM);
		if (done == 0)
			data[at + pes + 3] = 0xBE;
		else
			feed->cut_waiting &= ~(1u << stream);
	}
}

/*
 * The last sectors before a jump (or before the title ends inside the
 * VOBs): each audio stream's last packet there is cut at the frame it ends
 * inside (trim_last()); a packet in which no frame starts becomes padding,
 * and the one before it is cut.  A stream with no packet in these sectors
 * is left as it is.
 */
static void
trim_tail(
	const Feed *feed,
	guint8     *data,
	gsize       length
){
	guint stream;

	for (stream = 0; stream < feed->plan->audio->len && stream < 32; stream++) {
		const AxisDiscStream *s = &g_array_index(feed->plan->audio, AxisDiscStream, stream);
		gsize at = length - length % AXIS_DISC_SECTOR;

		if (s->coding == AXIS_DISC_AUDIO_MPEG1 || s->coding == AXIS_DISC_AUDIO_MPEG2)
			continue;
		while (at >= AXIS_DISC_SECTOR) {
			gsize pes = 0;
			gint done;

			at -= AXIS_DISC_SECTOR;
			if (pack_audio(feed->plan, data + at, &pes) != (gint)stream)
				continue;
			done = trim_last(data + at, pes, s->coding);
			if (done != 0)
				break;
			data[at + pes + 3] = 0xBE;
		}
	}
}

/* Reads @count sectors of the set's run from @sector into @buffer, across
 * the parts. */
static gboolean
read_sectors(
	Feed    *feed,
	guint64  sector,
	guint64  count,
	guint8  *buffer
){
	const AxisDiscPlan *plan = feed->plan;

	while (count > 0) {
		gint p = part_at(plan, sector);
		const AxisDiscPart *part;
		guint64 n;
		gsize want;
		gsize have = 0;

		if (p < 0 || (guint)p >= feed->n_parts) {
			feed->short_part = TRUE;
			return FALSE;
		}
		part = g_ptr_array_index(plan->parts, p);
		n = MIN(count, part->first_sector + part->size / AXIS_DISC_SECTOR - sector);
		want = (gsize)n * AXIS_DISC_SECTOR;
		while (have < want) {
			gssize got = pread(feed->parts[p], buffer + have, want - have,
				(off_t)((sector - part->first_sector) * AXIS_DISC_SECTOR + have));

			if (got < 0 && errno == EINTR)
				continue;
			if (got <= 0) {
				feed->err = got < 0 ? errno : EIO;
				return FALSE;
			}
			have += (gsize)got;
		}
		buffer += want;
		sector += n;
		count -= n;
	}
	return TRUE;
}

/* Writes the title's cells, in order, to the socket ffmpeg reads. */
static gpointer
feed_thread(gpointer data)
{
	Feed *feed = data;
	const AxisDiscPlan *plan = feed->plan;
	g_autofree guint8 *buffer = g_malloc((gsize)FEED_SECTORS * AXIS_DISC_SECTOR);
	guint64 total = 0;
	guint i;

	for (i = 0; i < plan->parts->len; i++)
		total += ((const AxisDiscPart *)g_ptr_array_index(plan->parts, i))->size / AXIS_DISC_SECTOR;
	for (i = 0; i < plan->ranges->len && !g_atomic_int_get(&feed->stop); i++) {
		const AxisDiscRange *r = &g_array_index(plan->ranges, AxisDiscRange, i);
		guint64 sector = r->first;
		guint64 tail = (guint64)r->last + 1;
		gboolean follows = i + 1 < plan->ranges->len ?
			g_array_index(plan->ranges, AxisDiscRange, i + 1).first == (guint64)r->last + 1 :
			(guint64)r->last + 1 >= total;

		/* A cut: the title starts inside the VOBs, or this cell does not
		 * follow the one before. */
		if (i == 0 ? r->first != 0 : r->first != g_array_index(plan->ranges, AxisDiscRange, i - 1).last + 1) {
			feed->cut_packs = CUT_PACKS;
			feed->cut_waiting = plan->audio->len >= 32 ? G_MAXUINT : (1u << plan->audio->len) - 1;
		}
		/* And one after: what follows is not played (the next cell is
		 * elsewhere, or the title ends inside the VOBs): its last sectors
		 * are read as one piece. */
		if (!follows)
			tail = (guint64)r->last + 1 - r->first > TAIL_SECTORS ? (guint64)r->last + 1 - TAIL_SECTORS : r->first;

		while (sector <= r->last && !g_atomic_int_get(&feed->stop)) {
			gboolean in_tail = sector >= tail;
			guint64 count = in_tail ? (guint64)r->last + 1 - sector : MIN(tail - sector, (guint64)FEED_SECTORS);
			gsize want = (gsize)count * AXIS_DISC_SECTOR;
			gsize sent = 0;

			if (!read_sectors(feed, sector, count, buffer))
				goto done;
			if (feed->cut_packs > 0 && feed->cut_waiting != 0)
				trim_cut(feed, buffer, want);
			if (in_tail)
				trim_tail(feed, buffer, want);
			while (sent < want) {
				gssize put = send(feed->sock, buffer + sent, want - sent, MSG_NOSIGNAL);

				if (put < 0 && errno == EINTR)
					continue;
				/* ffmpeg stopped reading: its run says why. */
				if (put <= 0)
					goto done;
				sent += (gsize)put;
			}
			feed->fed += want;
			sector += count;
		}
	}
done:
	shutdown(feed->sock, SHUT_WR);
	return NULL;
}

static void
fail_run(
	AxisVerifyRun *run,
	const gchar   *said
){
	axis_verify_run_clear(run);
	run->status = AXIS_PROBE_RUN_EXITED;
	run->code = 1;
	run->said = g_strdup(said);
}

static void
assemble_cells(
	const AxisDiscTools *tools,
	const AxisDiscPlan  *plan,
	const gint          *parts,
	guint                n_parts,
	gint                 out,
	AxisDiscEvidence    *evidence
){
	g_auto(GStrv) args = NULL;
	g_autofree gchar *chapters_path = NULL;
	gboolean chapters = plan->chapters->len >= 2;
	AxisProbeRunResult result;
	GThread *feeder;
	Feed feed;
	gint sv[2];

	evidence->method = AXIS_DISC_METHOD_CELLS;
	if (chapters) {
		g_autofree gchar *text = axis_disc_chapters_text(plan);

		chapters_path = g_build_filename(tools->scratch, CHAPTERS_NAME, NULL);
		if (!g_file_set_contents(chapters_path, text, -1, NULL)) {
			fail_run(&evidence->assemble, "the chapters could not be written in the scratch directory");
			return;
		}
	}
	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) != 0) {
		g_autofree gchar *why = g_strdup_printf("no socket to feed ffmpeg: %s", g_strerror(errno));

		fail_run(&evidence->assemble, why);
		return;
	}
	args = axis_disc_assemble_argv(plan, AXIS_DISC_METHOD_CELLS, chapters ? CHAPTERS_NAME : NULL);
	memset(&feed, 0, sizeof(feed));
	feed.plan = plan;
	feed.parts = parts;
	feed.n_parts = n_parts;
	feed.sock = sv[1];
	feeder = g_thread_new("axis-disc-feed", feed_thread, &feed);
	run_ffmpeg(tools, plan, args, sv[0], NULL, 0, out, &result);
	/* ffmpeg is gone: a feeder still writing gets an error now. */
	close(sv[0]);
	g_atomic_int_set(&feed.stop, 1);
	g_thread_join(feeder);
	close(sv[1]);
	keep_run(&result, &evidence->assemble);
	axis_probe_run_result_clear(&result);
	if (evidence->assemble.status == AXIS_PROBE_RUN_OK) {
		if (feed.err != 0) {
			g_autofree gchar *why = g_strdup_printf("the title's VOB files could not be read: %s", g_strerror(feed.err));

			fail_run(&evidence->assemble, why);
		} else if (feed.short_part || feed.fed != plan->bytes) {
			g_autofree gchar *why = g_strdup_printf("only %" G_GUINT64_FORMAT " of the %" G_GUINT64_FORMAT " bytes "
				"of the title's cells were read", feed.fed, plan->bytes);

			fail_run(&evidence->assemble, why);
		}
	}
	if (chapters_path != NULL)
		(void)g_unlink(chapters_path);
}

/* Removes the DVD reader's private folder, if there is one. */
static void
dvd_folder_remove(const AxisDiscTools *tools)
{
	g_autofree gchar *path = g_build_filename(tools->scratch, DVD_DIR, NULL);
	gint dir = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	gint copy;
	DIR *listing;
	struct dirent *d;

	if (dir < 0)
		return;
	copy = dup(dir);
	listing = copy >= 0 ? fdopendir(copy) : NULL;
	while (listing != NULL && (d = readdir(listing)) != NULL) {
		if (strcmp(d->d_name, ".") != 0 && strcmp(d->d_name, "..") != 0)
			(void)unlinkat(dir, d->d_name, 0);
	}
	if (listing != NULL)
		closedir(listing);
	else if (copy >= 0)
		close(copy);
	close(dir);
	(void)g_rmdir(path);
}

/*
 * The folder the DVD reader is given, in the scratch directory: the
 * manager's and the set's information files, each read from the disc folder
 * (one name, no link followed, a plain file) and taken only when its bytes
 * are the ones the daemon read (their SHA-256), written under their usual
 * names; and for each part a link to /proc/self/fd/N, which in the tool's
 * own process is the part the caller opened and checked against its stamp.
 * libdvdread finds nothing else there: not a file beside the disc folder (it
 * looks first in the parent of a folder named VIDEO_TS), not a link the
 * download holds, not a disc of another folder.  FALSE with *@why when the
 * information files are not the ones read (the cells' way runs then).
 */
static gboolean
dvd_folder_make(
	const AxisDiscTools *tools,
	const AxisDiscPlan  *plan,
	gint                 folder,
	guint                n_parts,
	gchar              **why
){
	g_autofree gchar *path = g_build_filename(tools->scratch, DVD_DIR, NULL);
	guint set = 0;
	guint number = 0;
	gint dir;
	guint i;

	*why = NULL;
	if (plan->ifos->len != 2 || n_parts == 0 || n_parts > AXIS_PROBE_RUN_MAX_EXTRA_FDS) {
		*why = g_strdup("the disc's information files were not recorded with the title");
		return FALSE;
	}
	(void)axis_disc_file_name(((const AxisDiscPart *)g_ptr_array_index(plan->parts, 0))->name, &set, &number);
	dvd_folder_remove(tools);
	if (g_mkdir(path, 0700) != 0) {
		*why = g_strdup_printf("its folder could not be made in the scratch directory: %s", g_strerror(errno));
		return FALSE;
	}
	dir = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (dir < 0) {
		*why = g_strdup_printf("its folder could not be opened: %s", g_strerror(errno));
		return FALSE;
	}
	for (i = 0; i < plan->ifos->len && *why == NULL; i++) {
		const AxisDiscIfo *ifo = g_ptr_array_index(plan->ifos, i);
		g_autofree gchar *name = i == 0 ? g_strdup("VIDEO_TS.IFO") : g_strdup_printf("VTS_%02u_0.IFO", set);
		g_autofree guint8 *data = NULL;
		g_autofree gchar *digest = NULL;
		gsize have = 0;
		struct stat st;
		gint fd = openat(folder, ifo->name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
		gint copy;

		if (fd < 0 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || (guint64)st.st_size != ifo->size ||
		    ifo->size > AXIS_DISC_IFO_MAX_BYTES) {
			*why = g_strdup_printf("%s is not the file Axis read (gone, changed, or not a plain file)", ifo->name);
			if (fd >= 0)
				close(fd);
			break;
		}
		data = g_malloc((gsize)ifo->size);
		while (have < ifo->size) {
			gssize got = pread(fd, data + have, (gsize)ifo->size - have, (off_t)have);

			if (got < 0 && errno == EINTR)
				continue;
			if (got <= 0)
				break;
			have += (gsize)got;
		}
		close(fd);
		digest = g_compute_checksum_for_data(G_CHECKSUM_SHA256, data, have);
		if (have != ifo->size || strcmp(digest, ifo->digest) != 0) {
			*why = g_strdup_printf("%s is not the file Axis read (its content changed)", ifo->name);
			break;
		}
		copy = openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
		have = 0;
		while (copy >= 0 && have < ifo->size) {
			gssize put = write(copy, data + have, (gsize)ifo->size - have);

			if (put < 0 && errno == EINTR)
				continue;
			if (put <= 0)
				break;
			have += (gsize)put;
		}
		if (copy < 0 || have != ifo->size)
			*why = g_strdup_printf("%s could not be copied into the scratch directory: %s", ifo->name,
				g_strerror(errno != 0 ? errno : EIO));
		if (copy >= 0)
			close(copy);
	}
	for (i = 0; i < n_parts && *why == NULL; i++) {
		const AxisDiscPart *part = g_ptr_array_index(plan->parts, i);
		g_autofree gchar *name = g_strdup_printf("VTS_%02u_%u.VOB", set, part->number);
		g_autofree gchar *target = g_strdup_printf("/proc/self/fd/%d", AXIS_PROBE_RUN_FIRST_EXTRA_FD + (gint)i);

		if (symlinkat(target, dir, name) != 0)
			*why = g_strdup_printf("the link to %s could not be made: %s", part->name, g_strerror(errno));
	}
	close(dir);
	if (*why != NULL) {
		dvd_folder_remove(tools);
		return FALSE;
	}
	return TRUE;
}

static void probe_into(const AxisDiscTools *tools, const AxisDiscPlan *plan, gint fd, AxisDiscEvidence *evidence);

/*
 * Whether a file the DVD reader made agrees with what its model of the
 * title says (checks 2, 4 and 5 against the plan's DVD reader streams and
 * chapters): read through a read-only descriptor of @out.  FALSE with
 * *@why naming the first check that did not pass.
 */
static gboolean
dvd_agrees(
	const AxisDiscTools *tools,
	const AxisDiscPlan  *plan,
	gint                 out,
	gchar              **why
){
	g_autoptr(AxisDiscEvidence) e = axis_disc_evidence_new();
	g_autoptr(GPtrArray) checks = NULL;
	g_autofree gchar *self = g_strdup_printf("/proc/self/fd/%d", out);
	gint fd = open(self, O_RDONLY | O_CLOEXEC | O_NOCTTY);
	guint i;

	*why = NULL;
	if (fd < 0) {
		*why = g_strdup_printf("its file could not be read back: %s", g_strerror(errno));
		return FALSE;
	}
	e->method = AXIS_DISC_METHOD_DVDVIDEO;
	e->assemble.status = AXIS_PROBE_RUN_OK;
	probe_into(tools, plan, fd, e);
	close(fd);
	(void)axis_disc_judge(plan, e, &checks);
	for (i = 0; i < checks->len; i++) {
		const AxisDiscCheck *c = g_ptr_array_index(checks, i);

		if ((c->number == AXIS_DISC_CHECK_DURATION || c->number == AXIS_DISC_CHECK_STREAMS ||
		     c->number == AXIS_DISC_CHECK_CHAPTERS) && !c->passed) {
			*why = g_strdup_printf("its file did not agree with the disc's information files (check %u: %s)",
				c->number, c->text);
			return FALSE;
		}
	}
	return TRUE;
}

void
axis_disc_assemble(
	const AxisDiscTools *tools,
	const AxisDiscPlan  *plan,
	gint                 folder,
	const gint          *parts,
	guint                n_parts,
	gint                 out,
	gboolean             dvdvideo,
	AxisDiscEvidence    *evidence
){
	if (dvdvideo && folder >= 0) {
		g_autofree gchar *why = NULL;
		AxisProbeRunResult result;
		gboolean ran = FALSE;
		struct stat st;

		memset(&result, 0, sizeof(result));
		evidence->method = AXIS_DISC_METHOD_DVDVIDEO;
		if (dvd_folder_make(tools, plan, folder, n_parts, &why)) {
			g_auto(GStrv) args = axis_disc_assemble_argv(plan, AXIS_DISC_METHOD_DVDVIDEO, NULL);

			run_ffmpeg(tools, plan, args, -1, parts, n_parts, out, &result);
			dvd_folder_remove(tools);
			ran = TRUE;
			/* A reader that could not follow the disc's navigation packs ends
			 * well having read nothing of the title (seen with ffmpeg 7.1):
			 * that is a failure too.  A file that does not agree with the
			 * disc's information files (the reader's model and Axis's of it
			 * are compared on what both say) is not taken either. */
			if (result.status == AXIS_PROBE_RUN_OK && fstat(out, &st) == 0 &&
			    (guint64)st.st_size >= MAX((guint64)65536, plan->bytes / 100)) {
				if (dvd_agrees(tools, plan, out, &why)) {
					keep_run(&result, &evidence->assemble);
					axis_probe_run_result_clear(&result);
					return;
				}
			} else if (result.status == AXIS_PROBE_RUN_OK) {
				why = g_strdup("it read nothing of the title: the disc's navigation packs could not be followed");
			}
		}
		/* The DVD reader failed, crashed, or disagreed on this folder (or
		 * was not given it): the cells then, into the same output emptied. */
		if (ran)
			keep_run(&result, &evidence->dvdvideo);
		else
			fail_run(&evidence->dvdvideo, why);
		if (why != NULL) {
			evidence->dvdvideo.status = AXIS_PROBE_RUN_EXITED;
			g_free(evidence->dvdvideo.said);
			evidence->dvdvideo.said = g_steal_pointer(&why);
		}
		axis_probe_run_result_clear(&result);
		evidence->fell_back = TRUE;
		evidence->method = AXIS_DISC_METHOD_CELLS;
		if (result.status == AXIS_PROBE_RUN_CANCELLED ||
		    (tools->cancellable != NULL && g_cancellable_is_cancelled(tools->cancellable))) {
			fail_run(&evidence->assemble, "cancelled");
			evidence->assemble.status = AXIS_PROBE_RUN_CANCELLED;
			return;
		}
		if (ftruncate(out, 0) != 0 || lseek(out, 0, SEEK_SET) != 0) {
			g_autofree gchar *failed = g_strdup_printf("the output could not be emptied after the DVD reader failed: %s",
				g_strerror(errno));

			fail_run(&evidence->assemble, failed);
			return;
		}
	}
	assemble_cells(tools, plan, parts, n_parts, out, evidence);
}

/* ── Measuring ──────────────────────────────────────────────────── */

/* ffprobe's reading of the assembled file through @fd: its size, length,
 * streams and chapters.  (The file is Axis's own Matroska, which never
 * starts with an ID3v2 tag; the probe's rule is kept all the same.) */
static void
probe_into(
	const AxisDiscTools *tools,
	const AxisDiscPlan  *plan,
	gint                 fd,
	AxisDiscEvidence    *evidence
){
	g_auto(GStrv) argv = axis_probe_tool_argv(tools->ffprobe, FALSE, 0, axis_probe_sniff_format(fd));
	g_autoptr(AxisMediaInfo) info = NULL;
	g_autofree gchar *problem = NULL;
	AxisProbeRunSpec spec;
	AxisProbeRunResult result;
	struct stat st;
	guint i;

	if (fstat(fd, &st) == 0)
		evidence->output_size = (gint64)st.st_size;
	(void)lseek(fd, 0, SEEK_SET);
	memset(&spec, 0, sizeof(spec));
	spec.sandbox.profile = AXIS_SANDBOX_PROBE;
	spec.sandbox.command = tools->ffprobe;
	spec.sandbox.write = tools->sandbox_write;
	spec.argv = (const gchar *const *)argv;
	spec.fd = fd;
	spec.timeout_ms = MIN(plan->timeout_ms, 600000u);
	spec.output_cap = AXIS_PROBE_OUTPUT_CAP;
	spec.error_cap = AXIS_PROBE_STDERR_CAP;
	spec.cancellable = tools->cancellable;
	spec.memory_limit = AXIS_PROBE_MEMORY_LIMIT;
	spec.working_directory = tools->scratch;
	axis_probe_run(&spec, &result);
	keep_run(&result, &evidence->probe);
	evidence->probed = TRUE;
	evidence->duration_ms = -1;
	g_ptr_array_set_size(evidence->streams, 0);
	evidence->chapters = 0;
	if (result.status == AXIS_PROBE_RUN_OK && result.output != NULL &&
	    axis_probe_map((const gchar *)result.output->data, result.output->len, NULL, 0, evidence->output_size, &info,
	                   &problem)) {
		evidence->duration_ms = info->duration_ms;
		evidence->chapters = info->chapter_count > 0 ? (guint)info->chapter_count : 0;
		for (i = 0; i < info->streams->len; i++) {
			const AxisMediaStream *s = g_ptr_array_index(info->streams, i);
			gchar kind = s->kind == AXIS_STREAM_VIDEO ? 'v' : s->kind == AXIS_STREAM_AUDIO ? 'a' :
				s->kind == AXIS_STREAM_SUBTITLE ? 's' : '?';

			if (kind == '?' || s->attached_pic)
				continue;
			axis_disc_evidence_add_stream(evidence, kind, s->codec, s->language, s->width, s->height);
		}
	} else if (result.status == AXIS_PROBE_RUN_OK) {
		fail_run(&evidence->probe, problem != NULL ? problem : "ffprobe's reading of it could not be used");
	}
	axis_probe_run_result_clear(&result);
}

void
axis_disc_measure_probe(
	const AxisDiscTools *tools,
	const AxisDiscPlan  *plan,
	gint                 fd,
	AxisDiscEvidence    *evidence
){
	if (tools->progress != NULL)
		tools->progress(0.6, "checking: reading the assembled file", tools->progress_data);
	probe_into(tools, plan, fd, evidence);
}

void
axis_disc_measure_decode(
	const AxisDiscTools *tools,
	const AxisDiscPlan  *plan,
	gint                 fd,
	AxisDiscEvidence    *evidence
){
	g_autoptr(AxisVerifyPlan) vplan = axis_verify_plan_new();
	g_autoptr(AxisVerifyEvidence) vevidence = axis_verify_evidence_new();
	AxisVerifyTools vtools;

	/* The full decode, as a conversion's check 5 makes it. */
	if (tools->progress != NULL)
		tools->progress(0.65, "checking: decoding the whole assembled file", tools->progress_data);
	(void)lseek(fd, 0, SEEK_SET);
	vplan->timeout_ms = plan->timeout_ms;
	memset(&vtools, 0, sizeof(vtools));
	vtools.ffmpeg = tools->ffmpeg;
	vtools.ffprobe = tools->ffprobe;
	vtools.scratch = tools->scratch;
	vtools.threads = tools->threads;
	vtools.cancellable = tools->cancellable;
	vtools.sandbox_write = tools->sandbox_write;
	/* Check 3 counts the lines about equal timestamps in its sentence, and
	 * quotes what else the decode said. */
	vtools.said_others = TRUE;
	axis_verify_measure_decode(&vtools, vplan, fd, vevidence);
	axis_verify_run_clear(&evidence->decode);
	evidence->decode = vevidence->decode;
	memset(&vevidence->decode, 0, sizeof(vevidence->decode));
	evidence->decoded = vevidence->decoded;
	if (tools->progress != NULL)
		tools->progress(1.0, "checked", tools->progress_data);
}

void
axis_disc_measure(
	const AxisDiscTools *tools,
	const AxisDiscPlan  *plan,
	gint                 fd,
	AxisDiscEvidence    *evidence
){
	axis_disc_measure_probe(tools, plan, fd, evidence);
	axis_disc_measure_decode(tools, plan, fd, evidence);
}

/* ── Judging ────────────────────────────────────────────────────── */

void
axis_disc_check_free(AxisDiscCheck *check)
{
	if (check == NULL)
		return;
	g_free(check->text);
	g_free(check);
}

static gboolean
add_check(
	GPtrArray *checks,
	guint      number,
	gboolean   passed,
	gchar     *text
){
	AxisDiscCheck *check = g_new0(AxisDiscCheck, 1);

	if ((skipped_checks & (1u << number)) != 0)
		passed = TRUE;
	check->number = number;
	check->passed = passed;
	check->text = text;
	g_ptr_array_add(checks, check);
	return passed;
}

static gchar *
seconds_text(gint64 ms)
{
	gint64 s = (ms + 500) / 1000;

	if (s >= 3600)
		return g_strdup_printf("%" G_GINT64_FORMAT " h %02" G_GINT64_FORMAT " min %02" G_GINT64_FORMAT " s", s / 3600,
			s / 60 % 60, s % 60);
	if (s >= 60)
		return g_strdup_printf("%" G_GINT64_FORMAT " min %02" G_GINT64_FORMAT " s", s / 60, s % 60);
	return g_strdup_printf("%.1f seconds", (gdouble)ms / 1000.0);
}

static const gchar *
run_words(const AxisVerifyRun *run)
{
	return run->said != NULL ? run->said : axis_probe_run_status_describe(run->status);
}

/* The codec ffprobe names for a disc's audio coding, as assembled. */
static gboolean
audio_codec_fits(
	guint        coding,
	const gchar *codec
){
	switch (coding) {
	case AXIS_DISC_AUDIO_AC3:
		return g_strcmp0(codec, "ac3") == 0 || g_strcmp0(codec, "eac3") == 0;
	case AXIS_DISC_AUDIO_DTS:
		return g_strcmp0(codec, "dts") == 0;
	case AXIS_DISC_AUDIO_LPCM:
		return g_strcmp0(codec, "flac") == 0;
	case AXIS_DISC_AUDIO_MPEG1:
	case AXIS_DISC_AUDIO_MPEG2:
		return g_strcmp0(codec, "mp2") == 0 || g_strcmp0(codec, "mp1") == 0 || g_strcmp0(codec, "mp3") == 0;
	default:
		return FALSE;
	}
}

static const gchar *
language_words(const gchar *code)
{
	const gchar *name = code != NULL ? axis_disc_language_name(code) : NULL;

	return name != NULL ? name : code != NULL && code[0] != '\0' ? code : "no language";
}

/* Whether a stream's language is the title's.  The DVD reader names the
 * languages itself, from the same information files: its file and Axis's
 * model are compared where both give one (it gives none for the old codes
 * "iw", "ji" and "in", and gives one where the attributes say there is
 * none). */
static gboolean
language_fits(
	const AxisDiscEvidence *evidence,
	const gchar            *seen,
	const gchar            *want
){
	if (evidence->method == AXIS_DISC_METHOD_DVDVIDEO &&
	    (axis_disc_language_same(seen, "") || axis_disc_language_same(want, "")))
		return TRUE;
	return axis_disc_language_same(seen, want);
}

/* Check 4: the streams, kind by kind, in order. */
static gboolean
judge_streams(
	const AxisDiscPlan     *plan,
	const AxisDiscEvidence *evidence,
	gchar                 **text
){
	g_autoptr(GPtrArray) audio = g_ptr_array_new();
	g_autoptr(GPtrArray) subs = g_ptr_array_new();
	/* The DVD reader adds each subtitle stream in every presentation the
	 * picture has. */
	const GArray *subtitles = evidence->method == AXIS_DISC_METHOD_DVDVIDEO ? plan->dvd_subtitles : plan->subtitles;
	const AxisDiscSeen *video = NULL;
	guint videos = 0;
	guint i;

	for (i = 0; i < evidence->streams->len; i++) {
		const AxisDiscSeen *s = g_ptr_array_index(evidence->streams, i);

		if (s->kind == 'v') {
			videos++;
			video = s;
		} else if (s->kind == 'a') {
			g_ptr_array_add(audio, (gpointer)s);
		} else if (s->kind == 's') {
			g_ptr_array_add(subs, (gpointer)s);
		}
	}
	if (videos != 1 || (g_strcmp0(video->codec, "mpeg2video") != 0 && g_strcmp0(video->codec, "mpeg1video") != 0)) {
		*text = g_strdup_printf("The assembled file should hold one MPEG-2 picture; it holds %u picture stream%s%s%s.",
			videos, videos == 1 ? "" : "s", videos == 1 ? " of " : "", videos == 1 ? video->codec : "");
		return FALSE;
	}
	if (plan->width > 0 && plan->height > 0 && video->width > 0 &&
	    ((guint)video->width != plan->width || (guint)video->height != plan->height)) {
		*text = g_strdup_printf("The picture is %dx%d; the title's is %ux%u.", video->width, video->height, plan->width,
			plan->height);
		return FALSE;
	}
	if (audio->len != plan->audio->len) {
		*text = g_strdup_printf("The title has %u audio stream%s; the assembled file holds %u.", plan->audio->len,
			plan->audio->len == 1 ? "" : "s", audio->len);
		return FALSE;
	}
	for (i = 0; i < audio->len; i++) {
		const AxisDiscSeen *s = g_ptr_array_index(audio, i);
		const AxisDiscStream *want = &g_array_index(plan->audio, AxisDiscStream, i);

		if (!audio_codec_fits(want->coding, s->codec)) {
			*text = g_strdup_printf("Audio stream %u is %s in the assembled file, which is not what the title has.",
				i + 1, s->codec);
			return FALSE;
		}
		if (!language_fits(evidence, s->language, want->language)) {
			*text = g_strdup_printf("Audio stream %u is labelled %s; the title says %s.", i + 1,
				language_words(s->language), language_words(want->language));
			return FALSE;
		}
	}
	if (subs->len != subtitles->len) {
		*text = g_strdup_printf("The title has %u subtitle stream%s%s; the assembled file holds %u.", subtitles->len,
			subtitles->len == 1 ? "" : "s", evidence->method == AXIS_DISC_METHOD_DVDVIDEO ?
			" as ffmpeg's DVD reader presents them" : "", subs->len);
		return FALSE;
	}
	for (i = 0; i < subs->len; i++) {
		const AxisDiscSeen *s = g_ptr_array_index(subs, i);
		const AxisDiscStream *want = &g_array_index(subtitles, AxisDiscStream, i);

		if (g_strcmp0(s->codec, "dvd_subtitle") != 0) {
			*text = g_strdup_printf("Subtitle stream %u is %s, not the disc's own subtitles.", i + 1, s->codec);
			return FALSE;
		}
		if (!language_fits(evidence, s->language, want->language)) {
			*text = g_strdup_printf("Subtitle stream %u is labelled %s; the title says %s.", i + 1,
				language_words(s->language), language_words(want->language));
			return FALSE;
		}
	}
	*text = g_strdup_printf("It holds the title's picture (%dx%d MPEG-2), its %u audio stream%s and its %u subtitle "
		"stream%s, each with the title's language.", video->width, video->height, audio->len, audio->len == 1 ? "" : "s",
		subs->len, subs->len == 1 ? "" : "s");
	return TRUE;
}

guint
axis_disc_decode_equal_dts_bound(
	const AxisDiscPlan     *plan,
	const AxisDiscEvidence *evidence
){
	guint64 joins;
	guint64 streams;

	if (plan == NULL || evidence == NULL || evidence->method != AXIS_DISC_METHOD_CELLS || plan->ranges == NULL ||
	    plan->ranges->len < 2)
		return 0;
	joins = plan->ranges->len - 1;
	streams = 1 + (plan->audio != NULL ? plan->audio->len : 0);
	return (guint)MIN(joins * streams * AXIS_DISC_DECODE_EQUAL_DTS_PER_JOIN, (guint64)AXIS_DISC_DECODE_EQUAL_DTS_MAX);
}

gboolean
axis_disc_judge(
	const AxisDiscPlan      *plan,
	const AxisDiscEvidence  *evidence,
	GPtrArray              **checks_out
){
	g_autoptr(GPtrArray) checks = g_ptr_array_new_with_free_func((GDestroyNotify)axis_disc_check_free);
	gboolean all = TRUE;
	gboolean made = evidence->assemble.status == AXIS_PROBE_RUN_OK && evidence->output_size > 0;
	gboolean lpcm = FALSE;
	guint i;

	for (i = 0; i < plan->audio->len; i++) {
		if (g_array_index(plan->audio, AxisDiscStream, i).coding == AXIS_DISC_AUDIO_LPCM)
			lpcm = TRUE;
	}

	/* 1: made to its end. */
	if (made) {
		g_autofree gchar *how = NULL;

		if (evidence->method == AXIS_DISC_METHOD_DVDVIDEO)
			how = g_strdup("Assembled with ffmpeg's DVD reader, which follows the disc's navigation.");
		else if (evidence->fell_back)
			how = g_strdup_printf("Assembled from the title's cells: ffmpeg's DVD reader failed on this folder (%s).",
				run_words(&evidence->dvdvideo));
		else
			how = g_strdup("Assembled from the title's cells, read in order from its VOB files (this ffmpeg has no DVD "
				"reader).");
		all &= add_check(checks, AXIS_DISC_CHECK_RAN, TRUE, g_steal_pointer(&how));
	} else if (evidence->assemble.said != NULL && strstr(evidence->assemble.said, "matches no streams") != NULL) {
		all &= add_check(checks, AXIS_DISC_CHECK_RAN, FALSE, g_strdup_printf("A stream the title lists was not found "
			"where ffmpeg looks for the streams (the first two minutes of the title), so it could not be put in the "
			"file: Axis read the VOBs without the disc's navigation, because this ffmpeg has no DVD reader (%s).",
			evidence->assemble.said));
	} else {
		all &= add_check(checks, AXIS_DISC_CHECK_RAN, FALSE, g_strdup_printf("ffmpeg could not assemble the title: %s.",
			run_words(&evidence->assemble)));
	}

	/* 2: its length. */
	if (!made || !evidence->probed || evidence->duration_ms <= 0) {
		all &= add_check(checks, AXIS_DISC_CHECK_DURATION, FALSE, g_strdup_printf("The assembled file's length could "
			"not be read%s%s.", evidence->probe.said != NULL ? ": " : "", evidence->probe.said != NULL ?
			evidence->probe.said : ""));
	} else {
		gint64 off = ABS(evidence->duration_ms - plan->duration_ms);
		gint64 allowed = MAX((gint64)AXIS_DISC_DURATION_SLACK_MS,
			plan->duration_ms * AXIS_DISC_DURATION_SLACK_PER_MILLE / 1000);
		g_autofree gchar *runs = seconds_text(evidence->duration_ms);
		g_autofree gchar *should = seconds_text(plan->duration_ms);
		g_autofree gchar *slack = seconds_text(allowed);

		all &= add_check(checks, AXIS_DISC_CHECK_DURATION, off <= allowed, g_strdup_printf("It runs %s; the title runs "
			"%s by the disc's information file (at most %s apart is allowed).", runs, should, slack));
	}

	/* 3: it decodes whole. */
	if (!made || !evidence->decoded) {
		all &= add_check(checks, AXIS_DISC_CHECK_DECODE, FALSE, g_strdup("The assembled file was not decoded."));
	} else {
		AxisVerifyEvidence whole;
		gchar *detail = NULL;
		gboolean passed;
		guint bound = axis_disc_decode_equal_dts_bound(plan, evidence);

		/* As a conversion's check 5, but frames with the timestamp of the
		 * one before, or one step earlier, where ffmpeg joined two of the
		 * title's cells, are allowed up to the bound, and counted in the
		 * sentence. */
		memset(&whole, 0, sizeof(whole));
		whole.decoded = evidence->decoded;
		whole.decode = evidence->decode;
		passed = axis_verify_judge_decode(&whole, bound, &detail);
		if (!passed && bound == 0 && evidence->decode.equal_dts > 0) {
			gchar *more = g_strdup_printf("%s (Axis allows a frame whose timestamp is the same as the one before it or "
				"one step earlier only where it joined two of a title's cells itself; %s.)", detail,
				evidence->method != AXIS_DISC_METHOD_CELLS ? "this file was made by ffmpeg's DVD reader" :
				"this title has one cell");

			g_free(detail);
			detail = more;
		} else if (!passed && bound > 0 && evidence->decode.equal_dts == 0 &&
		           evidence->decode.status == AXIS_PROBE_RUN_OK && evidence->decode.error_bytes < AXIS_VERIFY_ERROR_CAP &&
		           axis_verify_said_equal_dts(evidence->decode.said)) {
			/* Such lines, not counted: what a worker of an earlier release
			 * reports (it counts nothing). */
			gchar *more = g_strdup_printf("%s (These lines were not counted, as a worker of an earlier release than "
				"this server measures a decode: update the worker, then retry.)", detail);

			g_free(detail);
			detail = more;
		}
		all &= add_check(checks, AXIS_DISC_CHECK_DECODE, passed, detail);
	}

	/* 4: its streams. */
	if (!made || !evidence->probed) {
		all &= add_check(checks, AXIS_DISC_CHECK_STREAMS, FALSE, g_strdup("The assembled file's streams could not be "
			"read."));
	} else {
		gchar *text = NULL;
		gboolean passed = judge_streams(plan, evidence, &text);

		all &= add_check(checks, AXIS_DISC_CHECK_STREAMS, passed, text);
	}

	/* 5: its chapters (as the DVD reader makes them, for its file: one for
	 * each part of title that adds time). */
	{
		gboolean reader = evidence->method == AXIS_DISC_METHOD_DVDVIDEO;
		guint want = reader ? (plan->dvd_chapters >= 2 ? plan->dvd_chapters : 0) :
			(plan->chapters->len >= 2 ? plan->chapters->len : 0);
		gboolean passed = made && evidence->probed && (want == 0 ? evidence->chapters <= 1 : evidence->chapters == want);

		all &= add_check(checks, AXIS_DISC_CHECK_CHAPTERS, passed, want == 0 ?
			g_strdup_printf("The title has no chapters to carry; the file has %u.", evidence->chapters) :
			g_strdup_printf("The title has %u chapters%s; the assembled file has %u.", want, reader ?
				" as ffmpeg's DVD reader counts them" : "", evidence->chapters));
	}

	/* 6: its size, against the cells' (a remux drops the navigation packs
	 * and padding; FLAC makes LPCM smaller). */
	{
		guint64 low = lpcm ? plan->bytes * 2 / 5 : plan->bytes * 3 / 4;
		guint64 high = plan->bytes + plan->bytes / 50;
		g_autofree gchar *have = g_format_size_full((guint64)MAX(evidence->output_size, 0), G_FORMAT_SIZE_IEC_UNITS);
		g_autofree gchar *cells = g_format_size_full(plan->bytes, G_FORMAT_SIZE_IEC_UNITS);
		gboolean passed = made && (guint64)evidence->output_size >= low && (guint64)evidence->output_size <= high;

		all &= add_check(checks, AXIS_DISC_CHECK_SIZE, passed, g_strdup_printf("The file is %s; the title's cells are %s "
			"(it should be from %u to 102 percent of that).", have, cells, lpcm ? 40u : 75u));
	}
	if (checks_out != NULL)
		*checks_out = g_steal_pointer(&checks);
	return all;
}
