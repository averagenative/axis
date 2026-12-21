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

G_END_DECLS

#endif /* AXIS_CONVERT_PICTURE_H */
