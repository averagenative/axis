/*
 * config.h - Axis's configuration of libmobi v0.12 (deps/libmobi)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Given to every source of libmobi first, through -include; HAVE_CONFIG_H
 * is not defined, so libmobi's own src/config.h reads no other.  libmobi's
 * own XML writer writes the package document and the NCX (no libxml2).
 * USE_ENCRYPTION, USE_LIBXML2, USE_MINIZ and MOBI_DEBUG stay undefined:
 * the sources for DRM are not compiled (books design, section 6e), and
 * no-drm.c stops a build that defines USE_ENCRYPTION.
 */

#ifndef AXIS_LIBMOBI_CONFIG_H
#define AXIS_LIBMOBI_CONFIG_H

#define USE_XMLWRITER 1
#define HAVE_STRDUP 1
#define MOBI_INLINE inline
#define PACKAGE_VERSION "0.12"

#endif /* AXIS_LIBMOBI_CONFIG_H */
