/*
 * axis-api-handlers.c - the operations of the API itself
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-automation-api, slice A1, task 1.11.)
 */

#include "api/axis-api-private.h"

#include "api/axis-api-doc.h"

void
axis_api_op_get_token(AxisApiCall *call)
{
	const AxisApiEngine *engine = axis_api_call_engine(call);
	const AxisApiTokenInfo *token = axis_api_call_token(call);
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, token->id);
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(JsonBuilder) builder = json_builder_new();
	const gchar *params[] = { id };
	gint64 created = 0;
	gint64 expires = 0;

	if (!axis_db_pool_exec(engine->pool, "SELECT extract(epoch FROM created_at)::bigint, "
	        "coalesce(extract(epoch FROM expires_at)::bigint, 0) FROM api_token WHERE id = $1::bigint", 1, params,
	        &result, &error)) {
		axis_api_call_busy(call, error);
		return;
	}
	if (axis_db_result_get_n_rows(result) != 1) {
		axis_api_call_error(call, 401, "unauthorized", "The token is no longer known.", NULL);
		return;
	}
	axis_db_result_get_int64(result, 0, 0, &created);
	axis_db_result_get_int64(result, 0, 1, &expires);

	json_builder_begin_object(builder);
	json_builder_set_member_name(builder, "token");
	json_builder_begin_object(builder);
	json_builder_set_member_name(builder, "id");
	json_builder_add_int_value(builder, token->id);
	json_builder_set_member_name(builder, "name");
	json_builder_add_string_value(builder, token->name);
	json_builder_set_member_name(builder, "scope");
	json_builder_add_string_value(builder, axis_api_scope_name(token->scope));
	json_builder_set_member_name(builder, "maker");
	json_builder_add_string_value(builder, token->maker_name);
	json_builder_set_member_name(builder, "actor");
	json_builder_add_string_value(builder, axis_api_call_actor(call));
	json_builder_set_member_name(builder, "created_at");
	json_builder_add_value(builder, axis_api_time_node(created));
	json_builder_set_member_name(builder, "expires_at");
	json_builder_add_value(builder, axis_api_time_node(expires));
	json_builder_set_member_name(builder, "calls_a_minute");
	json_builder_add_int_value(builder, AXIS_API_TOKEN_CALLS_A_MINUTE);
	json_builder_end_object(builder);
	json_builder_end_object(builder);
	axis_api_call_answer(call, json_builder_get_root(builder));
}

void
axis_api_op_get_openapi(AxisApiCall *call)
{
	axis_api_call_answer_document(call, axis_api_openapi());
}
