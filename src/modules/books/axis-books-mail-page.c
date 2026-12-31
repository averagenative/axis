/*
 * axis-books-mail-page.c - Send to Kindle's pages: Your devices, Sending
 * books, and the card of a book's page (add-books-module, section 6c,
 * "Pages and addresses")
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /account/devices                     a person's device addresses
 *   POST /account/devices                     add one (name=, address=)
 *   POST /account/devices/:n/rename           rename one (the address stays)
 *   POST /account/devices/:n/default          make one the default
 *   POST /account/devices/:n/remove           remove one
 *   GET  /books/sending                       Sending books (administrators)
 *   POST /books/sending                       its settings
 *   POST /books/sending/check                 Check the server
 *   POST /books/sending/devices/:n/:decision  approve, refuse or revoke
 *   POST /books/:id/send                      a send (device-<n>=yes for each device
 *                                             ticked, or device=<n>; again=yes)
 *   GET  /books/:id/sends                     the sends alone, polled
 *   POST /books/:id/arrival                   "when it arrives" (device=, on=yes|no)
 *
 * Every form carries the session's token; a device of another person, in
 * any of them, answers as one that does not exist.  No script: the sends
 * ask for themselves again only through htmx's own attributes.
 */

#include "modules/books/axis-books-mail.h"

#include <string.h>

#include "core/axis-settings.h"
#include "mail/axis-mail-message.h"
#include "modules/books/axis-books-convert.h"
#include "modules/books/axis-books-private.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-table.h"

#define ADD axis_web_storage_add

/* Google's page where an app password is made (believed; task 10.11, a
 * person opens it before it is relied on). */
#define APP_PASSWORDS_URL "https://myaccount.google.com/apppasswords"

/* The guide's page of reading and sending a book. */
#define GUIDE_URL  "https://github.com/averagenative/axis/blob/main/docs/31-read-or-download-a-book.md"
#define GUIDE_NAME "Read a book, download it, or send it to a Kindle"

/* ── Pieces ─────────────────────────────────────────────────────── */

static void
person_of(
	HtmxRequest     *request,
	AxisBooksPerson *who
){
	memset(who, 0, sizeof(*who));
	who->id = axis_web_request_get_user_id(request);
	who->name = axis_web_request_get_username(request);
	who->admin = axis_web_request_is_admin(request);
	who->may = axis_web_request_may_handle_books(request);
	if (who->name == NULL)
		who->name = "someone";
}

static HtmxNode *
para(
	const gchar *css,
	const gchar *text
){
	return axis_web_storage_text(css, text);
}

static HtmxNode *
link_out(
	const gchar *href,
	const gchar *text
){
	HtmxA *a = htmx_a_new_with_href(href);

	htmx_node_set_text_content(HTMX_NODE(a), text);
	htmx_element_set_attribute(HTMX_ELEMENT(a), "rel", "noopener noreferrer");
	htmx_element_set_attribute(HTMX_ELEMENT(a), "target", "_blank");
	return HTMX_NODE(a);
}

/* A paragraph of @before, a link and @after. */
static HtmxNode *
words_link(
	const gchar *before,
	HtmxNode    *link,
	const gchar *after
){
	HtmxNode *p = HTMX_NODE(htmx_p_new());

	if (before != NULL) {
		HtmxNode *span = HTMX_NODE(htmx_span_new());

		htmx_node_set_text_content(span, before);
		ADD(p, span);
	}
	ADD(p, link);
	if (after != NULL) {
		HtmxNode *span = HTMX_NODE(htmx_span_new());

		htmx_node_set_text_content(span, after);
		ADD(p, span);
	}
	return p;
}

static gint64
param_number(
	GHashTable  *params,
	const gchar *name
){
	const gchar *text = params != NULL ? g_hash_table_lookup(params, name) : NULL;
	guint64 n = 0;

	if (text == NULL || text[0] == '0' || !g_ascii_string_to_unsigned(text, 10, 1, G_MAXINT64, &n, NULL))
		return 0;
	return (gint64)n;
}

static gint64
form_number(
	HtmxRequest *request,
	const gchar *name
){
	const gchar *text = htmx_request_get_form_value(request, name);
	guint64 n = 0;

	if (text == NULL || text[0] == '0' || !g_ascii_string_to_unsigned(text, 10, 1, G_MAXINT64, &n, NULL))
		return 0;
	return (gint64)n;
}

static HtmxResponse *
not_found(HtmxRequest *request)
{
	return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
}

static gchar *
when_text(gint64 us)
{
	return axis_web_storage_format_time(us, "");
}

static const gchar *
state_words(const gchar *state)
{
	if (g_strcmp0(state, "approved") == 0)
		return "Approved";
	if (g_strcmp0(state, "waiting") == 0)
		return "Waiting for an administrator";
	if (g_strcmp0(state, "refused") == 0)
		return "Refused by an administrator";
	if (g_strcmp0(state, "revoked") == 0)
		return "Revoked by an administrator";
	return "?";
}

static HtmxNode *
notice_of(HtmxRequest *request)
{
	const gchar *done = htmx_request_get_query_param(request, AXIS_WEB_PLACE_DONE);
	const gchar *text = NULL;

	if (g_strcmp0(done, "added") == 0)
		text = "Added and approved: you can send books to it.";
	else if (g_strcmp0(done, "added-waiting") == 0)
		text = "Added: it waits for an administrator's approval, and books can be sent to it after.";
	else if (g_strcmp0(done, "removed") == 0)
		text = "Removed.";
	else if (g_strcmp0(done, "renamed") == 0)
		text = "Renamed. The address stays, and the sends in the history keep the name they had.";
	else if (g_strcmp0(done, "default") == 0)
		text = "Default changed: it is the device ticked when you send a book.";
	else if (g_strcmp0(done, "saved") == 0)
		text = "Saved.";
	else if (g_strcmp0(done, "saved-domain") == 0)
		text = "Saved. Every address at a domain you added can now be approved: make sure that it is only a domain of "
			"Kindle addresses, never a general mail domain.";
	else if (g_strcmp0(done, "approved") == 0)
		text = "Approved: its person can send books to it.";
	else if (g_strcmp0(done, "refused") == 0)
		text = "Refused.";
	else if (g_strcmp0(done, "revoked") == 0)
		text = "Revoked: nothing more is sent to it, and a send to it that is on its way stops before its end.";
	return text != NULL ? axis_web_storage_text("notice notice-ok", text) : NULL;
}

/* The steps to Amazon's pages, written out (question A3). */
static HtmxNode *
amazon_steps(const gchar *from)
{
	HtmxNode *block = HTMX_NODE(htmx_div_new());
	HtmxNode *list = HTMX_NODE(htmx_ol_new());
	g_autofree gchar *approve = g_strdup_printf("Under Approved Personal Document E-mail List on the same page, add "
		"%s. Amazon delivers mail only from an address on that list.", from != NULL && from[0] != '\0' ? from :
		"the address Axis sends from, once an administrator sets it on Sending books");

	ADD(block, para(NULL, "Where to find your Kindle's address (Amazon's pages differ a little from one country's "
		"store to another):"));
	ADD(list, htmx_li_new_with_text("On Amazon, open Manage Your Content and Devices, then Preferences, then Personal "
		"Document Settings."));
	ADD(list, htmx_li_new_with_text("Each Kindle and Kindle app is listed there with its Send to Kindle e-mail "
		"address, which ends in @kindle.com. A Kindle also shows it in its own settings."));
	ADD(list, htmx_li_new_with_text(approve));
	ADD(block, list);
	return block;
}

/* ── The account page's card ────────────────────────────────────── */

static HtmxNode *
account_card(
	HtmxRequest *request,
	gpointer     user_data
){
	HtmxNode *card;

	if (!axis_web_request_may_handle_books(request))
		return NULL;
	card = axis_web_storage_card("Your devices for Send to Kindle");
	htmx_element_set_id(HTMX_ELEMENT(card), "devices");
	ADD(card, para(NULL, "The Kindles and Kindle apps that books are sent to by mail. Each address waits for an "
		"administrator's approval before a book is sent to it."));
	ADD(card, words_link(NULL, axis_web_browser_link(AXIS_BOOKS_DEVICES_PATH, "Open your devices"), NULL));
	return card;
}

/* ── Your devices ───────────────────────────────────────────────── */

typedef struct
{
	AxisBooksPerson  who;
	gchar           *name;	/* the who's name, owned */
	GPtrArray       *devices;
	gchar           *from;
	gboolean         on;
	GError          *error;
} DevicesWork;

static void
devices_work_free(gpointer data)
{
	DevicesWork *work = data;

	g_free(work->name);
	g_clear_pointer(&work->devices, g_ptr_array_unref);
	g_free(work->from);
	g_clear_error(&work->error);
	g_free(work);
}

