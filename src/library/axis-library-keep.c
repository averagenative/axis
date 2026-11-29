/*
 * axis-library-keep.c - may a conversion, or another release, replace a
 * library file (brought-over-not-kept)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "library/axis-library-keep.h"

gboolean
axis_library_conversion_may_replace(
	gboolean kept_by_hand,
	gboolean convert_kept
){
	return !kept_by_hand || convert_kept;
}

gboolean
axis_library_upgrades_never(AxisSettings *settings)
{
	g_autofree gchar *value = NULL;

	if (settings == NULL || axis_settings_lookup(settings, AXIS_LIBRARY_SETTING_UPGRADES, NULL) == NULL)
		return TRUE;
	value = axis_settings_get_string(settings, AXIS_LIBRARY_SETTING_UPGRADES);
	/* Only the other value lets the profiles upgrade. */
	return g_strcmp0(value, AXIS_LIBRARY_UPGRADES_PROFILE) != 0;
}

AxisLibraryRelease
axis_library_release_may_replace(
	gboolean upgrades_never,
	gboolean kept,
	gboolean brought
){
	AxisLibraryRelease refusal = upgrades_never ? AXIS_LIBRARY_RELEASE_NEVER : AXIS_LIBRARY_RELEASE_MAY;

	/* The marks can only bind more: a person's own grab needs their tick. */
	if (kept)
		refusal = brought ? AXIS_LIBRARY_RELEASE_BROUGHT : AXIS_LIBRARY_RELEASE_KEPT;
	return refusal;
}

gboolean
axis_library_release_needs_tick(AxisLibraryRelease refusal)
{
	return refusal == AXIS_LIBRARY_RELEASE_KEPT || refusal == AXIS_LIBRARY_RELEASE_BROUGHT;
}

AxisLibraryRelease
axis_library_release_said(
	AxisLibraryRelease refusal,
	gboolean           upgrades_never
){
	return refusal == AXIS_LIBRARY_RELEASE_BROUGHT && upgrades_never ? AXIS_LIBRARY_RELEASE_NEVER : refusal;
}

const gchar *
axis_library_release_words(AxisLibraryRelease refusal)
{
	switch (refusal) {
	case AXIS_LIBRARY_RELEASE_KEPT:
		return "kept by hand";
	case AXIS_LIBRARY_RELEASE_BROUGHT:
		return "brought over, and Axis does not upgrade it automatically";
	case AXIS_LIBRARY_RELEASE_NEVER:
		return "in the library, and Axis never replaces a file it has with another release (Settings, Better "
			"releases)";
	case AXIS_LIBRARY_RELEASE_MAY:
	default:
		return NULL;
	}
}
