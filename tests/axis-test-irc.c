/*
 * axis-test-irc.c - an IRC network of one server on loopback, for tests
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Each connection has a thread that reads it; anyone writes, a line at a
 * time.
 */

#include "axis-test-irc.h"

#include <string.h>

#include "import/axis-book-zip-write.h"

#define LOOPBACK_NUMBER "2130706433"

typedef struct
{
	gchar            *match;
	gchar            *reply;	/* nullable: an offer */
	gint              left;	/* times, -1 for every one */
	AxisTestIrcOffer  offer;	/* its texts are its own */
} Rule;

typedef struct
{
	gchar  *text;
	gint64  at_us;
} Line;

/* A connection of a client. */
typedef struct
{
	gint           refs;
	AxisTestIrc   *irc;
	GSocket       *socket;
	GIOStream     *stream;	/* TLS, once it is there */
	gchar         *nick;
	gboolean       welcomed;
	GMutex         writing;
} Client;

/* A file on offer: a port of its own. */
typedef struct
{
	AxisTestIrc *irc;
	GSocket     *socket;
	GBytes      *file;
	gsize        stop_after;
	gsize        more;
	gboolean     stall;
	GThread     *thread;
} Given;

struct _AxisTestIrc
{
	GMutex        lock;
	GCond         changed;
	GCancellable *stop;
	GSocket      *socket;
	guint16       port;
	gchar        *network;
	GThread      *thread;
	gboolean      up;
	gchar        *certificate;
	gchar        *key;
	gchar        *names;
	gchar        *topic;
	GPtrArray    *rules;	/* Rule */
	GPtrArray    *lines;	/* Line */
	GPtrArray    *threads;	/* GThread: of the connections */
	GPtrArray    *given;	/* Given */
	Client       *client;	/* the last one that is open */
	guint         n_connections;
	guint         n_open;
	guint         n_file_connections;
	gsize         file_received;
};

static void
rule_free(Rule *rule)
{
	g_free(rule->match);
	g_free(rule->reply);
	g_free((gchar *)rule->offer.nick);
	g_free((gchar *)rule->offer.name);
	g_free((gchar *)rule->offer.address);
	g_clear_pointer(&rule->offer.file, g_bytes_unref);
	g_free(rule);
}

static void
line_free(Line *line)
{
	g_free(line->text);
	g_free(line);
}

static void
client_unref(Client *client)
{
	if (!g_atomic_int_dec_and_test(&client->refs))
		return;
	g_clear_object(&client->stream);
	g_clear_object(&client->socket);
	g_free(client->nick);
	g_mutex_clear(&client->writing);
	g_free(client);
}

/* A socket that listens on 127.0.0.1, at @port when that is not 0. */
static GSocket *
listening(guint16 *port)
{
	g_autoptr(GInetAddress) loopback = g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
	g_autoptr(GSocketAddress) at = g_inet_socket_address_new(loopback, *port);
	g_autoptr(GSocketAddress) bound = NULL;
	g_autoptr(GError) error = NULL;
	GSocket *socket = g_socket_new(G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, &error);

	g_assert_no_error(error);
	g_socket_bind(socket, at, TRUE, &error);
	g_assert_no_error(error);
	g_socket_listen(socket, &error);
	g_assert_no_error(error);
	bound = g_socket_get_local_address(socket, &error);
	g_assert_no_error(error);
	*port = g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(bound));
	return socket;
}

/* ── Giving a file ──────────────────────────────────────────────── */

static gpointer
give(gpointer data)
{
	Given *given = data;
	AxisTestIrc *irc = given->irc;

	for (;;) {
		g_autoptr(GSocket) client = g_socket_accept(given->socket, irc->stop, NULL);
		gsize length = 0;
		const guint8 *bytes = g_bytes_get_data(given->file, &length);
		g_autofree guint8 *more = g_malloc0(given->more + 1);
		gsize most = given->stop_after > 0 ? MIN(given->stop_after, length) : length;
		gsize sent = 0;
		gchar got[64];
		gssize n = 0;

		if (client == NULL)
			return NULL;
		g_mutex_lock(&irc->lock);
		irc->n_file_connections++;
		g_cond_broadcast(&irc->changed);
		g_mutex_unlock(&irc->lock);
		while (sent < most && n >= 0) {
			n = g_socket_send(client, (const gchar *)bytes + sent, most - sent, irc->stop, NULL);
			sent += n > 0 ? (gsize)n : 0;
		}
		if (n >= 0 && given->more > 0 && given->stop_after == 0)
			(void)g_socket_send(client, (const gchar *)more, given->more, irc->stop, NULL);
		if (!given->stall)
			(void)g_socket_shutdown(client, FALSE, TRUE, NULL);
		/* What the client writes, until it closes. */
		while ((n = g_socket_receive(client, got, sizeof(got), irc->stop, NULL)) > 0) {
			g_mutex_lock(&irc->lock);
			irc->file_received += (gsize)n;
			g_mutex_unlock(&irc->lock);
		}
	}
}