static void
devices_run(
	AxisBooks *self,
	gpointer   data
){
	DevicesWork *work = data;
	g_autofree gchar *way = NULL;

	if (!axis_books_devices_list(self, work->who.id, &work->devices, &work->error))
		return;
	work->from = axis_books_mail_from_address(self, NULL);
	way = axis_settings_get_string(self->settings, AXIS_BOOKS_SETTING_MAIL_WAY);
	work->on = g_strcmp0(way, "smtp") == 0;
}

static HtmxResponse *
devices_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	DevicesWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxNode *list = axis_web_storage_card("Your devices");
	HtmxNode *add = axis_web_storage_card("Add a device");
	HtmxNode *notice = notice_of(request);
	HtmxNode *form;
	HtmxHeading *h1 = htmx_h1_new();
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	htmx_node_set_text_content(HTMX_NODE(h1), "Your devices");
	ADD(content, h1);
	if (notice != NULL)
		ADD(content, notice);
	htmx_element_set_id(HTMX_ELEMENT(list), "devices");
	if (work->devices->len == 0)
		ADD(list, para(NULL, "None yet. Add the address of a Kindle or a Kindle app below."));
	for (i = 0; i < work->devices->len; i++) {
		const AxisBooksDevice *d = g_ptr_array_index(work->devices, i);
		g_autofree gchar *action = g_strdup_printf(AXIS_BOOKS_DEVICES_PATH "/%" G_GINT64_FORMAT "/remove", d->id);
		g_autofree gchar *line = g_strdup_printf("%s, %s: %s", d->name, d->address, state_words(d->state));
		HtmxNode *row = HTMX_NODE(htmx_div_new());

		htmx_element_add_class(HTMX_ELEMENT(row), "device-row");
		g_autofree gchar *rename_action = g_strdup_printf(AXIS_BOOKS_DEVICES_PATH "/%" G_GINT64_FORMAT "/rename", d->id);
		g_autofree gchar *rename_id = g_strdup_printf("device-rename-%" G_GINT64_FORMAT, d->id);

		ADD(row, para(NULL, line));
		if (d->is_default)
			ADD(row, para("device-default", "Default: ticked when you send a book."));
		/* The edit first, then the action; Remove last, in the look of what cannot be undone. */
		form = axis_web_auth_post_form(request, rename_action);
		htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
		ADD(form, axis_web_storage_text_field(rename_id, "Name", "name", d->name, NULL, NULL));
		ADD(form, axis_web_auth_button("Rename", "button-small"));
		ADD(row, form);
		if (!d->is_default) {
			g_autofree gchar *default_action = g_strdup_printf(AXIS_BOOKS_DEVICES_PATH "/%" G_GINT64_FORMAT
				"/default", d->id);

			form = axis_web_auth_post_form(request, default_action);
			htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
			ADD(form, axis_web_auth_button("Make default", "button-small"));
			ADD(row, form);
		}
		form = axis_web_auth_post_form(request, action);
		ADD(form, axis_web_auth_button("Remove", "button-small button-danger"));
		ADD(row, form);
		ADD(list, row);
	}
	ADD(content, list);
	ADD(add, para(NULL, work->on ? "Axis mails a book to the address you choose on the book's page, from the address "
		"below." : "Sending books to a Kindle is not set up on this Axis yet; you can add your devices meanwhile."));
	ADD(add, amazon_steps(work->from));
	ADD(add, para(NULL, "A device can be anyone's Kindle, such as a family member's: add it here under your own "
		"account, with a name you choose, and you can send books to it. Its owner then does the steps above on "
		"their own Amazon account, so that the address Axis sends from is on their approved list."));
	form = axis_web_auth_post_form(request, AXIS_BOOKS_DEVICES_PATH);
	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	ADD(form, axis_web_storage_text_field("device-name", "Name", "name", NULL, "Kitchen tablet",
		"Your own name for it, 1 to 60 characters."));
	ADD(form, axis_web_storage_address_field("device-address", "Send to Kindle e-mail address", "address", NULL,
		"ends in @kindle.com", "As Amazon shows it. An address cannot be changed: remove it and add another. You "
		"can rename a device."));
	ADD(form, axis_web_auth_button("Add the device", "button-primary"));
	ADD(add, form);
	ADD(content, add);
	return axis_web_page_respond(request, "Your devices", HTMX_NODE(content));
}

static HtmxResponse *
handle_devices(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	DevicesWork *work;

	if (!axis_web_request_may_handle_books(request))
		return not_found(request);
	work = g_new0(DevicesWork, 1);
	person_of(request, &work->who);
	work->name = g_strdup(work->who.name);
	work->who.name = work->name;
	return axis_books_web_dispatch(user_data, request, devices_run, devices_done, work, devices_work_free);
}

typedef struct
{
	AxisBooksPerson  who;
	gchar           *user;
	gchar           *name;
	gchar           *address;
	gint64           device;
	gchar           *decision;
	gboolean         found;
	gint64           id;
	gchar           *refused;
	GError          *error;
} DeviceAct;

static void
device_act_free(gpointer data)
{
	DeviceAct *act = data;

	g_free(act->user);
	g_free(act->name);
	g_free(act->address);
	g_free(act->decision);
	g_free(act->refused);
	g_clear_error(&act->error);
	g_free(act);
}

static DeviceAct *
device_act_new(HtmxRequest *request)
{
	DeviceAct *act = g_new0(DeviceAct, 1);

	person_of(request, &act->who);
	act->user = g_strdup(act->who.name);
	act->who.name = act->user;
	return act;
}

static void
add_run(
	AxisBooks *self,
	gpointer   data
){
	DeviceAct *act = data;

	(void)axis_books_device_add(self, &act->who, act->name, act->address, &act->id, &act->refused, &act->error);
}

static HtmxResponse *
add_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	DeviceAct *act = data;

	if (act->error != NULL)
		return axis_web_internal_error(request, act->error);
	if (act->refused != NULL)
		return axis_web_error_respond_link(request, 422, "Not added", act->refused, AXIS_BOOKS_DEVICES_PATH,
			"Back to your devices");
	return axis_web_place_redirect(request, AXIS_BOOKS_DEVICES_PATH, act->who.admin ? "added" : "added-waiting",
		"devices");
}

static HtmxResponse *
handle_add(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	DeviceAct *act;

	if (!axis_web_request_may_handle_books(request))
		return not_found(request);
	act = device_act_new(request);
	act->name = g_strdup(htmx_request_get_form_value(request, "name"));
	act->address = g_strdup(htmx_request_get_form_value(request, "address"));
	if (act->address != NULL)
		g_strstrip(act->address);
	return axis_books_web_dispatch(user_data, request, add_run, add_done, act, device_act_free);
}

static void
remove_run(
	AxisBooks *self,
	gpointer   data
){
	DeviceAct *act = data;

	(void)axis_books_device_remove(self, &act->who, act->device, &act->found, &act->error);
}

static HtmxResponse *
remove_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	DeviceAct *act = data;

	if (act->error != NULL)
		return axis_web_internal_error(request, act->error);
	if (!act->found)
		return not_found(request);
	return axis_web_place_redirect(request, AXIS_BOOKS_DEVICES_PATH, "removed", "devices");
}

static HtmxResponse *
handle_remove(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	DeviceAct *act;
	gint64 device = param_number(params, "n");

	if (!axis_web_request_may_handle_books(request) || device == 0)
		return not_found(request);
	act = device_act_new(request);
	act->device = device;
	return axis_books_web_dispatch(user_data, request, remove_run, remove_done, act, device_act_free);
}

static void
default_run(
	AxisBooks *self,
	gpointer   data
){
	DeviceAct *act = data;

	(void)axis_books_device_make_default(self, &act->who, act->device, &act->found, &act->error);
}

static HtmxResponse *
default_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	DeviceAct *act = data;

	if (act->error != NULL)
		return axis_web_internal_error(request, act->error);
	if (!act->found)
		return not_found(request);
	return axis_web_place_redirect(request, AXIS_BOOKS_DEVICES_PATH, "default", "devices");
}

static HtmxResponse *
handle_default(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	DeviceAct *act;
	gint64 device = param_number(params, "n");

	if (!axis_web_request_may_handle_books(request) || device == 0)
		return not_found(request);
	act = device_act_new(request);
	act->device = device;
	return axis_books_web_dispatch(user_data, request, default_run, default_done, act, device_act_free);
}

static void
rename_run(
	AxisBooks *self,
	gpointer   data
){
	DeviceAct *act = data;

	(void)axis_books_device_rename(self, &act->who, act->device, act->name, &act->found, &act->refused, &act->error);
}

static HtmxResponse *
rename_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	DeviceAct *act = data;

	if (act->error != NULL)
		return axis_web_internal_error(request, act->error);
	if (!act->found)
		return not_found(request);
	if (act->refused != NULL)
		return axis_web_error_respond_link(request, 422, "Not renamed", act->refused, AXIS_BOOKS_DEVICES_PATH,
			"Back to your devices");
	return axis_web_place_redirect(request, AXIS_BOOKS_DEVICES_PATH, "renamed", "devices");
}

