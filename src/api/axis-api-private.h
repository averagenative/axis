/*
 * axis-api-private.h - what the API's own files share: the operations'
 * handlers and the schemas the table names
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_API_PRIVATE_H
#define AXIS_API_PRIVATE_H

#include "api/axis-api.h"
#include "meta/axis-meta.h"

G_BEGIN_DECLS

/* The API itself (api/axis-api-handlers.c). */
void axis_api_op_get_token(AxisApiCall *call);
void axis_api_op_get_openapi(AxisApiCall *call);

/* Conversions (api/axis-api-conversions.c; add-conversion-api). */
void axis_api_op_list_profiles(AxisApiCall *call);
void axis_api_op_get_profile(AxisApiCall *call);
void axis_api_op_copy_profile(AxisApiCall *call);
void axis_api_op_edit_profile(AxisApiCall *call);
void axis_api_op_list_trials(AxisApiCall *call);
void axis_api_op_prove_profile(AxisApiCall *call);
void axis_api_op_list_library_folders(AxisApiCall *call);
void axis_api_op_accept_folder_verdict(AxisApiCall *call);
void axis_api_op_withdraw_folder_verdict(AxisApiCall *call);
void axis_api_op_plan_conversion_run(AxisApiCall *call);
void axis_api_op_get_conversion_run(AxisApiCall *call);
void axis_api_op_start_conversion_run(AxisApiCall *call);
void axis_api_op_resume_conversion_work(AxisApiCall *call);
void axis_api_op_pause_conversion_run(AxisApiCall *call);
void axis_api_op_cancel_conversion_run(AxisApiCall *call);
void axis_api_op_list_conversion_run_units(AxisApiCall *call);
void axis_api_op_list_conversion_run_files(AxisApiCall *call);
void axis_api_op_take_out_of_conversion_run(AxisApiCall *call);
void axis_api_op_list_conversion_settings(AxisApiCall *call);
void axis_api_op_set_conversion_setting(AxisApiCall *call);

/* Titles (api/axis-api-titles.c; add-title-api, add-title-search-api). */
void axis_api_op_add_movie(AxisApiCall *call);
void axis_api_op_add_series(AxisApiCall *call);
void axis_api_op_add_book(AxisApiCall *call);
void axis_api_op_add_album(AxisApiCall *call);

/* Reading titles (api/axis-api-search.c; add-title-search-api). */
void axis_api_op_list_request_kinds(AxisApiCall *call);
void axis_api_op_search_titles(AxisApiCall *call);
void axis_api_op_get_title(AxisApiCall *call);

/* The stored title @title_id (transfer full), or %NULL with the call answered:
 * 404 for a number no title has, for one of a kind the API does not know, and
 * for a film, a series or a book marked as adult or of an unknown mark. */
AxisMetaTitle *axis_api_title_load(AxisApiCall *call, gint64 title_id);

/* The conversion settings that set_conversion_setting may change: tuning
 * alone.  Every other conversion setting is on axis_api_conversion_page_only
 * and is changed on the Settings page only, for each of them guards an
 * original, holds work for a person, or names a program the daemon runs.  A
 * setting on neither list fails tests/test-api-unit.c. */
extern const gchar *const axis_api_conversion_settable[];
extern const gchar *const axis_api_conversion_page_only[];

/* Answers with a document that is not checked against a schema: the
 * OpenAPI description alone, which is written from the table. */
void
axis_api_call_answer_document(
	AxisApiCall *call,
	gchar       *json
);

extern const AxisApiSchema axis_api_schema_token_answer;

G_END_DECLS

#endif /* AXIS_API_PRIVATE_H */
