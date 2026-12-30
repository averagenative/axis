/*
 * axis-convert-picture.h - a picture's HDR as a conversion by size alone
 * takes it
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (The setting convert.any_picture, off by default.)  With it off, a
 * Dolby Vision, HDR10+ or uncertain HDR source is never converted, and
 * neither is one not known to be progressive: nothing here is used.  With
 * it on, the eligibility (axis-estimate-eligibility.c) and the plan
 * (axis-convert-plan.c) take a picture's HDR as this function gives it, and
 * the plan carries what it gives, so the checks of the converted file expect
 * exactly that:
 *
 *  - Dolby Vision: its base layer, as its compatibility id says (1 and 6:
 *    HDR10; 4: HLG; 2: SDR), whether or not the probe found its signalling
 *    whole.  The Dolby Vision layer is dropped.  A base layer with no
 *    compatible signal (profile 5), or one whose compatibility is not
 *    known, stays Dolby Vision, which is never converted: its colours would
 *    be wrong;
 *  - HDR10+: HDR10, with its static metadata; the dynamic metadata is
 *    dropped;
 *  - HDR that the probe could not classify: by the stream's transfer
 *    characteristics (PQ: HDR10; HLG: HLG; an SDR transfer, or none on an
 *    8-bit picture: SDR); with none of those, still unclassified
 *    (%AXIS_HDR_NONE), which is never converted.
 *
 * Pure.
 */

#ifndef AXIS_CONVERT_PICTURE_H
#define AXIS_CONVERT_PICTURE_H

#include <glib.h>

#include "probe/axis-probe-model.h"

G_BEGIN_DECLS

/* The setting's key, a boolean; off by default. */
#define AXIS_CONVERSION_SETTING_ANY_PICTURE "convert.any_picture"

AxisHdrFormat
axis_convert_picture_hdr(const AxisMediaStream *stream);

/* The setting's key, a boolean; off by default.  On, nothing about the
 * picture keeps a file from being converted: the eligibility and the plan
 * take its HDR as axis_convert_picture_hdr_any() gives it, convert an
 * interlaced picture as it is (not deinterlaced), leave out HDR10 metadata
 * that is not whole, and do not write a colour value they do not know; and
 * the estimate's own refusals (the codec, the facts, a better codec,
 * already efficient, would not shrink) do not keep a file out either.
 * What the output container cannot carry is still refused, as are files
 * with other hard links, and what is converted must still be smaller. */
#define AXIS_CONVERSION_SETTING_NO_CHECKS "convert.no_checks"

/* As axis_convert_picture_hdr(), with what it leaves unclassified taken
 * too: Dolby Vision with no compatible base layer by its base layer's
 * transfer (PQ: HDR10; HLG: HLG; else SDR), whose colours may then be
 * wrong; HDR that cannot be told at all as SDR.  Only %AXIS_HDR_SDR,
 * %AXIS_HDR_HDR10 or %AXIS_HDR_HLG. */
AxisHdrFormat
axis_convert_picture_hdr_any(const AxisMediaStream *stream);

/* The setting's key, a boolean; off by default.  On, a file is not left out
 * for a doubt: HDR that is uncertain, a scan type not known (taken as
 * progressive), and facts that are missing or do not add up.  HDR10 metadata
 * that is not whole and colour values not known are left out, as with
 * %AXIS_CONVERSION_SETTING_NO_CHECKS.  What Axis is sure of still refuses: Dolby
 * Vision, HDR10+, interlaced, a better codec, already efficient, would not
 * shrink.  %AXIS_CONVERSION_SETTING_NO_CHECKS on as well: it decides alone. */
#define AXIS_CONVERSION_SETTING_UNSURE "convert.unsure"

/* A picture's HDR by the settings that are on (at least one), for the
 * eligibility and the plan alike: %AXIS_HDR_SDR, %AXIS_HDR_HDR10 or
 * %AXIS_HDR_HLG as it is written; or why it is not converted:
 * %AXIS_HDR_DOLBY_VISION, %AXIS_HDR_HDR10PLUS, or %AXIS_HDR_NONE (cannot be
 * told).
 *
 * @no_checks: axis_convert_picture_hdr_any(), whatever the others say.
 * @any_picture: axis_convert_picture_hdr().
 * @unsure: with @any_picture, what that cannot tell; alone, every picture that
 * is neither Dolby Vision nor HDR10+: axis_convert_picture_hdr_any().  Dolby
 * Vision and HDR10+ are what the probe says they are, its signalling whole or
 * not, whatever the base layer; and dynamic metadata of a kind the probe
 * does not know (%AXIS_HDR_NOTE_DYNAMIC_OTHER) counts as HDR10+, since it would be
 * lost the same way.  Never %AXIS_HDR_NONE. */
AxisHdrFormat
axis_convert_picture_hdr_taken(
	const AxisMediaStream *stream,
	gboolean               any_picture,
	gboolean               unsure,
	gboolean               no_checks
);

G_END_DECLS

#endif /* AXIS_CONVERT_PICTURE_H */