static HtmxResponse *
handle_rename(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	DeviceAct *act;
	gint64 device = param_number(params, "n");

	if (!axis_web_request_may_handle_books(request) || device == 0)
		return not_found(request);
	act = device_act_new(request);
	act->device = device;
	act->name = g_strdup(htmx_request_get_form_value(request, "name"));
	return axis_books_web_dispatch(user_data, request, rename_run, rename_done, act, device_act_free);
}

/* ── Sending books ──────────────────────────────────────────────── */

typedef struct
{
	GPtrArray            *devices;
	GPtrArray            *sends;
	AxisBooksMailStatus   status;
	AxisBooksServerCheck  check;
	gboolean              checked;	/* the page answers Check the server */
	GError               *error;
} SendingWork;

static void
sending_work_free(gpointer data)
{
	SendingWork *work = data;

	g_clear_pointer(&work->devices, g_ptr_array_unref);
	g_clear_pointer(&work->sends, g_ptr_array_unref);
	axis_books_mail_status_clear(&work->status);
	axis_books_server_check_clear(&work->check);
	g_clear_error(&work->error);
	g_free(work);
}

static void
sending_run(
	AxisBooks *self,
	gpointer   data
){
	SendingWork *work = data;

	if (work->checked && !axis_books_mail_check_server(self, &work->check, &work->error))
		return;
	if (!axis_books_devices_list(self, 0, &work->devices, &work->error) ||
	    !axis_books_sends_of_day(self, &work->sends, &work->error))
		return;
	(void)axis_books_mail_status(self, &work->status, &work->error);
}

static gchar *
setting_text(
	AxisBooks   *self,
	const gchar *key
){
	return axis_settings_format(self->settings, key);
}

static HtmxNode *
setting_field(
	AxisBooks   *self,
	const gchar *key,
	const gchar *id,
	const gchar *name,
	const gchar *placeholder
){
	const AxisSettingInfo *info = axis_settings_lookup(self->settings, key, NULL);
	g_autofree gchar *value = setting_text(self, key);

	return axis_web_storage_text_field(id, info != NULL ? info->label : name, name, value, placeholder,
		info != NULL ? info->help : NULL);
}

/* The same for a field that holds a mail address or a user name. */
static HtmxNode *
setting_address_field(
	AxisBooks   *self,
	const gchar *key,
	const gchar *id,
	const gchar *name,
	const gchar *placeholder
){
	const AxisSettingInfo *info = axis_settings_lookup(self->settings, key, NULL);
	g_autofree gchar *value = setting_text(self, key);

	return axis_web_storage_address_field(id, info != NULL ? info->label : name, name, value, placeholder,
		info != NULL ? info->help : NULL);
}

static HtmxNode *
choice_field(
	AxisBooks   *self,
	const gchar *key,
	const gchar *id,
	const gchar *name
){
	const AxisSettingInfo *info = axis_settings_lookup(self->settings, key, NULL);
	g_autofree gchar *value = setting_text(self, key);
	HtmxNode *field = HTMX_NODE(htmx_div_new());
	HtmxNode *label = htmx_node_new("label");
	HtmxNode *select = htmx_node_new("select");
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(field), "field");
	htmx_element_set_attribute(HTMX_ELEMENT(label), "for", id);
	htmx_node_set_text_content(label, info != NULL ? info->label : name);
	ADD(field, label);
	htmx_element_set_id(HTMX_ELEMENT(select), id);
	htmx_element_set_attribute(HTMX_ELEMENT(select), "name", name);
	for (i = 0; info != NULL && info->choices[i] != NULL; i++) {
		HtmxNode *option = htmx_node_new("option");

		htmx_element_set_attribute(HTMX_ELEMENT(option), "value", info->choices[i]);
		if (g_strcmp0(value, info->choices[i]) == 0)
			htmx_element_set_attribute(HTMX_ELEMENT(option), "selected", "selected");
		htmx_node_set_text_content(option, axis_setting_choice_label(info, info->choices[i]));
		ADD(select, option);
	}
	ADD(field, select);
	if (info != NULL && info->help != NULL)
		ADD(field, para("help", info->help));
	return field;
}

static HtmxNode *
domains_field(AxisBooks *self)
{
	const AxisSettingInfo *info = axis_settings_lookup(self->settings, AXIS_BOOKS_SETTING_DEVICE_DOMAINS, NULL);
	g_auto(GStrv) domains = axis_settings_get_string_list(self->settings, AXIS_BOOKS_SETTING_DEVICE_DOMAINS);
	g_autofree gchar *text = g_strjoinv("\n", domains);
	HtmxNode *field = HTMX_NODE(htmx_div_new());
	HtmxNode *label = htmx_node_new("label");
	HtmxNode *area = htmx_node_new("textarea");

	htmx_element_add_class(HTMX_ELEMENT(field), "field");
	htmx_element_set_attribute(HTMX_ELEMENT(label), "for", "mail-domains");
	htmx_node_set_text_content(label, info->label);
	ADD(field, label);
	htmx_element_set_id(HTMX_ELEMENT(area), "mail-domains");
	htmx_element_set_attribute(HTMX_ELEMENT(area), "name", "domains");
	htmx_element_set_attribute(HTMX_ELEMENT(area), "rows", "3");
	htmx_node_set_text_content(area, text);
	ADD(field, area);
	ADD(field, para("help", info->help));
	return field;
}

static HtmxNode *
password_field(AxisBooks *self)
{
	const gchar *given = axis_settings_given_by(self->settings, AXIS_BOOKS_SETTING_SMTP_PASSWORD);
	g_autofree gchar *help = NULL;
	HtmxNode *field;

	if (given != NULL) {
		g_autofree gchar *text = g_strdup_printf("Given by %s, and not changed here.", given);

		return para(NULL, text);
	}
	help = g_strdup_printf("%s It is %s. Leave the field empty to keep it.", "For a Gmail account, an app password, "
		"not the account's own. It is never shown again. Better: give it to the deployment from a file with "
		"AXIS_BOOKS_SMTP_PASSWORD_FILE, which keeps it out of the database and its backups.",
		axis_settings_is_set(self->settings, AXIS_BOOKS_SETTING_SMTP_PASSWORD) ? "set" : "not set");
	field = axis_web_auth_optional_field("mail-password", "Mail password", "password", HTMX_INPUT_PASSWORD, "new-password",
		NULL);
	ADD(field, para("help", help));
	return field;
}

/* The steps of an app password, written out, with the link (task 10.11). */
static HtmxNode *
app_password_steps(void)
{
	HtmxNode *block = HTMX_NODE(htmx_div_new());
	HtmxNode *list = HTMX_NODE(htmx_ol_new());

	ADD(block, para(NULL, "For a Gmail account, the simple way is an app password:"));
	ADD(list, htmx_li_new_with_text("Make a Gmail account only for Axis's sending, not a person's own mailbox: an app "
		"password opens the whole mailbox, reading and deleting mail included (believed), and every backup of the "
		"database holds a password typed here."));
	ADD(list, htmx_li_new_with_text("Turn on 2-Step Verification for that account."));
	ADD(list, words_link("Open ", link_out(APP_PASSWORDS_URL, "App passwords in the Google Account"),
		", and make one named Axis."));
	ADD(list, htmx_li_new_with_text("Type its 16 letters, without the spaces, in Mail password, or give them to the "
		"deployment from a file with AXIS_BOOKS_SMTP_PASSWORD_FILE."));
	ADD(list, htmx_li_new_with_text("Type the Gmail address as Mail user name and as Address Axis sends from."));
	ADD(list, htmx_li_new_with_text("Mail server smtp.gmail.com, port 587 with STARTTLS (as tried by a person on "
		"2026-12-24), or port 465 with TLS from the start."));
	ADD(block, list);
	ADD(block, para("help", "An account with Google's Advanced Protection, or a work or school account whose "
		"administrator does not allow it, cannot make an app password (believed). For another provider, the server, "
		"the port and how TLS begins are on its help page for mail apps."));
	return block;
}

