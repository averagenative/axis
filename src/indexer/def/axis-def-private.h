/*
 * axis-def-private.h - what the reader and the engine of indexer
 * definitions share with a direct source's definition
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A direct source of books (indexer/def/axis-def-source.h) is read by the
 * reader of indexer definitions (axis-def.c) and run by their engine
 * (axis-def-engine.c), within the same bounds.  These are the parts of the
 * two that it uses; nothing else includes this.
 */

#ifndef AXIS_DEF_PRIVATE_H
#define AXIS_DEF_PRIVATE_H

#include <glib.h>

#include "indexer/def/axis-def.h"
#include "indexer/def/axis-def-engine.h"
#include "indexer/def/axis-def-yaml.h"

G_BEGIN_DECLS

/* ── The reader (axis-def.c) ────────────────────────────────────── */

/* An empty definition. */
AxisDef *
axis_def_new_empty(void);

void
axis_def_block_free(AxisDefBlock *block);

void
axis_def_pair_free(AxisDefPair *pair);

/* What a definition needs and Axis lacks, or (@never) what Axis never does:
 * with one, the definition is not usable. */
void
axis_def_add_need(
	AxisDef     *def,
	gboolean     never,
	const gchar *what
);

/* A need for every key of the map @map that is not in @known. */
void
axis_def_check_keys(
	AxisDef            *def,
	const AxisYamlNode *map,
	const gchar *const *known,
	const gchar        *where
);

/* A selector block (axis-def.h); a scalar is its selector. */
AxisDefBlock *
axis_def_read_block(
	AxisDef            *def,
	const gchar        *name,
	const AxisYamlNode *node,
	const gchar        *where
);

/* A map of names and values (inputs), as #AxisDefPair. */
GPtrArray *
axis_def_read_pairs(
	AxisDef            *def,
	const AxisYamlNode *node
);

/* "response: {type: json}". */
void
axis_def_read_response(
	AxisDef            *def,
	const AxisYamlNode *node,
	AxisDefResponse    *response
);

/* The part "search" of a direct source: as an indexer's, but its rows need
 * a title only, and it must say what every answer has (rows.expect). */
void
axis_def_read_source_search(
	AxisDef            *def,
	const AxisYamlNode *search
);

/* Everything of @def the engine will read, read once. */
void
axis_def_check_whole(AxisDef *def);

/* A block, a template and a selector (or a JSON path), as the engine will
 * read them in an answer of the form @response. */
void
axis_def_check_one_block(
	AxisDef            *def,
	const AxisDefBlock *block,
	AxisDefResponse     response
);

void
axis_def_check_one_template(
	AxisDef     *def,
	const gchar *text
);

void
axis_def_check_one_selector(
	AxisDef         *def,
	const gchar     *text,
	AxisDefResponse  response
);

/* 1 to 64 letters, digits, '.', '-' and '_'. */
gboolean
axis_def_id_valid(const gchar *id);

/* A short text of a definition's: valid, no control characters, at most
 * @max characters. */
gchar *
axis_def_clean_text(
	const gchar *text,
	guint        max
);

/* ── The engine (axis-def-engine.c) ─────────────────────────────── */

/**
 * AxisDefRowFunc:
 * @search: the search, whose results axis_def_search_result() gives
 * @why: (out): (static) what a row that is not kept lacks
 *
 * Takes one row of a direct source's answer in place of the engine's own
 * making of a release.  Returns whether it was kept.
 */
typedef gboolean (*AxisDefRowFunc)(
	AxisDefSearch  *search,
	gpointer        data,
	const gchar   **why
);

/* Has @func take the rows of @search from here on. */
void
axis_def_search_set_row_func(
	AxisDefSearch  *search,
	AxisDefRowFunc  func,
	gpointer        data
);

/* The field @name of the row being read; %NULL when it is empty. */
const gchar *
axis_def_search_result(
	AxisDefSearch *search,
	const gchar   *name
);

/* The names of the fields of the row being read, and their values, into
 * @values (utf8 -> utf8). */
void
axis_def_search_results(
	AxisDefSearch *search,
	GHashTable    *values
);

/**
 * axis_def_reader_new:
 * @site: where the definition is run
 * @vars: (nullable): further variables (utf8 -> utf8), "Result.md5"
 *
 * A search that asks nothing: for rendering a direct source's fetch steps
 * and reading their answers.
 */
AxisDefSearch *
axis_def_reader_new(
	const AxisDefSite  *site,
	GHashTable         *vars,
	gchar             **problem
);

void
axis_def_reader_set(
	AxisDefSearch *reader,
	const gchar   *name,
	const gchar   *value
);

/**
 * axis_def_reader_path:
 * @path: a template: a path on the reader's origin, or an address on it
 * @inputs: (element-type AxisDefPair) (nullable): its inputs
 *
 * The path and query a step asks, encoded; %NULL with @problem when it
 * cannot be rendered, is not a valid path, or names another origin.
 */
gchar *
axis_def_reader_path(
	AxisDefSearch    *reader,
	const gchar      *path,
	const GPtrArray  *inputs,
	gchar           **problem
);

/**
 * axis_def_reader_values:
 * @response: how @body is read
 * @expect: (nullable): what every such answer has
 * @blocks: (element-type AxisDefBlock): what to read of it
 * @values: (out) (array): one for each block: its value, %NULL for one that
 *   is not there
 *
 * Reads @body once within the engine's bounds.  %AXIS_DEF_ANSWER_CHALLENGE
 * for a browser challenge, %AXIS_DEF_ANSWER_DRIFT for a body that cannot be
 * read as @response or lacks @expect, %AXIS_DEF_ANSWER_REFUSED past a limit.
 */
AxisDefVerdict
axis_def_reader_values(
	AxisDefSearch    *reader,
	AxisDefResponse   response,
	const gchar      *body,
	gsize             length,
	const gchar      *expect,
	const GPtrArray  *blocks,
	gchar           **values,
	gchar           **problem
);

G_END_DECLS

#endif /* AXIS_DEF_PRIVATE_H */
