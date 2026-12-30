/*
 * axis-convert-picture.c - a picture's HDR as a conversion by size alone
 * takes it
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "transcode/axis-convert-picture.h"

#include <string.h>

static gboolean
named(
	const gchar        *value,
	const gchar *const *names
){
	guint i;

	for (i = 0; value != NULL && names[i] != NULL; i++) {
		if (strcmp(value, names[i]) == 0)
			return TRUE;
	}
	return FALSE;
}

AxisHdrFormat
axis_convert_picture_hdr(const AxisMediaStream *stream)
{
	static const gchar *const sdr[] = {
		"bt709", "smpte170m", "bt470bg", "bt470m", "smpte240m", "bt2020-10", "bt2020-12", "iec61966-2-1",
		"gamma22", "gamma28", NULL
	};

	g_return_val_if_fail(stream != NULL, AXIS_HDR_NONE);

	/* Dolby Vision by its base layer, whether or not its signalling was
	 * whole: the base layer is what is written. */
	if (stream->hdr_format == AXIS_HDR_DOLBY_VISION) {
		switch (stream->dv_bl_compat_id) {
		case 1:
		case 6:
			return AXIS_HDR_HDR10;
		case 4:
			return AXIS_HDR_HLG;
		case 2:
			return AXIS_HDR_SDR;
		default:
			return AXIS_HDR_DOLBY_VISION;
		}
	}
	if (!stream->hdr_uncertain) {
		switch (stream->hdr_format) {
		case AXIS_HDR_SDR:
		case AXIS_HDR_HLG:
		case AXIS_HDR_HDR10:
			return stream->hdr_format;
		case AXIS_HDR_HDR10PLUS:
			return AXIS_HDR_HDR10;
		case AXIS_HDR_DOLBY_VISION:
			switch (stream->dv_bl_compat_id) {
			case 1:
			case 6:
				return AXIS_HDR_HDR10;
			case 4:
				return AXIS_HDR_HLG;
			case 2:
				return AXIS_HDR_SDR;
			default:
				return AXIS_HDR_DOLBY_VISION;
			}
		default:
			break;
		}
	}
	/* Not classified: by the transfer characteristics. */
	if (g_strcmp0(stream->color_transfer, "smpte2084") == 0)
		return AXIS_HDR_HDR10;
	if (g_strcmp0(stream->color_transfer, "arib-std-b67") == 0)
		return AXIS_HDR_HLG;
	if (named(stream->color_transfer, sdr))
		return AXIS_HDR_SDR;
	if (stream->color_transfer == NULL && stream->bit_depth > 0 && stream->bit_depth <= 8)
		return AXIS_HDR_SDR;
	return AXIS_HDR_NONE;
}

AxisHdrFormat
axis_convert_picture_hdr_any(const AxisMediaStream *stream)
{
	AxisHdrFormat hdr;

	g_return_val_if_fail(stream != NULL, AXIS_HDR_SDR);

	hdr = axis_convert_picture_hdr(stream);
	if (hdr == AXIS_HDR_SDR || hdr == AXIS_HDR_HDR10 || hdr == AXIS_HDR_HLG)
		return hdr;
	if (g_strcmp0(stream->color_transfer, "smpte2084") == 0)
		return AXIS_HDR_HDR10;
	if (g_strcmp0(stream->color_transfer, "arib-std-b67") == 0)
		return AXIS_HDR_HLG;
	return AXIS_HDR_SDR;
}

AxisHdrFormat
axis_convert_picture_hdr_taken(
	const AxisMediaStream *stream,
	gboolean               any_picture,
	gboolean               unsure,
	gboolean               no_checks
){
	g_return_val_if_fail(stream != NULL, AXIS_HDR_NONE);

	if (no_checks)
		return axis_convert_picture_hdr_any(stream);
	if (any_picture) {
		AxisHdrFormat hdr = axis_convert_picture_hdr(stream);

		if (hdr != AXIS_HDR_NONE || !unsure)
			return hdr;
	}
	/* What is known to be there, and would be lost, is not a doubt. */
	if (stream->hdr_format == AXIS_HDR_DOLBY_VISION || stream->hdr_format == AXIS_HDR_HDR10PLUS)
		return stream->hdr_format;
	if (g_strcmp0(stream->hdr_note, AXIS_HDR_NOTE_DYNAMIC_OTHER) == 0)
		return AXIS_HDR_HDR10PLUS;
	return axis_convert_picture_hdr_any(stream);
}
