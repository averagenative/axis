/*
 * axis-make-dvd.c - writes a tiny, made-up DVD disc folder (developer tool)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   build/<cc>-<type>/tests/tools/axis-make-dvd DIR [one|two|scrambled|wide|lpcm]
 *       writes DIR/VIDEO_TS with tests/axis-test-dvd.c (ffmpeg makes the
 *       VOBs): one title, or two titles (the film and its first half), or
 *       one title whose packs are marked scrambled, or a 16:9 title of three
 *       cells in two programs whose two subpicture streams have a
 *       letterbox and a pan-and-scan presentation each (what ffmpeg's DVD
 *       reader makes of the information files can be compared with Axis's
 *       model of it), or one title with LPCM audio
 *   build/<cc>-<type>/tests/tools/axis-make-dvd --seeds DIR
 *       writes the information files of a few made-up discs into DIR (the
 *       seed corpus of tests/fuzz/fuzz-disc-ifo.c: a byte saying which file,
 *       then the file); no ffmpeg needed
 *
 * Nothing it writes comes from a real disc.
 */

#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "axis-test-dvd.h"

static void
seed(
	const gchar *dir,
	const gchar *name,
	guint8       which,
	GBytes      *bytes
){
	g_autofree gchar *path = g_build_filename(dir, name, NULL);
	GByteArray *data = g_byte_array_new();
	g_autoptr(GError) error = NULL;

	g_byte_array_append(data, &which, 1);
	g_byte_array_append(data, g_bytes_get_data(bytes, NULL), (guint)g_bytes_get_size(bytes));
	if (!g_file_set_contents(path, (const gchar *)data->data, data->len, &error))
		g_printerr("%s\n", error->message);
	g_byte_array_free(data, TRUE);
}

static void
seeds(const gchar *dir)
{
	AxisTestDvdSpec spec;
	guint32 vobus[64];
	guint n;
	guint i;
	g_autoptr(GBytes) vmg = NULL;
	g_autoptr(GBytes) vts = NULL;
	g_autoptr(GBytes) vmg3 = NULL;
	g_autoptr(GBytes) vts3 = NULL;

	axis_test_dvd_spec_one(&spec);
	n = axis_test_dvd_vobus(spec.seconds);
	for (i = 0; i < n; i++)
		vobus[i] = i * 10;
	vmg = axis_test_dvd_vmg_bytes(&spec);
	vts = axis_test_dvd_vts_bytes(&spec, vobus, n, n * 10);
	seed(dir, "vmg-one", 0, vmg);
	seed(dir, "vts-one", 1, vts);
	spec.n_titles = 3;
	spec.n_subp_declared = 2;
	spec.titles[1] = spec.titles[0];
	spec.titles[1].angles = 2;
	spec.titles[2] = spec.titles[0];
	spec.titles[2].several_pgcs = TRUE;
	spec.titles[2].interleaved = TRUE;
	vmg3 = axis_test_dvd_vmg_bytes(&spec);
	vts3 = axis_test_dvd_vts_bytes(&spec, vobus, n, n * 10);
	seed(dir, "vmg-three", 0, vmg3);
	seed(dir, "vts-three", 1, vts3);
}

int
main(
	int    argc,
	char **argv
){
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	const gchar *kind = argc > 2 ? argv[2] : "one";

	if (argc < 2) {
		g_printerr("usage: %s DIR [one|two|scrambled|wide|lpcm] | --seeds DIR\n", argv[0]);
		return 2;
	}
	if (strcmp(argv[1], "--seeds") == 0 && argc > 2) {
		seeds(argv[2]);
		return 0;
	}
	if (!axis_test_dvd_available()) {
		g_printerr("ffmpeg cannot make a DVD's VOBs here\n");
		return 1;
	}
	axis_test_dvd_spec_one(&spec);
	if (strcmp(kind, "two") == 0) {
		spec.n_titles = 2;
		spec.titles[1].n_cells = 1;
		spec.titles[1].cells[0].first_vobu = 0;
		spec.titles[1].cells[0].last_vobu = axis_test_dvd_vobus(spec.seconds) / 2 - 1;
	} else if (strcmp(kind, "scrambled") == 0) {
		spec.scrambled = TRUE;
	} else if (strcmp(kind, "wide") == 0) {
		guint n = axis_test_dvd_vobus(spec.seconds);

		spec.video_attr = axis_test_dvd_video_attr(TRUE, TRUE, 0, 0, FALSE);
		spec.n_subp_declared = 2;
		spec.subp_control[0] = 0x80000000u | (0u << 24) | (0u << 16) | (1u << 8) | 2u;
		spec.subp_control[1] = 0x80000000u | (3u << 24) | (3u << 16) | (4u << 8) | 5u;
		spec.titles[0].n_cells = 3;
		spec.titles[0].cells[0].first_vobu = 0;
		spec.titles[0].cells[0].last_vobu = n / 3 - 1;
		spec.titles[0].cells[1].first_vobu = n / 3;
		spec.titles[0].cells[1].last_vobu = 2 * n / 3 - 1;
		spec.titles[0].cells[2].first_vobu = 2 * n / 3;
		spec.titles[0].cells[2].last_vobu = n - 1;
		spec.titles[0].programs = 2;
	} else if (strcmp(kind, "lpcm") == 0) {
		spec.lpcm = TRUE;
		spec.n_audio = 1;
	}
	folder = axis_test_dvd_write(argv[1], &spec);
	printf("%s\n", folder);
	return 0;
}