static HtmxNode *
check_card(const AxisBooksServerCheck *check)
{
	HtmxNode *card = axis_web_storage_card("Check the server");
	HtmxNode *facts;

	htmx_element_set_id(HTMX_ELEMENT(card), "check");
	if (!check->ran) {
		g_autofree gchar *at = when_text(check->next_us);
		g_autofree gchar *text = g_strdup_printf("The server was checked less than a minute ago. Check it again after "
			"%s.", at);

		ADD(card, axis_web_browser_warning(text));
		return card;
	}
	facts = axis_web_browser_facts_new();
	ADD(card, check->passed ? para("notice notice-ok", check->user_set ? "The mail server answered over TLS and took "
		"the sign-in. No message was sent." : "The mail server answered over TLS. No user name is set, so no sign-in "
		"was tried. No message was sent.") : axis_web_browser_warning(check->problem != NULL ? check->problem :
		"The check failed."));
	axis_web_browser_fact(facts, "TLS", check->tls_version != NULL ? check->tls_version : "Not reached");
	axis_web_browser_fact(facts, "Its certificate names", check->certificate != NULL ? check->certificate :
		"Not seen");
	{
		g_autofree gchar *size = !check->size_listed ? g_strdup("Not announced") : check->size == 0 ?
			g_strdup("No limit announced") : g_strdup_printf("%.1f MB", (gdouble)check->size / 1e6);

		axis_web_browser_fact(facts, "Largest message it takes", size);
	}
	axis_web_browser_fact(facts, "Sign-ins it offers", check->auth != NULL ? check->auth : "None");
	axis_web_browser_fact(facts, "The sign-in", !check->user_set ? "No user name set: none tried" :
		check->signed_in ? "Taken" : "Not taken");
	if (check->code != 0) {
		g_autofree gchar *code = g_strdup_printf("%u%s%s", check->code, check->status != NULL ? " " : "",
			check->status != NULL ? check->status : "");

		axis_web_browser_fact(facts, "Its last answer", code);
	}
	ADD(card, facts);
	if (check->code == 534 && g_strcmp0(check->status, "5.7.9") == 0)
		ADD(card, para(NULL, "The server asks for an app password (534 5.7.9): make one as the steps below say, and "
			"type it in Mail password."));
	return card;
}

static HtmxNode *
device_actions(
	HtmxRequest           *request,
	const AxisBooksDevice *d
){
	HtmxNode *cell = HTMX_NODE(htmx_div_new());
	static const struct
	{
		const gchar *from;
		const gchar *decision;
		const gchar *label;
		const gchar *css;
	} actions[] = {
		{ "waiting", "approve", "Approve", "button-small button-primary" },
		{ "waiting", "refuse", "Refuse", "button-small" },
		{ "approved", "revoke", "Revoke", "button-small button-danger" },
		{ "refused", "approve", "Approve", "button-small" },
		{ "revoked", "approve", "Approve again", "button-small" }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(actions); i++) {
		g_autofree gchar *action = NULL;
		HtmxNode *form;

		if (g_strcmp0(d->state, actions[i].from) != 0)
			continue;
		action = g_strdup_printf(AXIS_BOOKS_SENDING_PATH "/devices/%" G_GINT64_FORMAT "/%s", d->id,
			actions[i].decision);
		form = axis_web_auth_post_form(request, action);
		htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
		ADD(form, axis_web_auth_button(actions[i].label, actions[i].css));
		ADD(cell, form);
	}
	return cell;
}

static HtmxNode *
devices_card(
	HtmxRequest     *request,
	const GPtrArray *devices
){
	static const AxisWebColumn columns[] = {
		{ "Person", AXIS_WEB_COL_NAME },
		{ "Device", AXIS_WEB_COL_NAME },
		{ "Address", AXIS_WEB_COL_WIDE },
		{ "State", AXIS_WEB_COL_STATE },
		{ "", AXIS_WEB_COL_ACTIONS },
		{ NULL, 0 }
	};
	HtmxNode *card = axis_web_storage_card("Device addresses");
	HtmxNode *table;
	HtmxTbody *body;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "devices");
	ADD(card, para(NULL, "Each person's addresses, those that wait first. A book is mailed only to an address you "
		"approved, at a domain of Domains of device addresses, and only by its own person."));
	if (devices->len == 0) {
		ADD(card, para(NULL, "No device address yet."));
		return card;
	}
	table = axis_web_table_new("mail-devices", columns);
	body = htmx_tbody_new();
	for (i = 0; i < devices->len; i++) {
		const AxisBooksDevice *d = g_ptr_array_index(devices, i);
		HtmxTr *row = htmx_tr_new();
		g_autofree gchar *state = NULL;
		g_autofree gchar *decided = d->decided_by != NULL ? when_text(d->decided_us) : NULL;

		if (d->decided_by != NULL)
			state = g_strdup_printf("%s, by %s on %s", state_words(d->state), d->decided_by, decided);
		else
			state = g_strdup(state_words(d->state));
		ADD(row, htmx_td_new_with_text(d->user_name != NULL ? d->user_name : "?"));
		ADD(row, htmx_td_new_with_text(d->name));
		{
			g_autofree gchar *address = d->also_of != NULL ? g_strdup_printf("%s (also a device of %s)", d->address,
				d->also_of) : g_strdup(d->address);

			ADD(row, htmx_td_new_with_text(address));
		}
		ADD(row, htmx_td_new_with_text(state));
		{
			HtmxTd *cell = htmx_td_new();

			ADD(cell, device_actions(request, d));
			ADD(row, cell);
		}
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	return card;
}

static HtmxNode *
day_card(const GPtrArray *sends)
{
	static const AxisWebColumn columns[] = {
		{ "When", AXIS_WEB_COL_DATE },
		{ "Person", AXIS_WEB_COL_NAME },
		{ "Book", AXIS_WEB_COL_NAME },
		{ "Device", AXIS_WEB_COL_NAME },
		{ "What became of it", AXIS_WEB_COL_WIDE },
		{ NULL, 0 }
	};
	HtmxNode *card = axis_web_storage_card("Sends of the last 24 hours");
	HtmxNode *table;
	HtmxTbody *body;
	guint i;

	if (sends->len == 0) {
		ADD(card, para(NULL, "None."));
		return card;
	}
	table = axis_web_table_new("mail-sends", columns);
	body = htmx_tbody_new();
	for (i = 0; i < sends->len; i++) {
		const AxisBooksSend *s = g_ptr_array_index(sends, i);
		g_autofree gchar *when = when_text(s->created_us);
		g_autofree gchar *what = axis_books_send_sentence(s);
		HtmxTr *row = htmx_tr_new();

		ADD(row, htmx_td_new_with_text(when));
		ADD(row, htmx_td_new_with_text(s->user_name));
		ADD(row, htmx_td_new_with_text(s->book != NULL ? s->book : "?"));
		ADD(row, htmx_td_new_with_text(s->device));
		ADD(row, htmx_td_new_with_text(what));
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	return card;
}

static HtmxResponse *
sending_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	SendingWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxHeading *h1 = htmx_h1_new();
	HtmxNode *notice = notice_of(request);
	HtmxNode *state = axis_web_storage_card("How books are sent");
	HtmxNode *server = axis_web_storage_card("The mail server");
	HtmxNode *facts = axis_web_browser_facts_new();
	gboolean from_user = FALSE;
	g_autofree gchar *from = axis_books_mail_from_address(self, &from_user);
	g_autofree gchar *from_text = from != NULL && from_user ? g_strdup_printf("%s, the mail user name", from) : NULL;
	g_autofree gchar *way = axis_settings_get_string(self->settings, AXIS_BOOKS_SETTING_MAIL_WAY);
	g_autofree gchar *host = axis_settings_get_string(self->settings, AXIS_BOOKS_SETTING_SMTP_HOST);
	HtmxNode *form;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	htmx_node_set_text_content(HTMX_NODE(h1), "Sending books");
	ADD(content, h1);
	if (notice != NULL)
		ADD(content, notice);
	if (work->checked)
		ADD(content, check_card(&work->check));

	ADD(state, para(NULL, "Axis mails a book to a person's approved Kindle address, as it is filed, through one SMTP "
		"server over TLS. \"Sent\" means that the mail server took it: Amazon answers a document it refuses by mail "
		"to the address Axis sends from, which Axis does not read."));
	axis_web_browser_fact(facts, "Sending", g_strcmp0(way, "smtp") == 0 ? "On, through an SMTP server" : "Off");
	axis_web_browser_fact(facts, "The address Axis sends from", from_text != NULL ? from_text : from != NULL ? from :
		"Not set yet: each person adds it to the approved list of their Amazon account");
	if (work->status.failing_us != 0) {
		g_autofree gchar *since = when_text(work->status.failing_us);
		g_autofree gchar *text = g_strdup_printf("Failing since %s: %s", since,
			axis_books_send_reason_words(work->status.reason));

		axis_web_browser_fact(facts, "The mail server", text);
	} else {
		axis_web_browser_fact(facts, "The mail server", host != NULL && host[0] != '\0' ? host : "Not set yet");
	}
	{
		g_autofree gchar *seen_at = work->status.size_seen > 0 ? when_text(work->status.size_seen_us) : NULL;
		g_autofree gchar *size = work->status.size_seen > 0 ? g_strdup_printf("%.1f MB, as the server announced it at %s "
			"(forgotten a day later; Check the server reads it again)", (gdouble)work->status.size_seen / 1e6,
			seen_at) : g_strdup_printf("None seen in the last day: %.1f MB, the setting below",
			(gdouble)axis_settings_get_integer(self->settings, AXIS_BOOKS_SETTING_MAIL_MAX) / 1e6);
		g_autofree gchar *limits = g_strdup_printf("%" G_GINT64_FORMAT " sends for each person and %" G_GINT64_FORMAT
			" for this Axis in any 24 hours; Amazon takes up to 50 MB of attachment by e-mail (believed)",
			axis_settings_get_integer(self->settings, AXIS_BOOKS_SETTING_SENDS_PERSON),
			axis_settings_get_integer(self->settings, AXIS_BOOKS_SETTING_SENDS_DAY));

		axis_web_browser_fact(facts, "Largest message", size);
		axis_web_browser_fact(facts, "Limits", limits);
	}
	ADD(state, facts);
	form = axis_web_auth_post_form(request, AXIS_BOOKS_SENDING_PATH "/check");
	ADD(form, para("help", "Check the server connects, begins TLS, checks the certificate and signs in, then leaves. "
		"It sends no message, runs at most once a minute, and waits at most 30 seconds for the server: a server that "
		"has not answered by then fails the check."));
	ADD(form, axis_web_auth_button("Check the server", NULL));
	ADD(state, form);
	ADD(state, words_link("How it works, and what can go wrong, is in the guide: ", link_out(GUIDE_URL, GUIDE_NAME),
		"."));
	ADD(content, state);

	htmx_element_set_id(HTMX_ELEMENT(server), "server");
	ADD(server, app_password_steps());
	form = axis_web_auth_post_form(request, AXIS_BOOKS_SENDING_PATH);
	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	ADD(form, choice_field(self, AXIS_BOOKS_SETTING_MAIL_WAY, "mail-way", "way"));
	ADD(form, setting_field(self, AXIS_BOOKS_SETTING_SMTP_HOST, "mail-host", "host", "smtp.example.com"));
	ADD(form, setting_field(self, AXIS_BOOKS_SETTING_SMTP_PORT, "mail-port", "port", "465"));
	ADD(form, choice_field(self, AXIS_BOOKS_SETTING_SMTP_SECURITY, "mail-security", "security"));
	ADD(form, setting_address_field(self, AXIS_BOOKS_SETTING_SMTP_USER, "mail-user", "user", "axis-sender@example.com"));
	ADD(form, password_field(self));
	ADD(form, setting_address_field(self, AXIS_BOOKS_SETTING_MAIL_FROM, "mail-from", "from", "axis-sender@example.com"));
	ADD(form, setting_field(self, AXIS_BOOKS_SETTING_MAIL_MAX, "mail-max", "max_bytes", "25000000"));
	ADD(form, domains_field(self));
	ADD(form, setting_field(self, AXIS_BOOKS_SETTING_SENDS_PERSON, "mail-per-person", "per_person", "20"));
	ADD(form, setting_field(self, AXIS_BOOKS_SETTING_SENDS_DAY, "mail-per-day", "per_day", "100"));
	ADD(form, axis_web_auth_button("Save", "button-primary"));
	ADD(server, form);
	ADD(content, server);
	ADD(content, devices_card(request, work->devices));
	ADD(content, day_card(work->sends));
	return axis_web_page_respond(request, "Sending books", HTMX_NODE(content));
}