/* ── Saying something ───────────────────────────────────────────── */

static void
write_line(
	Client      *client,
	const gchar *text
){
	g_auto(GStrv) parts = g_strsplit(text, "%n", -1);
	g_autofree gchar *whole = g_strjoinv(client->nick != NULL ? client->nick : "*", parts);
	g_autofree gchar *line = g_strconcat(whole, "\r\n", NULL);

	/* An error is always taken and freed: some versions of the TLS backend
	 * leak the error of a failed read or write when none is asked for. */
	g_autoptr(GError) error = NULL;

	g_mutex_lock(&client->writing);
	if (client->stream != NULL)
		(void)g_output_stream_write_all(g_io_stream_get_output_stream(client->stream), line, strlen(line), NULL,
			client->irc->stop, &error);
	g_mutex_unlock(&client->writing);
}

static void
write_lines(
	Client      *client,
	const gchar *text
){
	g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
	guint i;

	for (i = 0; lines[i] != NULL; i++) {
		if (lines[i][0] != '\0')
			write_line(client, lines[i]);
	}
}

G_GNUC_PRINTF(2, 3)
static void
sayf(
	Client      *client,
	const gchar *format,
	...
){
	g_autofree gchar *text = NULL;
	va_list args;

	va_start(args, format);
	text = g_strdup_vprintf(format, args);
	va_end(args);
	write_line(client, text);
}

/* Puts @offer's file at a port, and offers it. */
static void
make_offer(
	Client                 *client,
	const AxisTestIrcOffer *offer
){
	AxisTestIrc *irc = client->irc;
	Given *given = g_new0(Given, 1);
	g_autofree gchar *size = offer->size < 0 ? g_strdup("") : g_strdup_printf(" %" G_GINT64_FORMAT, offer->size > 0 ?
		offer->size : (gint64)g_bytes_get_size(offer->file));
	guint16 port = 0;

	given->irc = irc;
	given->socket = listening(&port);
	given->file = g_bytes_ref(offer->file);
	given->stop_after = offer->stop_after;
	given->stall = offer->stall;
	given->more = offer->more;
	given->thread = g_thread_new("irc-file", give, given);
	g_mutex_lock(&irc->lock);
	g_ptr_array_add(irc->given, given);
	g_mutex_unlock(&irc->lock);
	sayf(client, ":%s!bot@bots.example.org PRIVMSG %%n :\001DCC SEND \"%s\" %s %u%s\001", offer->nick, offer->name,
		offer->address != NULL ? offer->address : LOOPBACK_NUMBER, offer->port < 0 ? 0 : offer->port > 0 ? (guint)offer->port :
		port, size);
}

/* What was told for @line: the last answer, and the first offer that is left;
 * each may be %NULL. */
static void
rules_for(
	AxisTestIrc  *irc,
	const gchar  *line,
	gchar       **reply,
	Rule        **offer
){
	guint i;

	*reply = NULL;
	*offer = NULL;
	g_mutex_lock(&irc->lock);
	for (i = 0; i < irc->rules->len; i++) {
		Rule *rule = g_ptr_array_index(irc->rules, i);

		if (rule->left == 0 || strstr(line, rule->match) == NULL)
			continue;
		if (rule->reply != NULL) {
			/* (One that is told for the first lines goes before one for all.) */
			if (*reply != NULL && rule->left < 0)
				continue;
			g_free(*reply);
			*reply = g_strdup(rule->reply);
			if (rule->left > 0)
				rule->left--;
		} else if (*offer == NULL) {
			if (rule->left > 0)
				rule->left--;
			*offer = g_new0(Rule, 1);
			(*offer)->offer = rule->offer;
			(*offer)->offer.nick = g_strdup(rule->offer.nick);
			(*offer)->offer.name = g_strdup(rule->offer.name);
			(*offer)->offer.address = g_strdup(rule->offer.address);
			(*offer)->offer.file = g_bytes_ref(rule->offer.file);
		}
	}
	g_mutex_unlock(&irc->lock);
}

