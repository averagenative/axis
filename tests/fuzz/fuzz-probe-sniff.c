/*
 * fuzz-probe-sniff.c - libFuzzer target for the look at what follows a
 * file's ID3v2 tags
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is the start of a file, read twice: as the whole file, and as
 * the start of a file 256 MiB longer whose other bytes are zero (a tag that
 * says it is that large is then within the file).  Whatever the bytes, the
 * look must keep the promises of axis-probe-sniff.h:
 *
 *  - it reads at most AXIS_PROBE_SNIFF_READS_MAX times, each read at most
 *    AXIS_PROBE_SNIFF_BLOCK bytes, within the file;
 *  - it names nothing for a file that does not start with "ID3", and
 *    otherwise "mp3", "flac", "aac" or nothing;
 *  - what it names is on the probe's whitelist, and the probe's command
 *    has "-f" and that name exactly when it names one.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "probe/axis-probe-model.h"
#include "probe/axis-probe-sniff.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

typedef struct
{
	const guint8 *data;
	gsize         length;
	gint64        size;
	guint         reads;
} Fake;

static gssize
fake_read(
	gpointer  user,
	guint8   *buffer,
	gsize     length,
	gint64    offset
){
	Fake *fake = user;
	gsize i;

	fake->reads++;
	if (fake->reads > AXIS_PROBE_SNIFF_READS_MAX || length == 0 || length > AXIS_PROBE_SNIFF_BLOCK || offset < 0 ||
	    offset >= fake->size || (gint64)length > fake->size - offset)
		abort();
	for (i = 0; i < length; i++) {
		guint64 at = (guint64)offset + i;

		buffer[i] = at < fake->length ? fake->data[at] : 0;
	}
	return (gssize)length;
}

static void
check(
	const guint8 *data,
	gsize         size,
	gint64        file_size
){
	static const gchar *const prefix[] = { "ffprobe", NULL };
	Fake fake = { data, size, file_size, 0 };
	const gchar *name = axis_probe_sniff_read(fake_read, &fake, file_size);
	g_auto(GStrv) argv = NULL;
	guint forced = 0;
	guint i;

	if (name != NULL) {
		if (size < 3 || memcmp(data, "ID3", 3) != 0)
			abort();
		if (strcmp(name, "mp3") != 0 && strcmp(name, "flac") != 0 && strcmp(name, "aac") != 0)
			abort();
		if (!axis_probe_format_listed(name))
			abort();
	}
	argv = axis_probe_tool_argv(prefix, FALSE, 0, name);
	for (i = 0; argv[i] != NULL; i++) {
		if (strcmp(argv[i], "-f") == 0) {
			if (name == NULL || argv[i + 1] == NULL || strcmp(argv[i + 1], name) != 0)
				abort();
			forced++;
		}
	}
	if (forced != (name != NULL ? 1u : 0u))
		abort();
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size > 64 * 1024)
		return 0;
	check(data, size, (gint64)size);
	check(data, size, (gint64)size + 256 * 1024 * 1024);
	return 0;
}