static HtmxResponse *
handle_sending(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	SendingWork *work = g_new0(SendingWork, 1);

	return axis_books_web_dispatch(user_data, request, sending_run, sending_done, work, sending_work_free);
}

static HtmxResponse *
handle_check(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	SendingWork *work = g_new0(SendingWork, 1);

	work->checked = TRUE;
	return axis_books_web_dispatch(user_data, request, sending_run, sending_done, work, sending_work_free);
}

typedef struct
{
	GPtrArray *changes;	/* AxisSettingChange, their texts in @texts */
	GPtrArray *texts;
	gboolean   domain_added;
	gchar     *problem;
	GError    *error;
} SaveWork;

static void
save_work_free(gpointer data)
{
	SaveWork *work = data;

	g_ptr_array_unref(work->changes);
	g_ptr_array_unref(work->texts);
	g_free(work->problem);
	g_clear_error(&work->error);
	g_free(work);
}

static void
save_run(
	AxisBooks *self,
	gpointer   data
){
	SaveWork *work = data;
	g_autoptr(GPtrArray) problems = NULL;
	g_autoptr(GArray) changes = g_array_new(FALSE, FALSE, sizeof(AxisSettingChange));
	g_autofree gchar *way = axis_settings_get_string(self->settings, AXIS_BOOKS_SETTING_MAIL_WAY);
	g_autofree gchar *user = axis_settings_get_string(self->settings, AXIS_BOOKS_SETTING_SMTP_USER);
	g_autofree gchar *from = axis_settings_get_string(self->settings, AXIS_BOOKS_SETTING_MAIL_FROM);
	guint i;

	for (i = 0; i < work->changes->len; i++) {
		const AxisSettingChange *change = g_ptr_array_index(work->changes, i);

		g_array_append_vals(changes, change, 1);
		/* What the three would be once saved. */
		if (strcmp(change->key, AXIS_BOOKS_SETTING_MAIL_WAY) == 0)
			g_free(way), way = g_strdup(change->text);
		else if (strcmp(change->key, AXIS_BOOKS_SETTING_SMTP_USER) == 0)
			g_free(user), user = g_strdup(change->text);
		else if (strcmp(change->key, AXIS_BOOKS_SETTING_MAIL_FROM) == 0)
			g_free(from), from = g_strdup(change->text);
	}
	work->problem = axis_books_mail_from_problem(way, from, user);
	if (work->problem != NULL)
		return;
	if (!axis_settings_set_many(self->settings, (const AxisSettingChange *)changes->data, changes->len, NULL,
	        &problems, &work->error)) {
		if (problems != NULL && problems->len > 0) {
			const AxisSettingProblem *problem = g_ptr_array_index(problems, 0);

			work->problem = g_strdup(problem->message);
			g_clear_error(&work->error);
		}
	}
}

static HtmxResponse *
save_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	SaveWork *work = data;

	if (work->problem != NULL)
		return axis_web_error_respond_link(request, 422, "Not saved", work->problem, AXIS_BOOKS_SENDING_PATH,
			"Back to Sending books");
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	return axis_web_place_redirect(request, AXIS_BOOKS_SENDING_PATH, work->domain_added ? "saved-domain" : "saved",
		"server");
}

static void
save_add(
	SaveWork    *work,
	const gchar *key,
	const gchar *text
){
	AxisSettingChange *change;

	if (text == NULL)
		return;
	change = g_new0(AxisSettingChange, 1);
	g_ptr_array_add(work->texts, g_strdup(text));
	change->key = key;
	change->text = g_ptr_array_index(work->texts, work->texts->len - 1);
	g_ptr_array_add(work->changes, change);
}

static HtmxResponse *
handle_save(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	AxisBooks *self = user_data;
	SaveWork *work = g_new0(SaveWork, 1);
	const gchar *password = htmx_request_get_form_value(request, "password");
	const gchar *domains = htmx_request_get_form_value(request, "domains");

	work->changes = g_ptr_array_new_with_free_func(g_free);
	work->texts = g_ptr_array_new_with_free_func(g_free);
	save_add(work, AXIS_BOOKS_SETTING_MAIL_WAY, htmx_request_get_form_value(request, "way"));
	save_add(work, AXIS_BOOKS_SETTING_SMTP_HOST, htmx_request_get_form_value(request, "host"));
	save_add(work, AXIS_BOOKS_SETTING_SMTP_PORT, htmx_request_get_form_value(request, "port"));
	save_add(work, AXIS_BOOKS_SETTING_SMTP_SECURITY, htmx_request_get_form_value(request, "security"));
	save_add(work, AXIS_BOOKS_SETTING_SMTP_USER, htmx_request_get_form_value(request, "user"));
	save_add(work, AXIS_BOOKS_SETTING_MAIL_FROM, htmx_request_get_form_value(request, "from"));
	save_add(work, AXIS_BOOKS_SETTING_MAIL_MAX, htmx_request_get_form_value(request, "max_bytes"));
	save_add(work, AXIS_BOOKS_SETTING_SENDS_PERSON, htmx_request_get_form_value(request, "per_person"));
	save_add(work, AXIS_BOOKS_SETTING_SENDS_DAY, htmx_request_get_form_value(request, "per_day"));
	/* The password only when one is typed: the field is never filled. */
	if (password != NULL && password[0] != '\0' &&
	    axis_settings_given_by(self->settings, AXIS_BOOKS_SETTING_SMTP_PASSWORD) == NULL)
		save_add(work, AXIS_BOOKS_SETTING_SMTP_PASSWORD, password);
	if (domains != NULL) {
		g_auto(GStrv) before = axis_settings_get_string_list(self->settings, AXIS_BOOKS_SETTING_DEVICE_DOMAINS);
		g_auto(GStrv) lines = g_strsplit(domains, "\n", -1);
		GString *list = g_string_new(NULL);
		guint i;

		for (i = 0; lines[i] != NULL; i++) {
			g_autofree gchar *line = g_ascii_strdown(g_strstrip(lines[i]), -1);

			if (line[0] == '\0')
				continue;
			if (!g_strv_contains((const gchar *const *)before, line))
				work->domain_added = TRUE;
			if (list->len > 0)
				g_string_append_c(list, '\n');
			g_string_append(list, line);
		}
		save_add(work, AXIS_BOOKS_SETTING_DEVICE_DOMAINS, list->str);
		g_string_free(list, TRUE);
	}
	return axis_books_web_dispatch(self, request, save_run, save_done, work, save_work_free);
}