/* ── A client's lines ───────────────────────────────────────────── */

static void
say_names(
	Client      *client,
	const gchar *channel
){
	g_autofree gchar *names = NULL;

	g_mutex_lock(&client->irc->lock);
	names = g_strdup(client->irc->names);
	g_mutex_unlock(&client->irc->lock);
	sayf(client, ":" AXIS_TEST_IRC_SERVER " 353 %%n = %s :%%n %s", channel, names);
	sayf(client, ":" AXIS_TEST_IRC_SERVER " 366 %%n %s :End of /NAMES list.", channel);
}

static void
say_joined(
	Client      *client,
	const gchar *channel
){
	g_autofree gchar *topic = NULL;

	g_mutex_lock(&client->irc->lock);
	topic = g_strdup(client->irc->topic);
	g_mutex_unlock(&client->irc->lock);
	sayf(client, ":%%n!axis@home.example.net JOIN :%s", channel);
	if (topic != NULL)
		sayf(client, ":" AXIS_TEST_IRC_SERVER " 332 %%n %s :%s", channel, topic);
	say_names(client, channel);
}

static void
on_line(
	Client      *client,
	const gchar *text
){
	AxisTestIrc *irc = client->irc;
	g_autofree gchar *reply = NULL;
	Rule *offer = NULL;
	Line *line = g_new0(Line, 1);

	line->text = g_strdup(text);
	line->at_us = g_get_monotonic_time();
	/* Before a test can see the line: what it tells after it has waited for
	 * a line is for the lines that follow, never for that one. */
	rules_for(irc, text, &reply, &offer);
	g_mutex_lock(&irc->lock);
	g_ptr_array_add(irc->lines, line);
	g_cond_broadcast(&irc->changed);
	g_mutex_unlock(&irc->lock);
	if (g_str_has_prefix(text, "NICK ")) {
		g_free(client->nick);
		client->nick = g_strdup(text + 5);
	}
	if (reply != NULL) {
		write_lines(client, reply);
	} else if (g_str_has_prefix(text, "NICK ") && !client->welcomed) {
		/* Nobody is welcomed who has not answered one. */
		write_line(client, ":" AXIS_TEST_IRC_SERVER " NOTICE * :*** Looking up your hostname");
		write_line(client, "PING :welcome-1234");
	} else if (strcmp(text, "PONG :welcome-1234") == 0 || strcmp(text, "PONG welcome-1234") == 0) {
		client->welcomed = TRUE;
		write_line(client, ":" AXIS_TEST_IRC_SERVER " 001 %n :Welcome to the Example network %n");
		write_line(client, ":" AXIS_TEST_IRC_SERVER " 372 %n :- Be kind.");
		write_line(client, ":" AXIS_TEST_IRC_SERVER " 376 %n :End of /MOTD command.");
	} else if (g_str_has_prefix(text, "JOIN ")) {
		say_joined(client, text + 5 + (text[5] == ':' ? 1 : 0));
	} else if (g_str_has_prefix(text, "NAMES ")) {
		say_names(client, text + 6 + (text[6] == ':' ? 1 : 0));
	} else if (g_str_has_prefix(text, "PING ")) {
		sayf(client, ":" AXIS_TEST_IRC_SERVER " PONG " AXIS_TEST_IRC_SERVER " %s", text + 5);
	} else if (g_str_has_prefix(text, "QUIT")) {
		write_line(client, "ERROR :Closing Link: goodbye");
	}
	if (offer != NULL) {
		make_offer(client, &offer->offer);
		rule_free(offer);
	}
}

