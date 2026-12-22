/*
 * axis-test-irc.h - test support: an IRC network of one server on loopback,
 * with one channel, a search bot and bots that have files
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * It speaks TLS with a certificate of the tests' own authority, or with
 * another one.  It welcomes a client once it has answered a PING, lets it into
 * any channel, and keeps every line that it was sent, with its time, so that a
 * test can say what was not sent.  What it does beyond that a test tells it:
 * what it answers to a line, and which file a bot offers for one.  A file is
 * given at a port of its own; what the client writes there is counted.
 *
 * Every name is made up, and nothing here reaches a network.
 */

#ifndef AXIS_TEST_IRC_H
#define AXIS_TEST_IRC_H

#include <gio/gio.h>
#include <glib.h>

G_BEGIN_DECLS

#define AXIS_TEST_IRC_CERTIFICATE "tests/fixtures/compat/tls/cert.pem"
#define AXIS_TEST_IRC_KEY         "tests/fixtures/compat/tls/key.pem"
/* A certificate that no authority vouches for, and another one. */
#define AXIS_TEST_IRC_OWN_CERTIFICATE "tests/fixtures/irc/tls/other.pem"
#define AXIS_TEST_IRC_OWN_KEY         "tests/fixtures/irc/tls/other-key.pem"
#define AXIS_TEST_IRC_NEXT_CERTIFICATE "tests/fixtures/irc/tls/subject-accents.pem"
#define AXIS_TEST_IRC_NEXT_KEY         "tests/fixtures/irc/tls/subject-accents-key.pem"

#define AXIS_TEST_IRC_SERVER "irc.example.org"

typedef struct _AxisTestIrc AxisTestIrc;

/* A server that listens on 127.0.0.1. */
AxisTestIrc *
axis_test_irc_new(void);

void
axis_test_irc_free(AxisTestIrc *irc);

/* "127.0.0.1:PORT" */
const gchar *
axis_test_irc_network(AxisTestIrc *irc);

/* The next connection meets this certificate. */
void
axis_test_irc_present(
	AxisTestIrc *irc,
	const gchar *certificate,
	const gchar *key
);

/* Whether it takes connections at all: not listening, it refuses them. */
void
axis_test_irc_up(
	AxisTestIrc *irc,
	gboolean     up
);

/**
 * axis_test_irc_on:
 * @match: a part of a line of the client's
 * @reply: (nullable): lines to send when one has it, a line feed between, "%n"
 *   for the client's nickname; %NULL for nothing any more, "" to say nothing
 *   in place of what the server says by itself
 *
 * A reply takes the place of what the server says by itself: to "NICK " its
 * welcome, to "JOIN " the topic and the names, to "NAMES " the names.  The last
 * one told for a line holds.
 */
void
axis_test_irc_on(
	AxisTestIrc *irc,
	const gchar *match,
	const gchar *reply
);

/* The same, for the first @times lines that have it. */
void
axis_test_irc_on_first(
	AxisTestIrc *irc,
	guint        times,
	const gchar *match,
	const gchar *reply
);

/* The names of the channel, as a NAMES reply gives them; and its topic (%NULL:
 * none). */
void
axis_test_irc_names(
	AxisTestIrc *irc,
	const gchar *names
);

void
axis_test_irc_topic(
	AxisTestIrc *irc,
	const gchar *topic
);

/**
 * AxisTestIrcOffer:
 * @nick: who offers it
 * @name: the name of the file, as it is offered
 * @file: what is given
 * @size: what is stated, 0 for what it is, -1 for none
 * @address: (nullable): what is stated, as it is written; %NULL for loopback's
 * @port: what is stated, 0 for where it is, -1 for port 0 (passive)
 * @stop_after: how much is given before the connection is closed, 0 for all
 * @stall: it is not closed then: nothing comes any more
 * @more: how many bytes more than @file are given
 */
typedef struct
{
	const gchar *nick;
	const gchar *name;
	GBytes      *file;
	gint64       size;
	const gchar *address;
	gint         port;
	gsize        stop_after;
	gboolean     stall;
	gsize        more;
} AxisTestIrcOffer;

/* When a line of the client's has @match, @offer is made (copied): @times of
 * them, 0 for every one.  Offers for one line are made in the order in which
 * they were told, each until its times are over. */
void
axis_test_irc_offers(
	AxisTestIrc            *irc,
	const gchar            *match,
	guint                   times,
	const AxisTestIrcOffer *offer
);

/* Offers now, unasked. */
void
axis_test_irc_offer_now(
	AxisTestIrc            *irc,
	const AxisTestIrcOffer *offer
);

/* Forgets every answer and every offer that was told. */
void
axis_test_irc_forget(AxisTestIrc *irc);

/* Says a line now, "%n" for the client's nickname. */
void
axis_test_irc_say(
	AxisTestIrc *irc,
	const gchar *line
);

/* Closes the connection without a word. */
void
axis_test_irc_drop(AxisTestIrc *irc);

/* What it was sent: every line since the last axis_test_irc_reset(), a line
 * feed after each. */
gchar *
axis_test_irc_lines(AxisTestIrc *irc);

/* How many lines have @part. */
guint
axis_test_irc_count(
	AxisTestIrc *irc,
	const gchar *part
);

/* Waits until @n lines have @part: %FALSE after @ms. */
gboolean
axis_test_irc_wait(
	AxisTestIrc *irc,
	guint        n,
	const gchar *part,
	guint        ms
);

/* When the @n-th line (from 0) that has @part came, in microseconds of the
 * monotonic clock. */
gint64
axis_test_irc_when(
	AxisTestIrc *irc,
	guint        n,
	const gchar *part
);

/* How many connections were made to it, and how many are open. */
guint
axis_test_irc_connections(AxisTestIrc *irc);

guint
axis_test_irc_open(AxisTestIrc *irc);

/* How many connections were made for files, and how much was written on
 * them. */
guint
axis_test_irc_file_connections(AxisTestIrc *irc);

gsize
axis_test_irc_file_received(AxisTestIrc *irc);

/* Forgets what it was sent and what it counted. */
void
axis_test_irc_reset(AxisTestIrc *irc);

/* A search bot's list of @lines, as it sends one: a ZIP with a text file. */
GBytes *
axis_test_irc_list(const gchar *lines);

G_END_DECLS

#endif /* AXIS_TEST_IRC_H */