static void
decide_run(
	AxisBooks *self,
	gpointer   data
){
	DeviceAct *act = data;

	(void)axis_books_device_decide(self, &act->who, act->device, act->decision, &act->found, &act->refused,
		&act->error);
}

static HtmxResponse *
decide_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	DeviceAct *act = data;

	if (act->error != NULL)
		return axis_web_internal_error(request, act->error);
	if (!act->found)
		return not_found(request);
	if (act->refused != NULL)
		return axis_web_error_respond_link(request, 409, "Not changed", act->refused, AXIS_BOOKS_SENDING_PATH,
			"Back to Sending books");
	return axis_web_place_redirect(request, AXIS_BOOKS_SENDING_PATH, g_strcmp0(act->decision, "approve") == 0 ?
		"approved" : g_strcmp0(act->decision, "refuse") == 0 ? "refused" : "revoked", "devices");
}

static HtmxResponse *
handle_decide(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	const gchar *decision = params != NULL ? g_hash_table_lookup(params, "decision") : NULL;
	gint64 device = param_number(params, "n");
	DeviceAct *act;

	if (device == 0 || (g_strcmp0(decision, "approve") != 0 && g_strcmp0(decision, "refuse") != 0 &&
	    g_strcmp0(decision, "revoke") != 0))
		return not_found(request);
	act = device_act_new(request);
	act->device = device;
	act->decision = g_strdup(decision);
	return axis_books_web_dispatch(user_data, request, decide_run, decide_done, act, device_act_free);
}

/* ── The book's page ────────────────────────────────────────────── */

/* The sends, alone: what the card holds and what it asks for again. */
static HtmxNode *
sends_node(
	HtmxRequest     *request,
	gint64           book_id,
	const GPtrArray *sends,
	gboolean         open
){
	HtmxNode *block = HTMX_NODE(htmx_div_new());
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(block), "sends");
	/* While a send runs, the card asks for itself again. */
	if (open) {
		g_autofree gchar *href = g_strdup_printf("/books/%" G_GINT64_FORMAT "/sends", book_id);

		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-get", href);
		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-trigger", "every 5s");
		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-swap", "outerHTML");
	}
	for (i = 0; sends != NULL && i < sends->len; i++) {
		const AxisBooksSend *s = g_ptr_array_index(sends, i);
		g_autofree gchar *when = when_text(s->created_us);
		g_autofree gchar *what = axis_books_send_sentence(s);
		g_autofree gchar *head = axis_web_request_is_admin(request) ? g_strdup_printf("%s, to %s, %s, by %s:", when,
			s->device, g_strcmp0(s->why, "arrived") == 0 ? "because it arrived" : "by hand", s->user_name) :
			g_strdup_printf("%s, to %s, %s:", when, s->device, g_strcmp0(s->why, "arrived") == 0 ?
			"because it arrived" : "by hand");
		HtmxNode *row = HTMX_NODE(htmx_div_new());

		htmx_element_add_class(HTMX_ELEMENT(row), "send-row");
		ADD(row, para(NULL, head));
		ADD(row, para(NULL, what));
		if (s->hash_known && !s->hash_checked)
			ADD(row, para("help", "Axis had no checksum of this file to compare, and sent it as it is on disk."));
		ADD(block, row);
	}
	return block;
}

/* A field of a box ticked for a device: device-<id>=yes. */
#define DEVICE_BOX "device-"

/* The boxes of two devices or more, the default one ticked; when it is not
 * offered (it waits, say), the offered one that was added first. */
static HtmxNode *
send_boxes(
	HtmxRequest              *request,
	gint64                    book_id,
	const AxisBooksSendOffer *offer,
	gboolean                  again
){
	g_autofree gchar *action = g_strdup_printf("/books/%" G_GINT64_FORMAT "/send", book_id);
	HtmxNode *form = axis_web_auth_post_form(request, action);
	HtmxNode *set = htmx_node_new("fieldset");
	HtmxNode *legend = htmx_node_new("legend");
	HtmxNode *boxes = HTMX_NODE(htmx_div_new());
	const AxisBooksDevice *first = NULL;
	guint i;

	for (i = 0; i < offer->devices->len; i++) {
		const AxisBooksDevice *d = g_ptr_array_index(offer->devices, i);

		if (first == NULL || d->is_default || (!first->is_default && (d->added_us < first->added_us ||
		    (d->added_us == first->added_us && d->id < first->id))))
			first = d;
	}
	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	htmx_element_add_class(HTMX_ELEMENT(set), "send-devices");
	htmx_node_set_text_content(legend, "Send to");
	ADD(set, legend);
	htmx_element_add_class(HTMX_ELEMENT(boxes), "send-device-list");
	for (i = 0; i < offer->devices->len; i++) {
		const AxisBooksDevice *d = g_ptr_array_index(offer->devices, i);
		g_autofree gchar *id = g_strdup_printf("send-device-%" G_GINT64_FORMAT, d->id);
		g_autofree gchar *name = g_strdup_printf(DEVICE_BOX "%" G_GINT64_FORMAT, d->id);

		ADD(boxes, axis_web_storage_checkbox_full(id, d->name, name, FALSE, d == first));
	}
	ADD(set, boxes);
	ADD(form, set);
	ADD(form, axis_web_auth_button(again ? "Send again" : "Send", "button-primary"));
	return form;
}

static HtmxNode *
send_form(
	HtmxRequest              *request,
	gint64                    book_id,
	const AxisBooksSendOffer *offer,
	gboolean                  again
){
	g_autofree gchar *action = g_strdup_printf("/books/%" G_GINT64_FORMAT "/send", book_id);
	HtmxNode *form;
	HtmxNode *select;
	HtmxNode *label;
	guint i;

	if (offer->devices->len > 1)
		return send_boxes(request, book_id, offer, again);
	form = axis_web_auth_post_form(request, action);
	select = htmx_node_new("select");
	label = htmx_node_new("label");
	htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
	htmx_element_set_attribute(HTMX_ELEMENT(label), "for", "send-device");
	htmx_node_set_text_content(label, "Send to");
	ADD(form, label);
	htmx_element_set_id(HTMX_ELEMENT(select), "send-device");
	htmx_element_set_attribute(HTMX_ELEMENT(select), "name", "device");
	for (i = 0; i < offer->devices->len; i++) {
		const AxisBooksDevice *d = g_ptr_array_index(offer->devices, i);
		g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, d->id);
		HtmxNode *option = htmx_node_new("option");

		htmx_element_set_attribute(HTMX_ELEMENT(option), "value", value);
		htmx_node_set_text_content(option, d->name);
		ADD(select, option);
	}
	ADD(form, select);
	ADD(form, axis_web_auth_button(again ? "Send again" : "Send", "button-primary"));
	return form;
}

gchar *
axis_books_mail_sent_words(
	const gchar *format,
	gint64       size
){
	/* A MOBI-family file goes as the EPUB copy that Axis made; an EPUB or a PDF goes as it is. */
	if (axis_books_convert_format(format))
		return g_strdup_printf("Sends the EPUB copy that Axis made, %.1f MB", (gdouble)size / 1e6);
	{
		g_autofree gchar *word = format != NULL ? g_ascii_strup(format, -1) : g_strdup("");

		return g_strdup_printf("Sends the %s file, %.1f MB", word, (gdouble)size / 1e6);
	}
}