static gpointer
serve(gpointer data)
{
	Client *client = data;
	AxisTestIrc *irc = client->irc;
	g_autoptr(GSocketConnection) connection = g_socket_connection_factory_create_connection(client->socket);
	g_autoptr(GTlsCertificate) certificate = NULL;
	g_autoptr(GIOStream) stream = NULL;
	g_autoptr(GDataInputStream) lines = NULL;
	g_autoptr(GError) error = NULL;

	g_mutex_lock(&irc->lock);
	certificate = g_tls_certificate_new_from_files(irc->certificate, irc->key, &error);
	g_mutex_unlock(&irc->lock);
	g_assert_no_error(error);
	stream = g_tls_server_connection_new(G_IO_STREAM(connection), certificate, &error);
	g_assert_no_error(error);
	/* (Each error below is taken and freed, as in the writing of a line.) */
	if (g_tls_connection_handshake(G_TLS_CONNECTION(stream), irc->stop, &error)) {
		g_mutex_lock(&client->writing);
		client->stream = g_object_ref(stream);
		g_mutex_unlock(&client->writing);
		lines = g_data_input_stream_new(g_io_stream_get_input_stream(stream));
		g_data_input_stream_set_newline_type(lines, G_DATA_STREAM_NEWLINE_TYPE_CR_LF);
		for (;;) {
			g_autoptr(GError) read_error = NULL;
			g_autofree gchar *line = g_data_input_stream_read_line(lines, NULL, irc->stop, &read_error);

			if (line == NULL)
				break;
			on_line(client, line);
			if (g_str_has_prefix(line, "QUIT"))
				break;
		}
		g_mutex_lock(&client->writing);
		g_clear_object(&client->stream);
		g_mutex_unlock(&client->writing);
	}
	g_clear_error(&error);
	(void)g_io_stream_close(G_IO_STREAM(connection), NULL, &error);
	g_mutex_lock(&irc->lock);
	irc->n_open--;
	if (irc->client == client)
		irc->client = NULL;
	g_cond_broadcast(&irc->changed);
	g_mutex_unlock(&irc->lock);
	client_unref(client);
	return NULL;
}

static gpointer
listen_for(gpointer data)
{
	AxisTestIrc *irc = data;

	for (;;) {
		GSocket *socket = g_socket_accept(irc->socket, irc->stop, NULL);
		Client *client;

		if (socket == NULL)
			return NULL;
		g_mutex_lock(&irc->lock);
		if (!irc->up) {
			g_mutex_unlock(&irc->lock);
			(void)g_socket_close(socket, NULL);
			g_object_unref(socket);
			continue;
		}
		client = g_new0(Client, 1);
		client->refs = 1;
		client->irc = irc;
		client->socket = socket;
		g_mutex_init(&client->writing);
		irc->client = client;
		irc->n_connections++;
		irc->n_open++;
		g_ptr_array_add(irc->threads, g_thread_new("irc-client", serve, client));
		g_mutex_unlock(&irc->lock);
	}
}

/* ── The server ─────────────────────────────────────────────────── */

AxisTestIrc *
axis_test_irc_new(void)
{
	AxisTestIrc *irc = g_new0(AxisTestIrc, 1);

	g_mutex_init(&irc->lock);
	g_cond_init(&irc->changed);
	irc->stop = g_cancellable_new();
	irc->up = TRUE;
	irc->certificate = g_strdup(AXIS_TEST_IRC_CERTIFICATE);
	irc->key = g_strdup(AXIS_TEST_IRC_KEY);
	irc->names = g_strdup("+ShelfBot +LanternServ +CopperBot +GateServ +MillBot @Keeper +search Passer");
	irc->topic = g_strdup("Search with @search | Be patient");
	irc->rules = g_ptr_array_new_with_free_func((GDestroyNotify)rule_free);
	irc->lines = g_ptr_array_new_with_free_func((GDestroyNotify)line_free);
	irc->threads = g_ptr_array_new();
	irc->given = g_ptr_array_new();
	irc->socket = listening(&irc->port);
	irc->network = g_strdup_printf("127.0.0.1:%u", irc->port);
	irc->thread = g_thread_new("irc", listen_for, irc);
	return irc;
}

void
axis_test_irc_free(AxisTestIrc *irc)
{
	guint i;

	if (irc == NULL)
		return;
	g_cancellable_cancel(irc->stop);
	g_thread_join(irc->thread);
	for (i = 0; i < irc->threads->len; i++)
		g_thread_join(g_ptr_array_index(irc->threads, i));
	for (i = 0; i < irc->given->len; i++) {
		Given *given = g_ptr_array_index(irc->given, i);

		g_thread_join(given->thread);
		g_object_unref(given->socket);
		g_bytes_unref(given->file);
		g_free(given);
	}
	g_ptr_array_unref(irc->threads);
	g_ptr_array_unref(irc->given);
	g_ptr_array_unref(irc->rules);
	g_ptr_array_unref(irc->lines);
	g_object_unref(irc->socket);
	g_object_unref(irc->stop);
	g_free(irc->network);
	g_free(irc->certificate);
	g_free(irc->key);
	g_free(irc->names);
	g_free(irc->topic);
	g_cond_clear(&irc->changed);
	g_mutex_clear(&irc->lock);
	g_free(irc);
}

