/*
 * axis-api-doc.h - the API's description and reference, written from its
 * one table
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-automation-api, slice A1, task 1.12; design.md sections 5 and 6.)
 * Both are made from api/axis-api-ops.h and from nothing else, so neither
 * can differ from what the API does:
 *
 *  - the OpenAPI 3.1 description, which get_openapi serves and
 *    docs/api/openapi.json holds;
 *  - the Markdown reference under docs/api/: an index by area (README.md)
 *    and one page for each operation.
 *
 * `make api-docs` writes docs/api/ with the program tools/axis-api-docs.c,
 * and `make check-api-docs` fails when what is checked in differs.
 *
 * Pure: no I/O.
 */

#ifndef AXIS_API_DOC_H
#define AXIS_API_DOC_H

#include <glib.h>

G_BEGIN_DECLS

/* The example server the reference's curl lines use. */
#define AXIS_API_DOC_SERVER "http://axis.example.com:7802"

/**
 * axis_api_openapi:
 *
 * Returns: (transfer full): the OpenAPI 3.1 description, as pretty JSON
 *   with a final newline
 */
gchar *
axis_api_openapi(void);

/**
 * axis_api_markdown_pages:
 *
 * Returns: (transfer full) (element-type utf8 utf8): the reference's pages
 *   by file name ("README.md", "get_token.md"), each the page's Markdown
 */
GHashTable *
axis_api_markdown_pages(void);

G_END_DECLS

#endif /* AXIS_API_DOC_H */