HtmxNode *
axis_books_mail_card(
	HtmxRequest              *request,
	gint64                    book_id,
	const AxisBooksSendOffer *offer
){
	HtmxNode *card;
	gboolean again = FALSE;
	gboolean warn = FALSE;
	guint i;

	if (!offer->may)
		return NULL;
	card = axis_web_storage_card("Send to Kindle");
	htmx_element_set_id(HTMX_ELEMENT(card), "send");
	for (i = 0; offer->sends != NULL && i < offer->sends->len; i++) {
		const AxisBooksSend *s = g_ptr_array_index(offer->sends, i);

		if (s->user_id != axis_web_request_get_user_id(request))
			continue;
		if (g_strcmp0(s->state, "failed") == 0 || g_strcmp0(s->state, "not_known") == 0 ||
		    g_strcmp0(s->state, "sent") == 0)
			again = TRUE;
		/* (The warning beside Send again: only after a send whose end was
		 * begun.) */
		if (i == 0 && (g_strcmp0(s->state, "not_known") == 0 || (g_strcmp0(s->state, "failed") == 0 && s->ending_at)))
			warn = TRUE;
		break;
	}
	if (offer->why_not != NULL) {
		ADD(card, para(NULL, offer->why_not));
	} else if (offer->has_file && offer->on) {
		g_autofree gchar *what = axis_books_mail_sent_words(offer->format, offer->size);
		g_autofree gchar *line = g_strdup_printf("%s; the mail server takes messages up to %.1f MB, "
			"and Amazon up to 50 MB of attachment. You sent %" G_GINT64_FORMAT " of %" G_GINT64_FORMAT " books in the "
			"last 24 hours.", what, (gdouble)offer->limit_bytes / 1e6, offer->person_day, offer->per_person);

		/* A Send with no box ticked comes back to the card. */
		if (g_strcmp0(htmx_request_get_query_param(request, AXIS_WEB_PLACE_DONE), "send-none") == 0)
			ADD(card, axis_web_browser_warning("Tick at least one device."));
		ADD(card, send_form(request, book_id, offer, again));
		if (warn)
			ADD(card, para("help", "If the mail server took the last send after all, Send again delivers a second "
				"copy: look on the device first."));
		ADD(card, para("help", line));
	}
	/* "Send to <device> when it arrives", while the book has no file. */
	if (!offer->has_file && !offer->handed_over && offer->on && offer->devices != NULL && offer->devices->len > 0) {
		g_autofree gchar *action = g_strdup_printf("/books/%" G_GINT64_FORMAT "/arrival", book_id);

		for (i = 0; i < offer->devices->len; i++) {
			const AxisBooksDevice *d = g_ptr_array_index(offer->devices, i);
			g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, d->id);
			g_autofree gchar *label = NULL;
			gboolean on = FALSE;
			guint k;
			HtmxNode *form;

			for (k = 0; offer->wishes != NULL && k < offer->wishes->len; k++)
				on = on || ((const AxisBooksDevice *)g_ptr_array_index(offer->wishes, k))->id == d->id;
			label = on ? g_strdup_printf("Do not send to %s when it arrives", d->name) :
				g_strdup_printf("Send to %s when it arrives", d->name);
			form = axis_web_auth_post_form(request, action);
			htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
			ADD(form, axis_web_auth_hidden("device", value));
			ADD(form, axis_web_auth_hidden("on", on ? "no" : "yes"));
			ADD(form, axis_web_auth_button(label, "button-small"));
			if (on) {
				g_autofree gchar *text = g_strdup_printf("Axis sends it to %s once it is filed.", d->name);

				ADD(card, para(NULL, text));
			}
			ADD(card, form);
		}
	}
	ADD(card, sends_node(request, book_id, offer->sends, offer->open));
	return card;
}

typedef struct
{
	AxisBooksPerson     who;
	gchar              *user;
	gint64              book;
	gint64              device;
	GArray             *devices;	/* gint64, of a send: each device ticked, once */
	gboolean            again;
	gboolean            on;
	AxisBooksAskAnswer  answer;
	gboolean            found;
	gchar              *refused;
	GPtrArray          *sends;
	gboolean            open;
	GError             *error;
} SendAct;

static void
send_act_free(gpointer data)
{
	SendAct *act = data;

	g_free(act->user);
	g_clear_pointer(&act->devices, g_array_unref);
	axis_books_ask_answer_clear(&act->answer);
	g_free(act->refused);
	g_clear_pointer(&act->sends, g_ptr_array_unref);
	g_clear_error(&act->error);
	g_free(act);
}

static SendAct *
send_act_new(
	HtmxRequest *request,
	gint64       book
){
	SendAct *act = g_new0(SendAct, 1);

	person_of(request, &act->who);
	act->user = g_strdup(act->who.name);
	act->who.name = act->user;
	act->book = book;
	return act;
}

static void
send_run(
	AxisBooks *self,
	gpointer   data
){
	SendAct *act = data;

	(void)axis_books_send_ask_several(self, act->book, &act->who, (const gint64 *)(gpointer)act->devices->data,
		act->devices->len, act->again, &act->answer, &act->error);
}

/* "27 December at 14:05", in the daemon's time zone. */
static gchar *
day_text(gint64 us)
{
	g_autoptr(GDateTime) at = us > 0 ? g_date_time_new_from_unix_local(us / G_USEC_PER_SEC) : NULL;

	return at != NULL ? g_date_time_format(at, "%-d %B at %H:%M") : g_strdup("?");
}

/* "Send it again?": each device asked for, with what becomes of it; nothing
 * is sent before its button. */
static HtmxResponse *
again_page(
	HtmxRequest *request,
	SendAct     *act
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *book = g_strdup_printf("/books/%" G_GINT64_FORMAT, act->book);
	g_autofree gchar *action = g_strdup_printf("/books/%" G_GINT64_FORMAT "/send", act->book);
	g_autofree gchar *button = NULL;
	const GPtrArray *devices = act->answer.devices;
	HtmxHeading *h1 = htmx_h1_new();
	HtmxNode *card = axis_web_storage_card("Send it again?");
	HtmxNode *form = axis_web_auth_post_form(request, action);
	HtmxNode *list = HTMX_NODE(htmx_ul_new());
	gboolean one = devices->len == 1;
	guint i;

	htmx_node_set_text_content(HTMX_NODE(h1), "Send it again?");
	ADD(content, h1);
	ADD(card, para(NULL, one ? "You sent this book to this device within the last 24 hours. If that send reached the "
		"device, sending it again delivers a second copy. Look on the device first." : "You sent this book to at "
		"least one of these devices within the last 24 hours. If that send reached the device, sending it again "
		"delivers a second copy. Look on the device first."));
	for (i = 0; i < devices->len; i++) {
		const AxisBooksAskDevice *d = g_ptr_array_index(devices, i);
		g_autofree gchar *when = d->last_us > 0 ? day_text(d->last_us) : NULL;
		g_autofree gchar *line = when != NULL ? g_strdup_printf("%s: sent on %s; it is sent again.", d->name, when) :
			g_strdup_printf("%s: not sent yet; it is sent now.", d->name);
		g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, d->id);

		ADD(list, htmx_li_new_with_text(line));
		if (one) {
			ADD(form, axis_web_auth_hidden("device", id));
		} else {
			g_autofree gchar *name = g_strdup_printf(DEVICE_BOX "%s", id);

			ADD(form, axis_web_auth_hidden(name, "yes"));
		}
	}
	ADD(card, list);
	ADD(form, axis_web_auth_hidden("again", "yes"));
	button = one ? g_strdup("Send it again") : g_strdup_printf("Send to these %u devices", devices->len);
	ADD(form, axis_web_auth_button(button, "button-primary"));
	ADD(card, form);
	ADD(card, words_link(NULL, axis_web_browser_link(book, "Back to the book"), NULL));
	ADD(content, card);
	return axis_web_page_respond(request, "Send it again?", HTMX_NODE(content));
}

static HtmxResponse *
send_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	SendAct *act = data;
	g_autofree gchar *book = g_strdup_printf("/books/%" G_GINT64_FORMAT, act->book);
	gboolean several = act->devices->len > 1;

	if (act->error != NULL)
		return axis_web_internal_error(request, act->error);
	if (act->answer.not_found)
		return not_found(request);
	if (act->answer.refused != NULL)
		return axis_web_error_respond_link(request, 409, "Not sent", act->answer.refused, book, "Back to the book");
	if (act->answer.open)
		return axis_web_place_redirect(request, book, several ? "send-open-several" : "send-open", "send");
	if (act->answer.confirm)
		return act->answer.devices != NULL && act->answer.devices->len > 0 ? again_page(request, act) :
			not_found(request);
	return axis_web_place_redirect(request, book, several ? "send-queued-several" : "send-queued", "send");
}

/* The devices of a send: each box ticked (device-<id>=yes), and the one
 * field of the card of one device, which pages drawn before the boxes send
 * too (device=<id>), each once.  FALSE when one is not a number, or when
 * there are more than a person holds. */
static gboolean
form_devices(
	HtmxRequest  *request,
	GArray      **out
){
	GHashTable *fields = htmx_request_get_form_data(request);
	GHashTableIter iter;
	gpointer key;
	gpointer value;

	*out = g_array_new(FALSE, FALSE, sizeof(gint64));
	if (htmx_request_get_form_value(request, "device") != NULL) {
		gint64 id = form_number(request, "device");

		if (id == 0)
			return FALSE;
		g_array_append_val(*out, id);
	}
	if (fields == NULL)
		return TRUE;
	g_hash_table_iter_init(&iter, fields);
	while (g_hash_table_iter_next(&iter, &key, &value)) {
		const gchar *digits = (const gchar *)key + strlen(DEVICE_BOX);
		guint64 n = 0;
		gboolean known = FALSE;
		gint64 id;
		guint i;

		if (!g_str_has_prefix(key, DEVICE_BOX) || g_strcmp0(value, "yes") != 0)
			continue;
		if (digits[0] == '0' || !g_ascii_string_to_unsigned(digits, 10, 1, G_MAXINT64, &n, NULL))
			return FALSE;
		id = (gint64)n;
		for (i = 0; i < (*out)->len && !known; i++)
			known = g_array_index(*out, gint64, i) == id;
		if (!known)
			g_array_append_val(*out, id);
		if ((*out)->len > AXIS_BOOKS_MAX_DEVICES)
			return FALSE;
	}
	return TRUE;
}