const gchar *
axis_test_irc_network(AxisTestIrc *irc)
{
	return irc->network;
}

void
axis_test_irc_present(
	AxisTestIrc *irc,
	const gchar *certificate,
	const gchar *key
){
	g_mutex_lock(&irc->lock);
	g_free(irc->certificate);
	g_free(irc->key);
	irc->certificate = g_strdup(certificate);
	irc->key = g_strdup(key);
	g_mutex_unlock(&irc->lock);
}

void
axis_test_irc_up(
	AxisTestIrc *irc,
	gboolean     up
){
	g_mutex_lock(&irc->lock);
	irc->up = up;
	g_mutex_unlock(&irc->lock);
}

void
axis_test_irc_on_first(
	AxisTestIrc *irc,
	guint        times,
	const gchar *match,
	const gchar *reply
){
	guint i;

	g_mutex_lock(&irc->lock);
	for (i = irc->rules->len; i > 0; i--) {
		const Rule *rule = g_ptr_array_index(irc->rules, i - 1);

		if (rule->reply != NULL && strcmp(rule->match, match) == 0 && ((times == 0) == (rule->left < 0) || reply == NULL))
			g_ptr_array_remove_index(irc->rules, i - 1);
	}
	if (reply != NULL) {
		Rule *rule = g_new0(Rule, 1);

		rule->match = g_strdup(match);
		rule->reply = g_strdup(reply);
		rule->left = times == 0 ? -1 : (gint)times;
		g_ptr_array_add(irc->rules, rule);
	}
	g_mutex_unlock(&irc->lock);
}

void
axis_test_irc_on(
	AxisTestIrc *irc,
	const gchar *match,
	const gchar *reply
){
	axis_test_irc_on_first(irc, 0, match, reply);
}

void
axis_test_irc_names(
	AxisTestIrc *irc,
	const gchar *names
){
	g_mutex_lock(&irc->lock);
	g_free(irc->names);
	irc->names = g_strdup(names);
	g_mutex_unlock(&irc->lock);
}

void
axis_test_irc_topic(
	AxisTestIrc *irc,
	const gchar *topic
){
	g_mutex_lock(&irc->lock);
	g_free(irc->topic);
	irc->topic = g_strdup(topic);
	g_mutex_unlock(&irc->lock);
}

void
axis_test_irc_offers(
	AxisTestIrc            *irc,
	const gchar            *match,
	guint                   times,
	const AxisTestIrcOffer *offer
){
	Rule *rule = g_new0(Rule, 1);

	rule->match = g_strdup(match);
	rule->left = times == 0 ? -1 : (gint)times;
	rule->offer = *offer;
	rule->offer.nick = g_strdup(offer->nick);
	rule->offer.name = g_strdup(offer->name);
	rule->offer.address = g_strdup(offer->address);
	rule->offer.file = g_bytes_ref(offer->file);
	g_mutex_lock(&irc->lock);
	g_ptr_array_add(irc->rules, rule);
	g_mutex_unlock(&irc->lock);
}

void
axis_test_irc_forget(AxisTestIrc *irc)
{
	g_mutex_lock(&irc->lock);
	g_ptr_array_set_size(irc->rules, 0);
	g_mutex_unlock(&irc->lock);
}

static Client *
open_client(AxisTestIrc *irc)
{
	Client *client;

	g_mutex_lock(&irc->lock);
	client = irc->client;
	if (client != NULL)
		g_atomic_int_inc(&client->refs);
	g_mutex_unlock(&irc->lock);
	g_assert_nonnull(client);
	return client;
}

void
axis_test_irc_offer_now(
	AxisTestIrc            *irc,
	const AxisTestIrcOffer *offer
){
	Client *client = open_client(irc);

	make_offer(client, offer);
	client_unref(client);
}

void
axis_test_irc_say(
	AxisTestIrc *irc,
	const gchar *line
){
	Client *client = open_client(irc);

	write_lines(client, line);
	client_unref(client);
}

