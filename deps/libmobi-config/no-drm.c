/*
 * no-drm.c - compiled into libmobi.so.0 with libmobi's own flags, so that a
 * build of libmobi with its code for DRM turned on stops here
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Axis never removes DRM (books design, section 6e, "No code for DRM").
 */

#ifdef USE_ENCRYPTION
#error "libmobi is built for Axis without its code for DRM: USE_ENCRYPTION must not be defined"
#endif

/* An object file must declare something (ISO C). */
typedef int axis_libmobi_no_drm;