static HtmxResponse *
handle_send(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 book = param_number(params, "id");
	SendAct *act;

	if (book == 0)
		return not_found(request);
	if (!axis_web_request_may_handle_books(request))
		return axis_web_error_respond(request, 403, "Not allowed", "You may not read or send books. An administrator "
			"decides who may, under Users.");
	act = send_act_new(request, book);
	act->again = g_strcmp0(htmx_request_get_form_value(request, "again"), "yes") == 0;
	if (!form_devices(request, &act->devices)) {
		send_act_free(act);
		return not_found(request);
	}
	/* No box ticked: the card again, saying so, and nothing sent. */
	if (act->devices->len == 0) {
		g_autofree gchar *path = g_strdup_printf("/books/%" G_GINT64_FORMAT, book);

		send_act_free(act);
		return axis_web_place_redirect(request, path, "send-none", "send");
	}
	return axis_books_web_dispatch(user_data, request, send_run, send_done, act, send_act_free);
}

static void
sends_run(
	AxisBooks *self,
	gpointer   data
){
	SendAct *act = data;

	(void)axis_books_sends_list(self, act->book, &act->who, &act->sends, &act->open, &act->error);
}

static HtmxResponse *
sends_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	SendAct *act = data;
	HtmxNode *block;
	HtmxResponse *response;
	g_autofree gchar *markup = NULL;

	if (act->error != NULL)
		return axis_web_internal_error(request, act->error);
	block = sends_node(request, act->book, act->sends, act->open);
	markup = htmx_element_render(HTMX_ELEMENT(block));
	g_object_unref(block);
	response = htmx_response_new();
	htmx_response_set_content(response, markup);
	htmx_response_set_content_type(response, "text/html; charset=utf-8");
	htmx_response_add_header(response, "Vary", "HX-Request, HX-History-Restore-Request");
	htmx_response_add_header(response, "Cache-Control", "no-store");
	return response;
}

static HtmxResponse *
handle_sends(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 book = param_number(params, "id");

	if (book == 0 || !axis_web_request_may_handle_books(request))
		return not_found(request);
	return axis_books_web_dispatch(user_data, request, sends_run, sends_done, send_act_new(request, book),
		send_act_free);
}

static void
arrival_run(
	AxisBooks *self,
	gpointer   data
){
	SendAct *act = data;

	(void)axis_books_wish_set(self, act->book, 0, &act->who, act->device, act->on, &act->found, &act->refused,
		&act->error);
}

static HtmxResponse *
arrival_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	SendAct *act = data;
	g_autofree gchar *book = g_strdup_printf("/books/%" G_GINT64_FORMAT, act->book);

	if (act->error != NULL)
		return axis_web_internal_error(request, act->error);
	if (!act->found)
		return not_found(request);
	if (act->refused != NULL)
		return axis_web_error_respond_link(request, 409, "Not changed", act->refused, book, "Back to the book");
	return axis_web_place_redirect(request, book, act->on ? "wish-on" : "wish-off", "send");
}

static HtmxResponse *
handle_arrival(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 book = param_number(params, "id");
	SendAct *act;

	if (book == 0 || !axis_web_request_may_handle_books(request))
		return not_found(request);
	act = send_act_new(request, book);
	act->device = form_number(request, "device");
	act->on = g_strcmp0(htmx_request_get_form_value(request, "on"), "no") != 0;
	if (act->device == 0) {
		send_act_free(act);
		return not_found(request);
	}
	return axis_books_web_dispatch(user_data, request, arrival_run, arrival_done, act, send_act_free);
}

/* ── A follow's own page ────────────────────────────────────────── */

HtmxNode *
axis_books_mail_follow_card(
	HtmxRequest               *request,
	gint64                     follow_id,
	const AxisBooksFollowSend *send
){
	g_autofree gchar *action = g_strdup_printf("/books/follows/%" G_GINT64_FORMAT "/arrival", follow_id);
	HtmxNode *card;
	guint i;

	if (!axis_web_request_may_handle_books(request) || !send->on || send->devices == NULL)
		return NULL;
	card = axis_web_storage_card("Send to Kindle");
	htmx_element_set_id(HTMX_ELEMENT(card), "send");
	if (send->devices->len == 0) {
		ADD(card, words_link("You have no approved device address: ", axis_web_browser_link(AXIS_BOOKS_DEVICES_PATH,
			"add one on your devices"), "."));
		return card;
	}
	ADD(card, para(NULL, "Axis can send each book that this follow adds to one of your devices once the book is "
		"filed. A book handed to an ingest folder, or of a format that is not sent, is not sent."));
	for (i = 0; i < send->devices->len; i++) {
		const AxisBooksDevice *d = g_ptr_array_index(send->devices, i);
		g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, d->id);
		g_autofree gchar *label = NULL;
		gboolean on = FALSE;
		guint k;
		HtmxNode *form;

		for (k = 0; send->wishes != NULL && k < send->wishes->len; k++)
			on = on || ((const AxisBooksDevice *)g_ptr_array_index(send->wishes, k))->id == d->id;
		label = on ? g_strdup_printf("Do not send its new books to %s", d->name) :
			g_strdup_printf("Send its new books to %s when they arrive", d->name);
		form = axis_web_auth_post_form(request, action);
		htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
		ADD(form, axis_web_auth_hidden("device", value));
		ADD(form, axis_web_auth_hidden("on", on ? "no" : "yes"));
		ADD(form, axis_web_auth_button(label, "button-small"));
		ADD(card, form);
	}
	return card;
}

static void
follow_arrival_run(
	AxisBooks *self,
	gpointer   data
){
	SendAct *act = data;

	(void)axis_books_wish_set(self, 0, act->book, &act->who, act->device, act->on, &act->found, &act->refused,
		&act->error);
}

static HtmxResponse *
follow_arrival_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	SendAct *act = data;
	g_autofree gchar *follow = g_strdup_printf("/books/follows/%" G_GINT64_FORMAT, act->book);

	if (act->error != NULL)
		return axis_web_internal_error(request, act->error);
	if (!act->found)
		return not_found(request);
	if (act->refused != NULL)
		return axis_web_error_respond_link(request, 409, "Not changed", act->refused, follow, "Back to the follow");
	return axis_web_place_redirect(request, follow, NULL, "send");
}

/* (act->book holds the follow's id.) */
static HtmxResponse *
handle_follow_arrival(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 follow = param_number(params, "id");
	SendAct *act;

	if (follow == 0 || !axis_web_request_may_handle_books(request))
		return not_found(request);
	act = send_act_new(request, follow);
	act->device = form_number(request, "device");
	act->on = g_strcmp0(htmx_request_get_form_value(request, "on"), "no") != 0;
	if (act->device == 0) {
		send_act_free(act);
		return not_found(request);
	}
	return axis_books_web_dispatch(user_data, request, follow_arrival_run, follow_arrival_done, act, send_act_free);
}

/* ── The notice ─────────────────────────────────────────────────── */

static gboolean
mail_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	return axis_books_mail_notice(user_data, items, error);
}

/* ── Routes ─────────────────────────────────────────────────────── */

void
axis_books_mail_register(
	AxisBooks *self,
	AxisWeb   *web
){
	axis_web_add_account_card(web, account_card, self);
	axis_web_add_attention_source(web, "the mail server for books", mail_source, self);
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_BOOKS_DEVICES_PATH, AXIS_WEB_ROUTE_DEFAULT, handle_devices, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_DEVICES_PATH, AXIS_WEB_ROUTE_DEFAULT, handle_add, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_DEVICES_PATH "/:n/rename", AXIS_WEB_ROUTE_DEFAULT,
		handle_rename, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_DEVICES_PATH "/:n/default", AXIS_WEB_ROUTE_DEFAULT,
		handle_default, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_DEVICES_PATH "/:n/remove", AXIS_WEB_ROUTE_DEFAULT,
		handle_remove, self);
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_BOOKS_SENDING_PATH, AXIS_WEB_ROUTE_ADMIN, handle_sending, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_SENDING_PATH, AXIS_WEB_ROUTE_ADMIN, handle_save, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_SENDING_PATH "/check", AXIS_WEB_ROUTE_ADMIN, handle_check,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_SENDING_PATH "/devices/:n/:decision", AXIS_WEB_ROUTE_ADMIN,
		handle_decide, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/books/:id/send", AXIS_WEB_ROUTE_DEFAULT, handle_send, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/books/:id/sends", AXIS_WEB_ROUTE_DEFAULT, handle_sends, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/books/:id/arrival", AXIS_WEB_ROUTE_DEFAULT, handle_arrival, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/books/follows/:id/arrival", AXIS_WEB_ROUTE_DEFAULT,
		handle_follow_arrival, self);
}