void
axis_test_irc_drop(AxisTestIrc *irc)
{
	Client *client = open_client(irc);

	(void)g_socket_shutdown(client->socket, TRUE, TRUE, NULL);
	client_unref(client);
}

gchar *
axis_test_irc_lines(AxisTestIrc *irc)
{
	GString *out = g_string_new(NULL);
	guint i;

	g_mutex_lock(&irc->lock);
	for (i = 0; i < irc->lines->len; i++)
		g_string_append_printf(out, "%s\n", ((const Line *)g_ptr_array_index(irc->lines, i))->text);
	g_mutex_unlock(&irc->lock);
	return g_string_free(out, FALSE);
}

/* How many lines have @part, and when the @n-th came.  Called locked. */
static guint
count_lines(
	const AxisTestIrc *irc,
	const gchar       *part,
	guint              n,
	gint64            *at_us
){
	guint found = 0;
	guint i;

	for (i = 0; i < irc->lines->len; i++) {
		const Line *line = g_ptr_array_index(irc->lines, i);

		if (strstr(line->text, part) == NULL)
			continue;
		if (at_us != NULL && found == n)
			*at_us = line->at_us;
		found++;
	}
	return found;
}

guint
axis_test_irc_count(
	AxisTestIrc *irc,
	const gchar *part
){
	guint n;

	g_mutex_lock(&irc->lock);
	n = count_lines(irc, part, 0, NULL);
	g_mutex_unlock(&irc->lock);
	return n;
}

gboolean
axis_test_irc_wait(
	AxisTestIrc *irc,
	guint        n,
	const gchar *part,
	guint        ms
){
	gint64 until = g_get_monotonic_time() + (gint64)ms * 1000;
	gboolean there;

	g_mutex_lock(&irc->lock);
	while (!(there = count_lines(irc, part, 0, NULL) >= n) && g_cond_wait_until(&irc->changed, &irc->lock, until))
		;
	g_mutex_unlock(&irc->lock);
	return there;
}

gint64
axis_test_irc_when(
	AxisTestIrc *irc,
	guint        n,
	const gchar *part
){
	gint64 at_us = -1;

	g_mutex_lock(&irc->lock);
	(void)count_lines(irc, part, n, &at_us);
	g_mutex_unlock(&irc->lock);
	g_assert_cmpint(at_us, >=, 0);
	return at_us;
}

guint
axis_test_irc_connections(AxisTestIrc *irc)
{
	guint n;

	g_mutex_lock(&irc->lock);
	n = irc->n_connections;
	g_mutex_unlock(&irc->lock);
	return n;
}

guint
axis_test_irc_open(AxisTestIrc *irc)
{
	guint n;

	g_mutex_lock(&irc->lock);
	n = irc->n_open;
	g_mutex_unlock(&irc->lock);
	return n;
}

guint
axis_test_irc_file_connections(AxisTestIrc *irc)
{
	guint n;

	g_mutex_lock(&irc->lock);
	n = irc->n_file_connections;
	g_mutex_unlock(&irc->lock);
	return n;
}

gsize
axis_test_irc_file_received(AxisTestIrc *irc)
{
	gsize n;

	g_mutex_lock(&irc->lock);
	n = irc->file_received;
	g_mutex_unlock(&irc->lock);
	return n;
}

void
axis_test_irc_reset(AxisTestIrc *irc)
{
	g_mutex_lock(&irc->lock);
	g_ptr_array_set_size(irc->lines, 0);
	irc->n_connections = 0;
	irc->n_file_connections = 0;
	irc->file_received = 0;
	g_mutex_unlock(&irc->lock);
}

GBytes *
axis_test_irc_list(const gchar *lines)
{
	g_autoptr(AxisBookZipWriter) writer = axis_book_zip_writer_new_memory();
	g_autofree gchar *text = g_strdup_printf("Search results from the made-up channel #shelf\r\n\r\n%s\r\n", lines);

	/* (The writer's first entry is always this one: a list may have others.) */
	g_assert_true(axis_book_zip_writer_add(writer, "mimetype", (const guint8 *)"text/plain", 10, FALSE));
	g_assert_true(axis_book_zip_writer_add(writer, "SearchBot_results_for_it.txt", (const guint8 *)text, strlen(text), TRUE));
	g_assert_true(axis_book_zip_writer_finish(writer));
	return g_byte_array_free_to_bytes(axis_book_zip_writer_steal(writer));
}
