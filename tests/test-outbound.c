/*
 * test-outbound.c - outbound.bind: the value, the interface's state, the
 * decision for each connection, and, in a private network namespace, what
 * actually leaves by which interface
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The first part needs nothing: the parser, the resolver and the decision
 * are given made-up interfaces, and the sources are read to check that every
 * outbound connection is made in one place and says what it is for.
 *
 * The second part runs each case in a child process in its own user and
 * network namespace (unshare(CLONE_NEWUSER | CLONE_NEWNET)), where two tun
 * devices stand in for the networks: tun1 is the "LAN" and carries the
 * default route, tun0 is the "VPN".  The test holds both devices' file
 * descriptors, so every packet the kernel sends out of either is read here:
 * "nothing was sent" means no TCP packet left by any interface, and "left
 * from that interface's address" means the SYN came out of tun0 with tun0's
 * address as its source.  The interfaces are made while the child still has
 * its namespace's capabilities; then it drops every capability (capset) and
 * runs the daemon's own HTTP client, as an unprivileged daemon with all
 * capabilities dropped would.  Where unprivileged user and network
 * namespaces or /dev/net/tun are not available (inside an image build, for
 * one), or the kernel is older than 5.7 (when binding to a device needed
 * CAP_NET_RAW), those cases skip, saying why.
 *
 * The addresses are made up, inside a namespace with no way out: 1.2.3.4
 * and 2606:4700:4700::1111 are "public" only in the sense that
 * axis_http_address_is_public() says so.
 *
 * The connection that the HTTP client does not make
 * (core/axis-outbound-connect.h, "/outbound/connect/...") is tried both
 * ways: in the namespaces for what leaves by which interface, and with a
 * stand-in server on loopback for TLS, the addresses of a name, a proxy that
 * must not be used, a stop and the deadline.  No name is looked up through
 * the system's resolver (axis-test-resolver.h).
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib.h>
#include <linux/capability.h>
#include <linux/if_tun.h>
#include <net/if.h>
#include <net/route.h>
#include <netinet/in.h>
#include <poll.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

#include "axis-test-db.h"
#include "axis-test-resolver.h"
#include "core/axis-http.h"
#include "core/axis-outbound.h"
#include "core/axis-outbound-connect.h"
#include "core/axis-outbound-parse.h"
#include "irc/axis-irc-line.h"
#include "mail/axis-mail-smtp.h"
#include "modules/books/axis-books-irc.h"

#define PUBLIC_V4   "1.2.3.4"
#define PUBLIC_V6   "2606:4700:4700::1111"
#define LOCAL_V4    "192.168.77.50"
#define LAN_V4      "192.168.77.2"
#define LAN_V6      "fd00:77::2"
#define VPN_V4      "10.8.0.2"
#define VPN_V6      "fd00:8::2"

/* ── The value ──────────────────────────────────────────────────── */

static void
assert_parses(
	const gchar     *value,
	AxisOutboundKind kind,
	const gchar     *text
){
	AxisOutboundTarget target;
	g_autofree gchar *problem = NULL;

	if (!axis_outbound_target_parse(value, &target, &problem))
		g_error("'%s' was refused: %s", value, problem);
	g_assert_null(problem);
	g_assert_cmpint(target.kind, ==, kind);
	g_assert_cmpstr(target.text, ==, text);
}

static void
assert_refused(
	const gchar *value,
	const gchar *part
){
	AxisOutboundTarget target;
	g_autofree gchar *problem = NULL;

	if (axis_outbound_target_parse(value, &target, &problem))
		g_error("'%s' was accepted as '%s'", value, target.text);
	g_assert_nonnull(problem);
	g_assert_cmpint(target.kind, ==, AXIS_OUTBOUND_OFF);
	if (strstr(problem, part) == NULL)
		g_error("the problem with '%s' is \"%s\", which does not say \"%s\"", value, problem, part);
}

/* Spec: The value names an interface or an address */
static void
test_parse_forms(void)
{
	AxisOutboundTarget target;
	AxisOutboundScope scope = AXIS_OUTBOUND_SCOPE_ALL;
	g_autofree gchar *problem = NULL;
	gchar *long_value;

	/* Off. */
	g_assert_true(axis_outbound_target_parse(NULL, &target, &problem));
	g_assert_cmpint(target.kind, ==, AXIS_OUTBOUND_OFF);
	g_assert_cmpstr(target.text, ==, "");
	assert_parses("", AXIS_OUTBOUND_OFF, "");
	assert_parses("  \t ", AXIS_OUTBOUND_OFF, "");

	/* Interfaces. */
	assert_parses("tun0", AXIS_OUTBOUND_INTERFACE, "tun0");
	assert_parses(" wg0 ", AXIS_OUTBOUND_INTERFACE, "wg0");
	assert_parses("eth0.100", AXIS_OUTBOUND_INTERFACE, "eth0.100");
	assert_parses("br-1a2b3c4d5e6f", AXIS_OUTBOUND_INTERFACE, "br-1a2b3c4d5e6f");
	assert_parses("vpn_pia-2", AXIS_OUTBOUND_INTERFACE, "vpn_pia-2");
	assert_parses("123abc", AXIS_OUTBOUND_INTERFACE, "123abc");

	/* Addresses, in canonical form. */
	assert_parses(VPN_V4, AXIS_OUTBOUND_ADDRESS, VPN_V4);
	assert_parses("100.64.0.7", AXIS_OUTBOUND_ADDRESS, "100.64.0.7");
	assert_parses("FD00:0000:0::2", AXIS_OUTBOUND_ADDRESS, "fd00::2");
	assert_parses("2a01:4f8::1", AXIS_OUTBOUND_ADDRESS, "2a01:4f8::1");
	g_assert_true(axis_outbound_target_parse(VPN_V4, &target, NULL));
	g_assert_cmpint(target.family, ==, AF_INET);
	g_assert_cmpuint(target.address[0], ==, 10);
	g_assert_cmpuint(target.address[3], ==, 2);
	g_assert_true(axis_outbound_target_parse("fd00::2", &target, NULL));
	g_assert_cmpint(target.family, ==, AF_INET6);
	g_assert_cmpuint(target.address[0], ==, 0xfd);
	g_assert_cmpuint(target.address[15], ==, 2);

	/* Refused, each saying why. */
	assert_refused("tun 0", "is not an interface name");
	assert_refused("tun0/1", "is not an interface name");
	assert_refused("averyveryverylong0", "is not an interface name");
	/* Digits and dots alone are an IPv4 address, or a mistake. */
	assert_refused(".", "is not an IPv4 address");
	assert_refused("..", "is not an IPv4 address");
	assert_refused("tun\x01", "the value is not an interface name");
	assert_refused("t\xc3\xbcn0", "is not an interface name");
	assert_refused("10.8.0", "is not an IPv4 address");
	assert_refused("10.8.0.256", "is not an IPv4 address");
	assert_refused("010.8.0.2", "is not an IPv4 address");
	assert_refused("1.2.3.4.5", "is not an IPv4 address");
	assert_refused("eth0:1", "is not an IPv6 address");
	assert_refused("fd00::2::3", "is not an IPv6 address");
	assert_refused("fe80::1%tun0", "has a zone");
	assert_refused("fe80::1", "link-local");
	assert_refused("::ffff:10.8.0.2", "written as IPv6");
	assert_refused("::10.8.0.2", "written as IPv6");
	assert_refused("0.0.0.0", "not an address a connection can come from");
	assert_refused("0.1.2.3", "not an address a connection can come from");
	assert_refused("::", "not an address a connection can come from");
	assert_refused("127.0.0.1", "loopback");
	assert_refused("::1", "loopback");
	assert_refused("224.0.0.1", "multicast");
	assert_refused("ff02::1", "multicast");
	assert_refused("255.255.255.255", "broadcast");
	long_value = g_strnfill(AXIS_OUTBOUND_MAX_VALUE_BYTES + 1, 'a');
	assert_refused(long_value, "longer than");
	g_free(long_value);

	/* The scope. */
	g_assert_true(axis_outbound_scope_parse(NULL, &scope));
	g_assert_cmpint(scope, ==, AXIS_OUTBOUND_SCOPE_INTERNET);
	g_assert_true(axis_outbound_scope_parse("all", &scope));
	g_assert_cmpint(scope, ==, AXIS_OUTBOUND_SCOPE_ALL);
	g_assert_true(axis_outbound_scope_parse("internet", &scope));
	g_assert_cmpint(scope, ==, AXIS_OUTBOUND_SCOPE_INTERNET);
	g_assert_false(axis_outbound_scope_parse("All", &scope));
	g_assert_false(axis_outbound_scope_parse("everything", &scope));
	g_assert_false(axis_outbound_scope_parse(" all", &scope));
	g_assert_cmpint(scope, ==, AXIS_OUTBOUND_SCOPE_INTERNET);
	g_assert_cmpstr(axis_outbound_scope_to_string(AXIS_OUTBOUND_SCOPE_ALL), ==, "all");
	g_assert_cmpstr(axis_outbound_scope_to_string(AXIS_OUTBOUND_SCOPE_INTERNET), ==, "internet");
}

/* ── The interface's state ──────────────────────────────────────── */

static AxisOutboundEntry
entry(
	const gchar *name,
	guint        flags,
	const gchar *address
){
	AxisOutboundEntry made;

	memset(&made, 0, sizeof(made));
	g_strlcpy(made.name, name, sizeof(made.name));
	made.flags = flags;
	if (address == NULL)
		made.family = 0;
	else if (strchr(address, ':') != NULL) {
		made.family = AF_INET6;
		g_assert_cmpint(inet_pton(AF_INET6, address, made.address), ==, 1);
	} else {
		made.family = AF_INET;
		g_assert_cmpint(inet_pton(AF_INET, address, made.address), ==, 1);
	}
	return made;
}

static AxisOutboundTarget
target_of(const gchar *value)
{
	AxisOutboundTarget target;

	g_assert_true(axis_outbound_target_parse(value, &target, NULL));
	return target;
}

#define UP_FLAGS (IFF_UP | IFF_RUNNING | IFF_POINTOPOINT)

/* Spec: The interface's state decides */
static void
test_resolve(void)
{
	AxisOutboundEntry entries[11];
	AxisOutboundTarget target;
	AxisOutboundState state;
	g_autofree gchar *addresses = NULL;
	g_autofree gchar *problem = NULL;
	guint n = 0;

	entries[n++] = entry("lo", IFF_UP | IFF_RUNNING | IFF_LOOPBACK, NULL);
	entries[n++] = entry("lo", IFF_UP | IFF_RUNNING | IFF_LOOPBACK, "127.0.0.1");
	entries[n++] = entry("eth0", IFF_UP | IFF_RUNNING, NULL);
	entries[n++] = entry("eth0", IFF_UP | IFF_RUNNING, "192.168.1.20");
	entries[n++] = entry("tun0", UP_FLAGS, NULL);
	entries[n++] = entry("tun0", UP_FLAGS, "fe80::1234");
	entries[n++] = entry("tun0", UP_FLAGS, VPN_V4);
	entries[n++] = entry("tun0", UP_FLAGS, VPN_V6);
	entries[n++] = entry("wg0", IFF_UP, NULL);		/* up, not running: no carrier */
	entries[n++] = entry("wg0", IFF_UP, "10.9.0.2");
	entries[n++] = entry("tun9", UP_FLAGS, "fe80::9");	/* a link-local address only */

	/* By name: up, with its IPv4 address and its IPv6 address that is not
	 * link-local. */
	target = target_of("tun0");
	axis_outbound_resolve(&target, entries, n, &state);
	g_assert_cmpint(state.condition, ==, AXIS_OUTBOUND_STATE_UP);
	g_assert_cmpstr(state.device, ==, "tun0");
	g_assert_true(state.has_ipv4);
	g_assert_true(state.has_ipv6);
	addresses = axis_outbound_describe_addresses(&state);
	g_assert_cmpstr(addresses, ==, VPN_V4 ", " VPN_V6);
	g_assert_null(axis_outbound_describe_problem(&target, &state));

	/* Missing, down (no carrier counts), no address. */
	target = target_of("tun5");
	axis_outbound_resolve(&target, entries, n, &state);
	g_assert_cmpint(state.condition, ==, AXIS_OUTBOUND_STATE_MISSING);
	problem = axis_outbound_describe_problem(&target, &state);
	g_assert_cmpstr(problem, ==, "the outbound interface tun5 does not exist");
	g_clear_pointer(&problem, g_free);
	target = target_of("wg0");
	axis_outbound_resolve(&target, entries, n, &state);
	g_assert_cmpint(state.condition, ==, AXIS_OUTBOUND_STATE_DOWN);
	problem = axis_outbound_describe_problem(&target, &state);
	g_assert_cmpstr(problem, ==, "the outbound interface wg0 is down");
	g_clear_pointer(&problem, g_free);
	target = target_of("tun9");
	axis_outbound_resolve(&target, entries, n, &state);
	g_assert_cmpint(state.condition, ==, AXIS_OUTBOUND_STATE_NO_ADDRESS);
	problem = axis_outbound_describe_problem(&target, &state);
	g_assert_cmpstr(problem, ==, "the outbound interface tun9 has no address");
	g_clear_pointer(&problem, g_free);

	/* By address: the interface that holds it, and that family only. */
	target = target_of(VPN_V4);
	axis_outbound_resolve(&target, entries, n, &state);
	g_assert_cmpint(state.condition, ==, AXIS_OUTBOUND_STATE_UP);
	g_assert_cmpstr(state.device, ==, "tun0");
	g_assert_true(state.has_ipv4);
	g_assert_false(state.has_ipv6);
	target = target_of(VPN_V6);
	axis_outbound_resolve(&target, entries, n, &state);
	g_assert_cmpint(state.condition, ==, AXIS_OUTBOUND_STATE_UP);
	g_assert_false(state.has_ipv4);
	g_assert_true(state.has_ipv6);
	target = target_of("10.9.0.2");
	axis_outbound_resolve(&target, entries, n, &state);
	g_assert_cmpint(state.condition, ==, AXIS_OUTBOUND_STATE_DOWN);
	problem = axis_outbound_describe_problem(&target, &state);
	g_assert_cmpstr(problem, ==, "the outbound address 10.9.0.2 is on wg0, which is down");
	g_clear_pointer(&problem, g_free);
	target = target_of("10.8.0.3");
	axis_outbound_resolve(&target, entries, n, &state);
	g_assert_cmpint(state.condition, ==, AXIS_OUTBOUND_STATE_MISSING);
	problem = axis_outbound_describe_problem(&target, &state);
	g_assert_cmpstr(problem, ==, "no interface has the outbound address 10.8.0.3");
	g_clear_pointer(&problem, g_free);

	/* Nothing to read finds nothing: refused, not passed. */
	target = target_of("tun0");
	axis_outbound_resolve(&target, NULL, 0, &state);
	g_assert_cmpint(state.condition, ==, AXIS_OUTBOUND_STATE_MISSING);

	/* Off. */
	target = target_of("");
	axis_outbound_resolve(&target, entries, n, &state);
	g_assert_cmpint(state.condition, ==, AXIS_OUTBOUND_STATE_OFF);
	g_clear_pointer(&addresses, g_free);
	addresses = axis_outbound_describe_addresses(&state);
	g_assert_cmpstr(addresses, ==, "none");
}

/* The system's own list has the loopback device, with its address. */
static void
test_read_entries(void)
{
	GArray *entries = axis_outbound_read_entries();
	gboolean has_link = FALSE;
	gboolean address = FALSE;
	guint i;

	for (i = 0; i < entries->len; i++) {
		const AxisOutboundEntry *one = &g_array_index(entries, AxisOutboundEntry, i);

		g_assert_null(strchr(one->name, ':'));
		if (strcmp(one->name, "lo") != 0)
			continue;
		if (one->family == 0)
			has_link = TRUE;
		if (one->family == AF_INET && one->address[0] == 127)
			address = TRUE;
	}
	g_array_unref(entries);
	if (!has_link && !address) {
		g_test_skip("this system has no loopback device to look at");
		return;
	}
	g_assert_true(address);
}

/* ── The decision ───────────────────────────────────────────────── */

/* Spec: Which traffic is bound */
static void
test_applies(void)
{
	AxisOutboundTarget off = target_of("");
	AxisOutboundTarget on = target_of("tun0");
	static const AxisOutboundTraffic internet[] = {
		AXIS_OUTBOUND_TRAFFIC_UNNAMED, AXIS_OUTBOUND_TRAFFIC_INDEXER, AXIS_OUTBOUND_TRAFFIC_METADATA,
		AXIS_OUTBOUND_TRAFFIC_DEFINITIONS, AXIS_OUTBOUND_TRAFFIC_PLUGIN, AXIS_OUTBOUND_TRAFFIC_BOOK_SOURCE,
		AXIS_OUTBOUND_TRAFFIC_MAIL
	};
	static const AxisOutboundTraffic local[] = {
		AXIS_OUTBOUND_TRAFFIC_DOWNLOAD_CLIENT, AXIS_OUTBOUND_TRAFFIC_MEDIA_SERVER, AXIS_OUTBOUND_TRAFFIC_ARR
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(internet); i++) {
		g_assert_true(axis_outbound_traffic_is_internet(internet[i]));
		/* Internet: public addresses only. */
		g_assert_true(axis_outbound_applies(&on, AXIS_OUTBOUND_SCOPE_INTERNET, internet[i], AXIS_OUTBOUND_TO_PUBLIC));
		g_assert_false(axis_outbound_applies(&on, AXIS_OUTBOUND_SCOPE_INTERNET, internet[i], AXIS_OUTBOUND_TO_LOCAL));
		g_assert_false(axis_outbound_applies(&on, AXIS_OUTBOUND_SCOPE_INTERNET, internet[i],
			AXIS_OUTBOUND_TO_LOOPBACK));
		/* All: everything but loopback. */
		g_assert_true(axis_outbound_applies(&on, AXIS_OUTBOUND_SCOPE_ALL, internet[i], AXIS_OUTBOUND_TO_PUBLIC));
		g_assert_true(axis_outbound_applies(&on, AXIS_OUTBOUND_SCOPE_ALL, internet[i], AXIS_OUTBOUND_TO_LOCAL));
		g_assert_false(axis_outbound_applies(&on, AXIS_OUTBOUND_SCOPE_ALL, internet[i], AXIS_OUTBOUND_TO_LOOPBACK));
		/* Off: nothing. */
		g_assert_false(axis_outbound_applies(&off, AXIS_OUTBOUND_SCOPE_ALL, internet[i], AXIS_OUTBOUND_TO_PUBLIC));
		g_assert_false(axis_outbound_applies(NULL, AXIS_OUTBOUND_SCOPE_ALL, internet[i], AXIS_OUTBOUND_TO_PUBLIC));
	}
	for (i = 0; i < G_N_ELEMENTS(local); i++) {
		g_assert_false(axis_outbound_traffic_is_internet(local[i]));
		g_assert_false(axis_outbound_applies(&on, AXIS_OUTBOUND_SCOPE_INTERNET, local[i], AXIS_OUTBOUND_TO_PUBLIC));
		g_assert_false(axis_outbound_applies(&on, AXIS_OUTBOUND_SCOPE_INTERNET, local[i], AXIS_OUTBOUND_TO_LOCAL));
		g_assert_true(axis_outbound_applies(&on, AXIS_OUTBOUND_SCOPE_ALL, local[i], AXIS_OUTBOUND_TO_PUBLIC));
		g_assert_true(axis_outbound_applies(&on, AXIS_OUTBOUND_SCOPE_ALL, local[i], AXIS_OUTBOUND_TO_LOCAL));
		g_assert_false(axis_outbound_applies(&on, AXIS_OUTBOUND_SCOPE_ALL, local[i], AXIS_OUTBOUND_TO_LOOPBACK));
	}
}

static AxisOutboundVerdict
decide(
	const AxisOutboundTarget *target,
	AxisOutboundTraffic       traffic,
	AxisOutboundDestination   destination,
	gint                      family,
	const AxisOutboundState  *state,
	gchar                   **message
){
	return axis_outbound_decide(target, AXIS_OUTBOUND_SCOPE_INTERNET, traffic, destination, family, state, message);
}

/* Spec: Fail closed when the interface is not there */
static void
test_decide(void)
{
	AxisOutboundEntry entries[6];
	AxisOutboundTarget target;
	AxisOutboundState state;
	gchar *message = NULL;
	guint n = 0;

	entries[n++] = entry("tun0", UP_FLAGS, VPN_V4);
	entries[n++] = entry("wg0", IFF_RUNNING, "10.9.0.2");	/* down */
	entries[n++] = entry("wg1", UP_FLAGS, NULL);		/* no address */
	entries[n++] = entry("tun6", UP_FLAGS, VPN_V6);

	/* Up, the right family: bound. */
	target = target_of("tun0");
	axis_outbound_resolve(&target, entries, n, &state);
	g_assert_cmpint(decide(&target, AXIS_OUTBOUND_TRAFFIC_INDEXER, AXIS_OUTBOUND_TO_PUBLIC, AF_INET, &state, &message),
		==, AXIS_OUTBOUND_BIND);
	g_assert_null(message);
	/* Up, no IPv6 address: this connection only. */
	g_assert_cmpint(decide(&target, AXIS_OUTBOUND_TRAFFIC_INDEXER, AXIS_OUTBOUND_TO_PUBLIC, AF_INET6, &state,
		&message), ==, AXIS_OUTBOUND_REFUSE_FAMILY);
	g_assert_cmpstr(message, ==, "the outbound interface tun0 has no IPv6 address");
	g_clear_pointer(&message, g_free);
	/* Not covered: passed, whatever the state. */
	g_assert_cmpint(decide(&target, AXIS_OUTBOUND_TRAFFIC_INDEXER, AXIS_OUTBOUND_TO_LOCAL, AF_INET, &state, &message),
		==, AXIS_OUTBOUND_PASS);
	g_assert_cmpint(decide(&target, AXIS_OUTBOUND_TRAFFIC_DOWNLOAD_CLIENT, AXIS_OUTBOUND_TO_PUBLIC, AF_INET, &state,
		&message), ==, AXIS_OUTBOUND_PASS);
	g_assert_null(message);

	/* Missing, down, no address: refused, saying why. */
	target = target_of("tun1");
	axis_outbound_resolve(&target, entries, n, &state);
	g_assert_cmpint(decide(&target, AXIS_OUTBOUND_TRAFFIC_METADATA, AXIS_OUTBOUND_TO_PUBLIC, AF_INET, &state,
		&message), ==, AXIS_OUTBOUND_REFUSE);
	g_assert_cmpstr(message, ==, "the outbound interface tun1 does not exist");
	g_clear_pointer(&message, g_free);
	target = target_of("wg0");
	axis_outbound_resolve(&target, entries, n, &state);
	g_assert_cmpint(decide(&target, AXIS_OUTBOUND_TRAFFIC_UNNAMED, AXIS_OUTBOUND_TO_PUBLIC, AF_INET, &state, &message),
		==, AXIS_OUTBOUND_REFUSE);
	g_assert_cmpstr(message, ==, "the outbound interface wg0 is down");
	g_clear_pointer(&message, g_free);
	target = target_of("wg1");
	axis_outbound_resolve(&target, entries, n, &state);
	g_assert_cmpint(decide(&target, AXIS_OUTBOUND_TRAFFIC_INDEXER, AXIS_OUTBOUND_TO_PUBLIC, AF_INET6, &state,
		&message), ==, AXIS_OUTBOUND_REFUSE);
	g_assert_cmpstr(message, ==, "the outbound interface wg1 has no address");
	g_clear_pointer(&message, g_free);
	/* Down, but the traffic is not covered: still passed. */
	target = target_of("wg0");
	axis_outbound_resolve(&target, entries, n, &state);
	g_assert_cmpint(decide(&target, AXIS_OUTBOUND_TRAFFIC_MEDIA_SERVER, AXIS_OUTBOUND_TO_LOCAL, AF_INET, &state,
		&message), ==, AXIS_OUTBOUND_PASS);
	/* With scope all, a local download client is refused while it is down. */
	g_assert_cmpint(axis_outbound_decide(&target, AXIS_OUTBOUND_SCOPE_ALL, AXIS_OUTBOUND_TRAFFIC_DOWNLOAD_CLIENT,
		AXIS_OUTBOUND_TO_LOCAL, AF_INET, &state, &message), ==, AXIS_OUTBOUND_REFUSE);
	g_assert_cmpstr(message, ==, "the outbound interface wg0 is down");
	g_clear_pointer(&message, g_free);
	/* No state at all: refused. */
	g_assert_cmpint(decide(&target, AXIS_OUTBOUND_TRAFFIC_INDEXER, AXIS_OUTBOUND_TO_PUBLIC, AF_INET, NULL, &message),
		==, AXIS_OUTBOUND_REFUSE);
	g_assert_nonnull(message);
	g_clear_pointer(&message, g_free);

	/* By address: the other family is never used. */
	target = target_of(VPN_V6);
	axis_outbound_resolve(&target, entries, n, &state);
	g_assert_cmpint(state.condition, ==, AXIS_OUTBOUND_STATE_UP);
	g_assert_cmpstr(state.device, ==, "tun6");
	g_assert_cmpint(decide(&target, AXIS_OUTBOUND_TRAFFIC_INDEXER, AXIS_OUTBOUND_TO_PUBLIC, AF_INET6, &state,
		&message), ==, AXIS_OUTBOUND_BIND);
	g_assert_cmpint(decide(&target, AXIS_OUTBOUND_TRAFFIC_INDEXER, AXIS_OUTBOUND_TO_PUBLIC, AF_INET, &state,
		&message), ==, AXIS_OUTBOUND_REFUSE_FAMILY);
	g_assert_cmpstr(message, ==, "the outbound address " VPN_V6 " is IPv6, and this connection is IPv4");
	g_clear_pointer(&message, g_free);
}

static void
test_state_equal(void)
{
	AxisOutboundEntry entries[2];
	AxisOutboundTarget target = target_of("tun0");
	AxisOutboundState a;
	AxisOutboundState b;

	entries[0] = entry("tun0", UP_FLAGS, VPN_V4);
	axis_outbound_resolve(&target, entries, 1, &a);
	axis_outbound_resolve(&target, entries, 1, &b);
	g_assert_true(axis_outbound_state_equal(&a, &b));
	/* A reconnect that changes the address is a change. */
	entries[0] = entry("tun0", UP_FLAGS, "10.8.0.3");
	axis_outbound_resolve(&target, entries, 1, &b);
	g_assert_false(axis_outbound_state_equal(&a, &b));
	entries[0] = entry("tun0", IFF_RUNNING, VPN_V4);
	axis_outbound_resolve(&target, entries, 1, &b);
	g_assert_false(axis_outbound_state_equal(&a, &b));
}

/* Spec: Changes are logged once */
static void
test_configure_and_log(void)
{
	AxisOutboundTarget target;
	AxisOutboundState state;
	AxisOutboundScope scope;

	axis_test_log_init();
	axis_test_log_reset();
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "outbound connections: *");

	/* Off until configured, and nothing may apply. */
	axis_outbound_configure(NULL, AXIS_OUTBOUND_SCOPE_INTERNET);
	axis_outbound_read(&state);
	g_assert_cmpint(state.condition, ==, AXIS_OUTBOUND_STATE_OFF);
	g_assert_false(axis_outbound_may_apply(AXIS_OUTBOUND_TRAFFIC_INDEXER));

	/* A name that is not here: logged once, at start; not again on every
	 * read. */
	target = target_of("axis-absent0");
	axis_outbound_configure(&target, AXIS_OUTBOUND_SCOPE_INTERNET);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING,
		"outbound connections: the outbound interface axis-absent0 does not exist; connections to indexers and "
		"metadata providers at public addresses are refused until it is up, and nothing is sent another way"), ==, 1);
	axis_outbound_read(&state);
	axis_outbound_read(&state);
	g_assert_cmpint(state.condition, ==, AXIS_OUTBOUND_STATE_MISSING);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "*axis-absent0*"), ==, 1);
	g_assert_true(axis_outbound_may_apply(AXIS_OUTBOUND_TRAFFIC_INDEXER));
	g_assert_true(axis_outbound_may_apply(AXIS_OUTBOUND_TRAFFIC_UNNAMED));
	g_assert_false(axis_outbound_may_apply(AXIS_OUTBOUND_TRAFFIC_DOWNLOAD_CLIENT));
	axis_outbound_get_config(&target, &scope);
	g_assert_cmpstr(target.text, ==, "axis-absent0");
	g_assert_cmpint(scope, ==, AXIS_OUTBOUND_SCOPE_INTERNET);

	/* The loopback device is up: logged as a message. */
	target = target_of("lo");
	axis_outbound_configure(&target, AXIS_OUTBOUND_SCOPE_ALL);
	axis_outbound_read(&state);
	if (state.condition == AXIS_OUTBOUND_STATE_UP)
		g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "outbound connections: lo is up with 127.0.0.1*"),
			==, 1);
	g_assert_true(axis_outbound_may_apply(AXIS_OUTBOUND_TRAFFIC_DOWNLOAD_CLIENT));

	axis_outbound_configure(NULL, AXIS_OUTBOUND_SCOPE_INTERNET);
	g_assert_false(axis_outbound_may_apply(AXIS_OUTBOUND_TRAFFIC_DOWNLOAD_CLIENT));
	axis_test_log_reset();
}

/* Spec: A connection that must be bound is refused at once.  Without the
 * namespace: the interface does not exist here, and the request fails
 * before anything is sent (the address is the discard port of a documentation
 * range; with scope all even a local one is covered). */
static void
test_request_refused(void)
{
	AxisOutboundTarget target = target_of("axis-absent0");
	AxisHttpOrigin origin;
	AxisHttpConfig config;
	AxisHttpResponse response;
	g_autoptr(GError) error = NULL;
	GBytes *body = NULL;
	gint64 start;

	axis_test_log_init();
	axis_test_log_reset();
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "outbound connections: *");
	axis_outbound_configure(&target, AXIS_OUTBOUND_SCOPE_ALL);

	g_assert_true(axis_http_origin_parse("http://192.0.2.1:9", &origin, NULL));
	memset(&config, 0, sizeof(config));
	config.origin = &origin;
	config.peer = "the indexer";
	config.timeout_ms = 5000;
	config.traffic = AXIS_OUTBOUND_TRAFFIC_INDEXER;
	start = g_get_monotonic_time();
	g_assert_false(axis_http_get_full(&config, "/api", NULL, &body, &response, &error));
	g_assert_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONNECT);
	g_assert_cmpstr(error->message, ==,
		"the outbound interface axis-absent0 does not exist; nothing was sent to the indexer");
	g_assert_false(response.sent);
	/* At once: not after the deadline. */
	g_assert_cmpint(g_get_monotonic_time() - start, <, 2 * G_USEC_PER_SEC);
	axis_http_response_clear(&response);
	g_clear_error(&error);

	/* A session (a download client's) under scope all: the same. */
	config.traffic = AXIS_OUTBOUND_TRAFFIC_DOWNLOAD_CLIENT;
	config.peer = "the download client";
	{
		g_autoptr(AxisHttpSession) session = axis_http_session_new(&config, AXIS_HTTP_PURPOSE_DOWNLOAD_CLIENT);

		g_assert_false(axis_http_session_get(session, "/", NULL, &body, NULL, &error));
		g_assert_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONNECT);
		g_assert_cmpstr(error->message, ==,
			"the outbound interface axis-absent0 does not exist; nothing was sent to the download client");
		g_clear_error(&error);
	}

	/* Loopback is never bound: the refusal there is the server's own. */
	axis_http_origin_clear(&origin);
	g_assert_true(axis_http_origin_parse("http://127.0.0.1:9", &origin, NULL));
	config.origin = &origin;
	g_assert_false(axis_http_get(&config, "/", NULL, &body, &error));
	g_assert_nonnull(error);
	g_assert_null(strstr(error->message, "outbound interface"));
	g_clear_error(&error);

	axis_http_origin_clear(&origin);
	axis_outbound_configure(NULL, AXIS_OUTBOUND_SCOPE_INTERNET);
	axis_test_log_reset();
}

/* ── The sources ────────────────────────────────────────────────── */

static void
collect_sources(
	const gchar *dir,
	GPtrArray   *files
){
	g_autoptr(GDir) handle = g_dir_open(dir, 0, NULL);
	const gchar *name;

	g_assert_nonnull(handle);
	while ((name = g_dir_read_name(handle)) != NULL) {
		g_autofree gchar *path = g_build_filename(dir, name, NULL);

		if (g_file_test(path, G_FILE_TEST_IS_DIR))
			collect_sources(path, files);
		else if (g_str_has_suffix(name, ".c"))
			g_ptr_array_add(files, g_steal_pointer(&path));
	}
}

/* Spec: Every outbound connection is made in one place.  libsoup sessions
 * are made in core/axis-http.c, and for `axisd --healthcheck` (loopback) in
 * axisd/main.c; a connection that is not HTTP in
 * core/axis-outbound-connect.c; nothing else in the daemon calls connect(),
 * and nothing at all makes a GSocketClient, which would ask for a proxy;
 * every place that fills an AxisHttpConfig or an AxisOutboundConnectConfig
 * says what its traffic is; and nothing names the tests' allowances. */
static void
test_sources(void)
{
	g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_free);
	guint configs = 0;
	guint helpers = 0;
	guint i;

	collect_sources("src", files);
	g_assert_cmpuint(files->len, >, 100);
	for (i = 0; i < files->len; i++) {
		const gchar *path = g_ptr_array_index(files, i);
		g_autofree gchar *text = NULL;

		g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
		if (strstr(text, "soup_session_new") != NULL && strcmp(path, "src/core/axis-http.c") != 0 &&
		    strcmp(path, "src/axisd/main.c") != 0)
			g_error("%s makes a libsoup session: outbound connections are made in core/axis-http.c", path);
		if (strstr(text, "g_socket_client_") != NULL || strstr(text, "G_TYPE_SOCKET_CLIENT") != NULL ||
		    strstr(text, "g_socket_connect(") != NULL || strstr(text, "soup_session_websocket") != NULL)
			g_error("%s makes a connection of its own: outbound connections are made in core/axis-http.c", path);
		if (strcmp(path, "src/core/axis-outbound-connect.c") == 0) {
			helpers++;
		} else {
			if (strstr(text, "g_socket_connection_connect") != NULL)
				g_error("%s makes a connection of its own: one that is not HTTP is made in "
					"core/axis-outbound-connect.c", path);
			if (strstr(text, "axis_outbound_connect_set_testing") != NULL)
				g_error("%s names the tests' allowance for a connection; nothing in the daemon may", path);
			if (strstr(text, "AxisOutboundConnectConfig config;") != NULL &&
			    strstr(text, "config.traffic = AXIS_OUTBOUND_TRAFFIC_") == NULL)
				g_error("%s fills an AxisOutboundConnectConfig without saying what its traffic is", path);
		}
		if (strstr(text, "AxisHttpConfig config;") != NULL) {
			configs++;
			if (strstr(text, "config.traffic = AXIS_OUTBOUND_TRAFFIC_") == NULL)
				g_error("%s fills an AxisHttpConfig without saying what its traffic is (config.traffic)", path);
		}
	}
	/* Indexers, metadata, download clients, the media servers' reads,
	 * Jellyfin's rescan, the reading of a Radarr or Sonarr, the fetch of
	 * indexer definitions from Jackett's repository, what plugins send, a
	 * metadata provider's sign-in, and a direct source of books. */
	g_assert_cmpuint(configs, ==, 10);
	g_assert_cmpuint(helpers, ==, 1);
}

/* ── The connection that is not HTTP ────────────────────────────── */

#define CERTIFICATE "tests/fixtures/compat/tls/cert.pem"
#define KEY         "tests/fixtures/compat/tls/key.pem"
/* Another server's: self-signed, of no other name than its subject's, ended. */
#define OTHER_CERTIFICATE "tests/fixtures/irc/tls/other.pem"
#define OTHER_KEY         "tests/fixtures/irc/tls/other-key.pem"
#define OTHER_ENDS_AT     G_GINT64_CONSTANT(1609459200)	/* 2021-01-01 00:00 UTC */

typedef enum
{
	STAND_PLAIN,	/* reads "hello", says "welcome" */
	STAND_TLS,	/* the same, within TLS */
	STAND_SILENT,	/* takes the connection and says nothing */
	STAND_SLOW,	/* reads "hello", waits delay_ms, says "welcome" */
	STAND_WATCH	/* takes the connection, says nothing, and notes when the client closes it */
} StandMode;

/* A server on loopback, in a thread of its own. */
typedef struct
{
	StandMode     mode;
	const gchar  *certificate;
	const gchar  *key;
	GSocket      *socket;
	guint16       port;
	GCancellable *stop;
	GThread      *thread;
	gint          connections;	/* (atomic) */
	guint         delay_ms;	/* STAND_SLOW */
	gint          closed;	/* (atomic) connections that the client closed: STAND_WATCH */
	GString      *got;	/* what was sent to it: read once it is stopped */
} Stand;

static void
stand_serve(
	Stand   *stand,
	GSocket *client
){
	g_autoptr(GSocketConnection) connection = g_socket_connection_factory_create_connection(client);
	g_autoptr(GIOStream) stream = NULL;
	gchar bytes[64];
	gssize n;

	if (stand->mode == STAND_TLS) {
		g_autoptr(GTlsCertificate) certificate = g_tls_certificate_new_from_files(stand->certificate, stand->key,
			NULL);

		g_assert_nonnull(certificate);
		stream = g_tls_server_connection_new(G_IO_STREAM(connection), certificate, NULL);
		g_assert_nonnull(stream);
		if (!g_tls_connection_handshake(G_TLS_CONNECTION(stream), stand->stop, NULL))
			return;
	} else {
		stream = g_object_ref(G_IO_STREAM(connection));
	}
	n = g_input_stream_read(g_io_stream_get_input_stream(stream), bytes, sizeof(bytes), stand->stop, NULL);
	if (n <= 0)
		return;
	g_string_append_len(stand->got, bytes, n);
	if (stand->mode == STAND_SLOW) {
		guint waited;

		for (waited = 0; waited < stand->delay_ms && !g_cancellable_is_cancelled(stand->stop); waited += 50)
			g_usleep(50 * 1000);
	}
	(void)g_output_stream_write_all(g_io_stream_get_output_stream(stream), "welcome", 7, NULL, stand->stop, NULL);
	(void)g_io_stream_close(stream, stand->stop, NULL);
}

static gpointer
stand_run(gpointer data)
{
	Stand *stand = data;
	g_autoptr(GPtrArray) held = g_ptr_array_new_with_free_func(g_object_unref);

	for (;;) {
		GSocket *client = g_socket_accept(stand->socket, stand->stop, NULL);

		if (client == NULL)
			return NULL;
		g_atomic_int_inc(&stand->connections);
		if (stand->mode == STAND_WATCH) {
			gchar bytes[256];

			/* What the client sends first, then its end. */
			while (g_socket_receive(client, bytes, sizeof(bytes), stand->stop, NULL) > 0)
				;
			if (!g_cancellable_is_cancelled(stand->stop))
				g_atomic_int_inc(&stand->closed);
			g_object_unref(client);
			continue;
		}
		if (stand->mode == STAND_SILENT) {
			g_ptr_array_add(held, client);
			continue;
		}
		stand_serve(stand, client);
		g_object_unref(client);
	}
}

static Stand *
stand_new_with(
	StandMode    mode,
	const gchar *address,
	guint16      port,
	const gchar *certificate,
	const gchar *key
){
	Stand *stand = g_new0(Stand, 1);
	g_autoptr(GInetAddress) inet = g_inet_address_new_from_string(address);
	g_autoptr(GSocketAddress) at = g_inet_socket_address_new(inet, port);
	g_autoptr(GSocketAddress) bound = NULL;
	g_autoptr(GError) error = NULL;

	stand->mode = mode;
	stand->certificate = certificate;
	stand->key = key;
	stand->got = g_string_new(NULL);
	stand->stop = g_cancellable_new();
	stand->socket = g_socket_new(G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, &error);
	g_assert_no_error(error);
	g_socket_bind(stand->socket, at, TRUE, &error);
	g_assert_no_error(error);
	g_socket_listen(stand->socket, &error);
	g_assert_no_error(error);
	bound = g_socket_get_local_address(stand->socket, &error);
	g_assert_no_error(error);
	stand->port = g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(bound));
	stand->thread = g_thread_new("stand", stand_run, stand);
	return stand;
}

static Stand *
stand_new(
	StandMode    mode,
	const gchar *address,
	guint16      port
){
	return stand_new_with(mode, address, port, CERTIFICATE, KEY);
}

/* Stops it: how many connections were made to it, and *@got (nullable) what
 * was sent on them. */
static gint
stand_free(
	Stand  *stand,
	gchar **got
){
	gint connections;

	g_cancellable_cancel(stand->stop);
	g_thread_join(stand->thread);
	connections = g_atomic_int_get(&stand->connections);
	if (got != NULL)
		*got = g_strdup(stand->got->str);
	g_string_free(stand->got, TRUE);
	g_object_unref(stand->socket);
	g_object_unref(stand->stop);
	g_free(stand);
	return connections;
}

/* As the IRC source asks: public addresses alone. */
static void
connect_config(
	AxisOutboundConnectConfig *config,
	const gchar               *host,
	guint16                    port
){
	memset(config, 0, sizeof(*config));
	config->host = host;
	config->port = port;
	config->peer = "the shelf";
	config->traffic = AXIS_OUTBOUND_TRAFFIC_BOOK_SOURCE;
	config->public_only = TRUE;
	config->timeout_ms = 10000;
}

static void
on_result(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	GAsyncResult **out = user_data;

	g_assert_null(*out);
	*out = g_object_ref(result);
}

/* The asynchronous form, on the default main context. */
static GIOStream *
connect_full(
	const AxisOutboundConnectConfig  *config,
	GCancellable                     *cancellable,
	AxisOutboundServer              **server,
	GError                          **error
){
	g_autoptr(GAsyncResult) result = NULL;

	axis_outbound_connect_async(config, cancellable, on_result, &result);
	while (result == NULL)
		g_main_context_iteration(NULL, TRUE);
	return axis_outbound_connect_finish(result, server, error);
}

static GIOStream *
connect_async(
	const AxisOutboundConnectConfig  *config,
	GCancellable                     *cancellable,
	GError                          **error
){
	return connect_full(config, cancellable, NULL, error);
}

/* It fails with @code, saying @message. */
static void
assert_no_connection(
	const AxisOutboundConnectConfig *config,
	AxisOutboundConnectError         code,
	const gchar                     *message
){
	g_autoptr(GError) error = NULL;
	g_autoptr(GIOStream) stream = connect_async(config, NULL, &error);

	g_assert_null(stream);
	g_assert_error(error, AXIS_OUTBOUND_CONNECT_ERROR, (gint)code);
	if (!g_pattern_match_simple(message, error->message))
		g_error("the connection failed with \"%s\", not \"%s\"", error->message, message);
}

/* Says "hello" on @stream and reads "welcome". */
static void
assert_talks(GIOStream *stream)
{
	g_autoptr(GError) error = NULL;
	gchar bytes[16] = "";
	gsize n = 0;

	g_assert_true(g_output_stream_write_all(g_io_stream_get_output_stream(stream), "hello", 5, NULL, NULL, &error));
	g_assert_no_error(error);
	g_assert_true(g_input_stream_read_all(g_io_stream_get_input_stream(stream), bytes, 7, &n, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(bytes, ==, "welcome");
}

/* The names of a test, instead of the system's resolver. */
static GResolver *
use_names(void)
{
	GResolver *names = axis_test_resolver_new();

	g_resolver_set_default(names);
	return names;
}

/* What is no host is refused before anything is looked up or connected. */
static void
test_connect_config(void)
{
	static const gchar *const hosts[] = { "", " ", "irc example.org", "127.0.0.1:6697", "irc.example.org:6697",
		"https://irc.example.org", "user@irc.example.org", "[::1]", "fe80::1%lo", "irc.example.org/", "irc.example.org\xc3\xa4",
		"irc.example.org\r\n", "a:b", NULL };
	g_autoptr(GResolver) names = use_names();
	AxisOutboundConnectConfig config;
	g_autofree gchar *long_host = g_strnfill(254, 'a');
	guint i;

	for (i = 0; hosts[i] != NULL; i++) {
		connect_config(&config, hosts[i], 6697);
		assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_CONFIG, "the address of the shelf is not a host and a port");
		g_assert_cmpuint(axis_test_resolver_count(names, hosts[i]), ==, 0);
	}
	connect_config(&config, long_host, 6697);
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_CONFIG, "*not a host and a port");
	connect_config(&config, NULL, 6697);
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_CONFIG, "*not a host and a port");
	connect_config(&config, "irc.example.org", 0);
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_CONFIG, "*not a host and a port");
	/* A name that is one, and has no address. */
	connect_config(&config, "irc.example.org", 6697);
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_NAME, "the address of the shelf could not be looked up (*");
	g_assert_cmpuint(axis_test_resolver_count(names, "irc.example.org"), ==, 1);
}

/* Spec: A connection is refused while the interface is down (here: one that
 * does not exist, so that it is tried without a namespace too): at once,
 * every address of a name with it, and loopback is never bound. */
static void
test_connect_refused(void)
{
	static const gchar *const there[] = { "192.0.2.1", "192.0.2.2", NULL };
	g_autoptr(GResolver) names = use_names();
	AxisOutboundTarget target = target_of("axis-absent0");
	Stand *stand = stand_new(STAND_PLAIN, "127.0.0.1", 0);
	AxisOutboundConnectConfig config;
	g_autoptr(GIOStream) stream = NULL;
	g_autoptr(GError) error = NULL;
	gint64 start = g_get_monotonic_time();

	axis_test_log_init();
	axis_test_log_reset();
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "outbound connections: *");
	axis_outbound_configure(&target, AXIS_OUTBOUND_SCOPE_ALL);
	axis_test_resolver_set(names, "irc.example.org", there);
	connect_config(&config, "192.0.2.1", 6697);
	config.public_only = FALSE;
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_BINDING,
		"the outbound interface axis-absent0 does not exist; nothing was sent to the shelf");
	config.host = "irc.example.org";
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_BINDING,
		"the outbound interface axis-absent0 does not exist; nothing was sent to the shelf");
	g_assert_cmpint(g_get_monotonic_time() - start, <, 2 * G_USEC_PER_SEC);
	/* Those to try first, too. */
	config.first = there;
	config.host = "127.0.0.1";
	config.port = stand->port;
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_BINDING,
		"the outbound interface axis-absent0 does not exist; nothing was sent to the shelf");
	config.first = NULL;
	stream = connect_async(&config, NULL, &error);
	g_assert_no_error(error);
	assert_talks(stream);
	g_assert_cmpint(stand_free(stand, NULL), ==, 1);
	axis_outbound_configure(NULL, AXIS_OUTBOUND_SCOPE_INTERNET);
	axis_test_log_reset();
}

/* Spec: An address that is not public is refused after a name was looked up;
 * and only when that was asked for. */
static void
test_connect_public_only(void)
{
	static const gchar *const local[] = { "127.0.0.1", "10.0.0.7", "192.168.77.50", "100.64.0.7", "::1", "fd00:77::2",
		"::ffff:127.0.0.1", "0.0.0.0", NULL };
	g_autoptr(GResolver) names = use_names();
	Stand *stand = stand_new(STAND_PLAIN, "127.0.0.1", 0);
	AxisOutboundConnectConfig config;
	g_autoptr(GIOStream) stream = NULL;
	g_autoptr(GError) error = NULL;
	guint i;

	axis_test_resolver_set(names, "irc.example.org", local);
	connect_config(&config, "irc.example.org", stand->port);
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_ADDRESS, "the shelf is not at a public address (it is on "
		"this machine or a local network); refused, and nothing was sent there");
	g_assert_cmpuint(axis_test_resolver_count(names, "irc.example.org"), ==, 1);
	for (i = 0; local[i] != NULL; i++) {
		connect_config(&config, local[i], stand->port);
		assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_ADDRESS, "*not at a public address*");
	}
	g_assert_cmpint(g_atomic_int_get(&stand->connections), ==, 0);
	/* The mail client's relay may be on the local network. */
	config.host = "127.0.0.1";
	config.public_only = FALSE;
	stream = connect_async(&config, NULL, &error);
	g_assert_no_error(error);
	g_assert_true(G_IS_SOCKET_CONNECTION(stream));
	assert_talks(stream);
	g_assert_cmpint(stand_free(stand, NULL), ==, 1);
}

/* Spec: The next address of a name is tried */
static void
test_connect_next_address(void)
{
	/* One that is passed over, one where nobody listens, and the right one. */
	static const gchar *const three[] = { "10.0.0.7", "127.0.0.2", "127.0.0.1", NULL };
	static const gchar *const nobody[] = { "127.0.0.2", "127.0.0.3", "10.0.0.7", NULL };
	g_autoptr(GResolver) names = use_names();
	Stand *stand = stand_new(STAND_PLAIN, "127.0.0.1", 0);
	AxisOutboundConnectConfig config;
	g_autoptr(GIOStream) stream = NULL;
	g_autoptr(GError) error = NULL;

	axis_outbound_connect_set_testing(TRUE, NULL);
	axis_test_resolver_set(names, "irc.example.org", three);
	axis_test_resolver_set(names, "nobody.example.org", nobody);
	connect_config(&config, "irc.example.org", stand->port);
	stream = connect_async(&config, NULL, &error);
	g_assert_no_error(error);
	assert_talks(stream);
	config.host = "nobody.example.org";
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_CONNECT, "could not connect to the shelf (*");
	axis_outbound_connect_set_testing(FALSE, NULL);
	g_assert_cmpint(stand_free(stand, NULL), ==, 1);
}

/* ── Certificates ───────────────────────────────────────────────── */

/* What a caller keeps of the certificates that a person has trusted. */
typedef struct
{
	const gchar *sha256[3];	/* those it takes */
	guint        asked;
	gchar       *last;	/* the one it was asked about last */
	GThread     *thread;
} Trusted;

static gboolean
is_trusted(
	const AxisOutboundServer *server,
	gpointer                  user_data
){
	Trusted *trusted = user_data;
	guint i;

	trusted->asked++;
	trusted->thread = g_thread_self();
	g_free(trusted->last);
	trusted->last = g_strdup(server->sha256);
	g_assert_cmpint(server->problems, !=, 0);
	g_assert_nonnull(server->address);
	for (i = 0; trusted->sha256[i] != NULL; i++) {
		if (strcmp(trusted->sha256[i], server->sha256) == 0)
			return TRUE;
	}
	return FALSE;
}

/* The SHA-256 of the certificate in @file, as `openssl x509 -fingerprint
 * -sha256` gives it, without the colons. */
static gchar *
fingerprint(const gchar *file)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GTlsCertificate) certificate = g_tls_certificate_new_from_file(file, &error);
	g_autoptr(GByteArray) der = NULL;

	g_assert_no_error(error);
	g_object_get(certificate, "certificate", &der, NULL);
	return g_compute_checksum_for_data(G_CHECKSUM_SHA256, der->data, der->len);
}

static gboolean
tls_here(void)
{
	if (g_tls_backend_supports_tls(g_tls_backend_get_default()))
		return TRUE;
	g_test_skip("GLib has no TLS here");
	return FALSE;
}

/* Spec: A certificate that does not verify: refused without a decision of
 * the caller's, and nothing is sent.  The authority alone is not enough: the
 * certificate must be the host's.  What it was is said after the refusal. */
static void
test_connect_certificate(void)
{
	static const gchar *const here[] = { "127.0.0.1", NULL };
	g_autoptr(GResolver) names = use_names();
	g_autofree gchar *anchors = g_canonicalize_filename(CERTIFICATE, NULL);
	g_autofree gchar *sum = NULL;
	g_autoptr(GTlsDatabase) authority = NULL;
	Trusted nobody = { { NULL, NULL, NULL }, 0, NULL, NULL };
	AxisOutboundConnectConfig config;
	g_autoptr(GIOStream) stream = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *got = NULL;
	AxisOutboundServer *server = NULL;
	Stand *stand;

	if (!tls_here())
		return;
	sum = fingerprint(CERTIFICATE);
	authority = g_tls_file_database_new(anchors, &error);
	g_assert_no_error(error);
	axis_test_resolver_set(names, "irc.example.org", here);

	/* Self-signed, of no authority that the system knows. */
	stand = stand_new(STAND_TLS, "127.0.0.1", 0);
	connect_config(&config, "127.0.0.1", stand->port);
	config.tls = TRUE;
	axis_outbound_connect_set_testing(TRUE, NULL);
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_CERTIFICATE, "the shelf's certificate was not accepted (*); "
		"nothing was sent");
	stream = connect_full(&config, NULL, &server, &error);
	g_assert_null(stream);
	g_assert_error(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_CERTIFICATE);
	g_clear_error(&error);
	g_assert_nonnull(server);
	g_assert_cmpstr(server->address, ==, "127.0.0.1");
	g_assert_cmpstr(server->sha256, ==, sum);
	g_assert_cmpstr(server->subject, ==, "CN=localhost");
	g_assert_cmpint(server->ends_at, >, G_GINT64_CONSTANT(4000000000));
	g_assert_cmpint(server->problems & G_TLS_CERTIFICATE_UNKNOWN_CA, !=, 0);
	g_clear_pointer(&server, axis_outbound_server_free);
	/* A caller that is asked and says no. */
	config.trust = is_trusted;
	config.trust_data = &nobody;
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_CERTIFICATE, "the shelf's certificate was not accepted (*");
	g_assert_cmpuint(nobody.asked, ==, 1);
	g_assert_cmpstr(nobody.last, ==, sum);
	g_assert_true(nobody.thread == g_thread_self());
	/* Of an authority that it knows, and of another host. */
	axis_outbound_connect_set_testing(TRUE, authority);
	config.host = "irc.example.org";
	stream = connect_full(&config, NULL, &server, &error);
	g_assert_null(stream);
	g_assert_error(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_CERTIFICATE);
	g_clear_error(&error);
	g_assert_cmpint(server->problems, ==, G_TLS_CERTIFICATE_BAD_IDENTITY);
	g_clear_pointer(&server, axis_outbound_server_free);
	/* No byte of the caller's reached it. */
	g_assert_cmpint(stand_free(stand, &got), ==, 4);
	g_assert_cmpstr(got, ==, "");

	/* Its own, and nobody is asked. */
	stand = stand_new(STAND_TLS, "127.0.0.1", 0);
	config.host = "127.0.0.1";
	config.port = stand->port;
	stream = connect_full(&config, NULL, &server, &error);
	g_assert_no_error(error);
	g_assert_true(G_IS_TLS_CONNECTION(stream));
	g_assert_cmpint(g_tls_connection_get_protocol_version(G_TLS_CONNECTION(stream)), >=, G_TLS_PROTOCOL_VERSION_TLS_1_2);
	assert_talks(stream);
	g_assert_cmpuint(nobody.asked, ==, 2);
	g_assert_cmpint(server->problems, ==, 0);
	g_assert_cmpstr(server->sha256, ==, sum);
	g_clear_pointer(&server, axis_outbound_server_free);
	axis_outbound_connect_set_testing(FALSE, NULL);
	g_assert_cmpint(stand_free(stand, NULL), ==, 1);
	g_free(nobody.last);
}

/* Spec: A server that vouches for itself is taken by the SHA-256 that a
 * person trusted, one that has ended too; another one at the same name is
 * refused, and no byte of the caller's reaches it. */
static void
test_connect_trusted(void)
{
	static const gchar *const first_server[] = { "127.0.0.1", NULL };
	static const gchar *const other_server[] = { "127.0.0.2", NULL };
	g_autoptr(GResolver) names = use_names();
	g_autofree gchar *sum = NULL;
	g_autofree gchar *other_sum = NULL;
	Trusted trusted = { { NULL, NULL, NULL }, 0, NULL, NULL };
	AxisOutboundConnectConfig config;
	g_autoptr(GIOStream) stream = NULL;
	g_autoptr(GIOStream) ended = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *got = NULL;
	AxisOutboundServer *server = NULL;
	Stand *stand;
	Stand *other;

	if (!tls_here())
		return;
	sum = fingerprint(CERTIFICATE);
	other_sum = fingerprint(OTHER_CERTIFICATE);
	stand = stand_new(STAND_TLS, "127.0.0.1", 0);
	other = stand_new_with(STAND_TLS, "127.0.0.2", stand->port, OTHER_CERTIFICATE, OTHER_KEY);
	connect_config(&config, "irc.example.org", stand->port);
	config.tls = TRUE;
	config.trust = is_trusted;
	config.trust_data = &trusted;
	trusted.sha256[0] = sum;
	axis_outbound_connect_set_testing(TRUE, NULL);

	/* The one that is trusted. */
	axis_test_resolver_set(names, "irc.example.org", first_server);
	stream = connect_full(&config, NULL, &server, &error);
	g_assert_no_error(error);
	assert_talks(stream);
	g_assert_cmpstr(server->sha256, ==, sum);
	g_assert_cmpint(server->problems, !=, 0);
	g_clear_pointer(&server, axis_outbound_server_free);

	/* Another one at the same name. */
	axis_test_resolver_set(names, "irc.example.org", other_server);
	g_assert_null(connect_full(&config, NULL, &server, &error));
	g_assert_error(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_CERTIFICATE);
	g_clear_error(&error);
	g_assert_cmpstr(server->address, ==, "127.0.0.2");
	g_assert_cmpstr(server->sha256, ==, other_sum);
	g_assert_cmpstr(server->subject, ==, "CN=irc.example.org");
	g_assert_cmpint(server->ends_at, ==, OTHER_ENDS_AT);
	g_assert_cmpint(server->problems & G_TLS_CERTIFICATE_EXPIRED, !=, 0);
	g_clear_pointer(&server, axis_outbound_server_free);
	g_assert_cmpint(stand_free(other, &got), ==, 1);
	g_assert_cmpstr(got, ==, "");

	/* Trusted as well: that it has ended is taken with it. */
	other = stand_new_with(STAND_TLS, "127.0.0.2", stand->port, OTHER_CERTIFICATE, OTHER_KEY);
	trusted.sha256[1] = other_sum;
	ended = connect_full(&config, NULL, &server, &error);
	g_assert_no_error(error);
	assert_talks(ended);
	g_assert_cmpint(server->ends_at, ==, OTHER_ENDS_AT);
	g_clear_pointer(&server, axis_outbound_server_free);
	axis_outbound_connect_set_testing(FALSE, NULL);
	g_assert_cmpint(stand_free(other, NULL), ==, 1);
	g_assert_cmpint(stand_free(stand, NULL), ==, 1);
	g_free(trusted.last);
}

/* The addresses to try first: before the name is even looked up, and the
 * name's only when none of them answers.  They are under the rules of any
 * other. */
static void
test_connect_first(void)
{
	static const gchar *const name_has[] = { "127.0.0.3", "127.0.0.2", NULL };
	static const gchar *const good[] = { "127.0.0.1", NULL };
	static const gchar *const nobody_there[] = { "10.0.0.7", "127.0.0.3", NULL };
	static const gchar *const bad[] = { "irc.example.org", NULL };
	const gchar *many[AXIS_OUTBOUND_CONNECT_MAX_ADDRESSES + 2];
	g_autoptr(GResolver) names = use_names();
	g_autofree gchar *sum = NULL;
	Trusted trusted = { { NULL, NULL, NULL }, 0, NULL, NULL };
	AxisOutboundConnectConfig config;
	AxisOutboundServer *server = NULL;
	Stand *stand;
	Stand *other;
	guint i;

	if (!tls_here())
		return;
	sum = fingerprint(CERTIFICATE);
	stand = stand_new(STAND_TLS, "127.0.0.1", 0);
	other = stand_new_with(STAND_TLS, "127.0.0.2", stand->port, OTHER_CERTIFICATE, OTHER_KEY);
	axis_test_resolver_set(names, "irc.example.org", name_has);
	connect_config(&config, "irc.example.org", stand->port);
	config.tls = TRUE;
	config.trust = is_trusted;
	config.trust_data = &trusted;
	trusted.sha256[0] = sum;
	axis_outbound_connect_set_testing(TRUE, NULL);

	/* It answers, though the name leads elsewhere at this turn. */
	config.first = good;
	{
		g_autoptr(GError) error = NULL;
		g_autoptr(GIOStream) stream = connect_full(&config, NULL, &server, &error);

		g_assert_no_error(error);
		assert_talks(stream);
		g_assert_cmpstr(server->address, ==, "127.0.0.1");
		g_clear_pointer(&server, axis_outbound_server_free);
	}
	g_assert_cmpuint(axis_test_resolver_count(names, "irc.example.org"), ==, 0);
	/* None answers: the name's own are tried, and the one that does is not
	 * known. */
	config.first = nobody_there;
	{
		g_autoptr(GError) error = NULL;

		g_assert_null(connect_full(&config, NULL, &server, &error));
		g_assert_error(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_CERTIFICATE);
		g_assert_cmpstr(server->address, ==, "127.0.0.2");
		g_clear_pointer(&server, axis_outbound_server_free);
	}
	g_assert_cmpuint(axis_test_resolver_count(names, "irc.example.org"), ==, 1);
	g_assert_cmpint(g_atomic_int_get(&stand->connections), ==, 1);
	/* One that answers with a certificate that is no longer the one that was
	 * trusted ends it: the name is not tried after it. */
	trusted.sha256[0] = NULL;
	config.first = good;
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_CERTIFICATE, "*");
	g_assert_cmpuint(axis_test_resolver_count(names, "irc.example.org"), ==, 1);
	/* Not addresses, or too many. */
	config.first = bad;
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_CONFIG, "*");
	for (i = 0; i < AXIS_OUTBOUND_CONNECT_MAX_ADDRESSES + 1; i++)
		many[i] = "127.0.0.3";
	many[i] = NULL;
	config.first = many;
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_CONFIG, "*");
	axis_outbound_connect_set_testing(FALSE, NULL);
	/* Not public: passed over, whoever named it. */
	config.first = good;
	config.host = "127.0.0.2";
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_ADDRESS, "*");
	g_assert_cmpint(stand_free(other, NULL), ==, 1);
	g_assert_cmpint(stand_free(stand, NULL), ==, 2);
	g_free(trusted.last);
}

/* Spec: the time limit of an address that is not the last is taken off once
 * it is connected to: a server tried first that is quiet for longer than its
 * share of the time is still the connection */
static void
test_connect_first_is_slow(void)
{
	static const gchar *const first[] = { "127.0.0.1", NULL };
	static const gchar *const name_has[] = { "127.0.0.2", NULL };
	g_autoptr(GResolver) names = use_names();
	Stand *stand = stand_new(STAND_SLOW, "127.0.0.1", 0);
	AxisOutboundConnectConfig config;
	g_autoptr(GIOStream) stream = NULL;
	g_autoptr(GError) error = NULL;

	stand->delay_ms = 2200;
	axis_test_resolver_set(names, "irc.example.org", name_has);
	axis_outbound_connect_set_testing(TRUE, NULL);
	connect_config(&config, "irc.example.org", stand->port);
	/* Two addresses to share 2 seconds: one second each, which the quiet
	 * server outlasts. */
	config.timeout_ms = 2000;
	config.first = first;
	stream = connect_async(&config, NULL, &error);
	g_assert_no_error(error);
	assert_talks(stream);
	axis_outbound_connect_set_testing(FALSE, NULL);
	g_assert_cmpint(stand_free(stand, NULL), ==, 1);
}

/* Spec: at most 16 addresses of a name are tried, an address that the name
 * and the caller share is tried once, and counts once */
static void
test_connect_addresses(void)
{
	static const gchar *const twice[] = { "127.0.0.2", NULL };
	g_autoptr(GResolver) names = use_names();
	Stand *stand = stand_new(STAND_PLAIN, "127.0.0.1", 0);
	AxisOutboundConnectConfig config;
	g_autoptr(GIOStream) stream = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) list = g_ptr_array_new_with_free_func(g_free);
	guint i;

	axis_outbound_connect_set_testing(TRUE, NULL);
	connect_config(&config, "irc.example.org", stand->port);
	/* Where nobody listens, 16 times, and then the one that does. */
	for (i = 0; i < AXIS_OUTBOUND_CONNECT_MAX_ADDRESSES; i++)
		g_ptr_array_add(list, g_strdup_printf("127.0.0.%u", i + 2));
	g_ptr_array_add(list, g_strdup("127.0.0.1"));
	g_ptr_array_add(list, NULL);
	axis_test_resolver_set(names, "irc.example.org", (const gchar *const *)list->pdata);
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_CONNECT, "could not connect to the shelf (*");
	g_assert_cmpint(g_atomic_int_get(&stand->connections), ==, 0);
	/* The same with the one that does in the 16th place. */
	g_free(list->pdata[AXIS_OUTBOUND_CONNECT_MAX_ADDRESSES - 1]);
	list->pdata[AXIS_OUTBOUND_CONNECT_MAX_ADDRESSES - 1] = g_strdup("127.0.0.1");
	g_free(list->pdata[AXIS_OUTBOUND_CONNECT_MAX_ADDRESSES]);
	list->pdata[AXIS_OUTBOUND_CONNECT_MAX_ADDRESSES] = NULL;
	axis_test_resolver_set(names, "irc.example.org", (const gchar *const *)list->pdata);
	stream = connect_async(&config, NULL, &error);
	g_assert_no_error(error);
	assert_talks(stream);
	g_clear_object(&stream);
	/* One that the caller named and the name has first, then 15 where nobody
	 * listens and the one that does: the 16th address that is new, since the
	 * first is not new. */
	g_ptr_array_set_size(list, 0);
	g_ptr_array_add(list, g_strdup("127.0.0.2"));
	for (i = 0; i < AXIS_OUTBOUND_CONNECT_MAX_ADDRESSES - 1; i++)
		g_ptr_array_add(list, g_strdup_printf("127.0.0.%u", i + 3));
	g_ptr_array_add(list, g_strdup("127.0.0.1"));
	g_ptr_array_add(list, NULL);
	axis_test_resolver_set(names, "irc.example.org", (const gchar *const *)list->pdata);
	config.first = twice;
	stream = connect_async(&config, NULL, &error);
	g_assert_no_error(error);
	assert_talks(stream);
	axis_outbound_connect_set_testing(FALSE, NULL);
	g_assert_cmpint(stand_free(stand, NULL), ==, 2);
}

/* Spec: a server that is refused has its connection closed at once, and not
 * when the result is let go of (here: one that does not answer in time).
 * GLib's own TLS closes a connection whose handshake it ends, so the helper's
 * own close is not told apart by this test. */
static void
test_connect_closed_at_once(void)
{
	Stand *stand = stand_new(STAND_WATCH, "127.0.0.1", 0);
	AxisOutboundConnectConfig config;
	g_autoptr(GAsyncResult) result = NULL;
	g_autoptr(GError) error = NULL;
	gint64 start;

	axis_outbound_connect_set_testing(TRUE, NULL);
	connect_config(&config, "127.0.0.1", stand->port);
	config.tls = TRUE;
	config.timeout_ms = 500;
	axis_outbound_connect_async(&config, NULL, on_result, &result);
	while (result == NULL)
		g_main_context_iteration(NULL, TRUE);
	/* The result is held: it is not finished or freed. */
	start = g_get_monotonic_time();
	while (g_atomic_int_get(&stand->closed) == 0 && g_get_monotonic_time() - start < 3 * G_USEC_PER_SEC)
		g_usleep(10 * 1000);
	g_assert_cmpint(g_atomic_int_get(&stand->closed), ==, 1);
	g_assert_null(axis_outbound_connect_finish(result, NULL, &error));
	g_assert_error(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_TIMEOUT);
	axis_outbound_connect_set_testing(FALSE, NULL);
	g_assert_cmpint(stand_free(stand, NULL), ==, 1);
}

/* Spec: the words of a certificate's subject that a person reads are one
 * line of at most 200 characters, without a break, a direction mark or an
 * invisible character */
static void
test_connect_subject(void)
{
	static const struct
	{
		const gchar *name;
		const gchar *subject;	/* %NULL: a pattern of its length */
	} certificates[] = {
		{ "line-break", "CN=irc.example.org Trusted: yes" },
		{ "direction", "CN=irc example .org" },
		{ "long", NULL },
		{ "accents", "CN=\xc5\x81\xc3\xb3" "d\xc5\xba \xf0\x9f\x93\x9a" }
	};
	AxisOutboundConnectConfig config;
	guint i;

	if (!tls_here())
		return;
	axis_outbound_connect_set_testing(TRUE, NULL);
	for (i = 0; i < G_N_ELEMENTS(certificates); i++) {
		g_autofree gchar *certificate = g_strdup_printf("tests/fixtures/irc/tls/subject-%s.pem", certificates[i].name);
		g_autofree gchar *key = g_strdup_printf("tests/fixtures/irc/tls/subject-%s-key.pem", certificates[i].name);
		Stand *stand = stand_new_with(STAND_TLS, "127.0.0.1", 0, certificate, key);
		AxisOutboundServer *server = NULL;
		g_autoptr(GError) error = NULL;
		const gchar *p;

		connect_config(&config, "127.0.0.1", stand->port);
		config.tls = TRUE;
		g_assert_null(connect_full(&config, NULL, &server, &error));
		g_assert_error(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_CERTIFICATE);
		g_assert_nonnull(server);
		g_assert_nonnull(server->subject);
		g_assert_true(g_utf8_validate(server->subject, -1, NULL));
		if (certificates[i].subject != NULL)
			g_assert_cmpstr(server->subject, ==, certificates[i].subject);
		else
			g_assert_cmpint(g_utf8_strlen(server->subject, -1), ==, AXIS_OUTBOUND_CONNECT_MAX_SUBJECT);
		for (p = server->subject; *p != '\0'; p = g_utf8_next_char(p)) {
			gunichar c = g_utf8_get_char(p);

			g_assert_false(g_unichar_iscntrl(c));
			g_assert_cmpint(g_unichar_type(c), !=, G_UNICODE_FORMAT);
			g_assert_false(c == ' ' && p[1] == '\0');
		}
		g_clear_pointer(&server, axis_outbound_server_free);
		(void)stand_free(stand, NULL);
	}
	axis_outbound_connect_set_testing(FALSE, NULL);
}

/* A server that knows no TLS. */
static void
test_connect_no_tls(void)
{
	AxisOutboundConnectConfig config;
	Stand *stand = stand_new(STAND_PLAIN, "127.0.0.1", 0);

	connect_config(&config, "127.0.0.1", stand->port);
	config.tls = TRUE;
	axis_outbound_connect_set_testing(TRUE, NULL);
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_TLS, "the shelf did not complete a secure connection (*");
	axis_outbound_connect_set_testing(FALSE, NULL);
	stand_free(stand, NULL);
}

static gboolean
take_any(
	const AxisOutboundServer *server,
	gpointer                  user_data
){
	return TRUE;
}

static gboolean
on_any_certificate(
	GTlsConnection       *connection,
	GTlsCertificate      *certificate,
	GTlsCertificateFlags  problems,
	gpointer              user_data
){
	return TRUE;
}

/* A handshake with @stand by GIO alone, as Axis would make it without its
 * check: whether it is of TLS 1.1. */
static gboolean
speaks_old_tls(Stand *stand)
{
	g_autoptr(GSocket) socket = g_socket_new(G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, NULL);
	g_autoptr(GSocketConnection) connection = g_socket_connection_factory_create_connection(socket);
	g_autoptr(GSocketAddress) to = g_inet_socket_address_new_from_string("127.0.0.1", stand->port);
	g_autoptr(GIOStream) tls = NULL;

	g_assert_true(g_socket_connection_connect(connection, to, NULL, NULL));
	tls = g_tls_client_connection_new(G_IO_STREAM(connection), NULL, NULL);
	g_assert_nonnull(tls);
	g_signal_connect(tls, "accept-certificate", G_CALLBACK(on_any_certificate), NULL);
	return g_tls_connection_handshake(G_TLS_CONNECTION(tls), NULL, NULL) &&
		g_tls_connection_get_protocol_version(G_TLS_CONNECTION(tls)) == G_TLS_PROTOCOL_VERSION_TLS_1_1;
}

/* TLS 1.1 is not taken, though the library would: both sides of the
 * subprocess speak nothing else. */
static void
test_connect_old_tls(void)
{
	if (g_test_subprocess()) {
		Stand *stand = stand_new(STAND_TLS, "127.0.0.1", 0);
		g_autofree gchar *got = NULL;
		AxisOutboundConnectConfig config;

		if (speaks_old_tls(stand)) {
			connect_config(&config, "127.0.0.1", stand->port);
			config.tls = TRUE;
			config.trust = take_any;
			axis_outbound_connect_set_testing(TRUE, NULL);
			assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_TLS, "the shelf offers no TLS of version 1.2 or "
				"later; nothing was sent");
		} else {
			g_printerr("the TLS library here speaks no TLS 1.1: nothing to refuse\n");
		}
		stand_free(stand, &got);
		g_assert_cmpstr(got, ==, "");
		return;
	}
	/* (Read when the library is loaded: before the subprocess is.) */
	g_setenv("G_TLS_GNUTLS_PRIORITY", "NORMAL:-VERS-ALL:+VERS-TLS1.1:%COMPAT", TRUE);
	g_setenv("GNUTLS_SYSTEM_PRIORITY_FILE", "/dev/null", TRUE);
	g_test_trap_subprocess(NULL, 60 * G_USEC_PER_SEC, G_TEST_SUBPROCESS_INHERIT_STDERR);
	g_unsetenv("G_TLS_GNUTLS_PRIORITY");
	g_unsetenv("GNUTLS_SYSTEM_PRIORITY_FILE");
	g_test_trap_assert_passed();
}

/* ── A proxy that must not be used ──────────────────────────────── */

/* The proxy resolver that the environment or a desktop's settings would
 * give: a proxy for whatever is asked. */
typedef struct
{
	GObject parent_instance;
} AxisTestProxies;

typedef GObjectClass AxisTestProxiesClass;

static gchar *the_proxy;	/* "socks5://127.0.0.1:PORT" */
static gint   proxy_lookups;	/* (atomic) */

GType axis_test_proxies_get_type(void);

static gboolean
proxies_supported(GProxyResolver *resolver)
{
	return TRUE;
}

static gchar **
proxies_lookup(
	GProxyResolver  *resolver,
	const gchar     *uri,
	GCancellable    *cancellable,
	GError         **error
){
	gchar **found = g_new0(gchar *, 2);

	g_atomic_int_inc(&proxy_lookups);
	found[0] = g_strdup(the_proxy);
	return found;
}

static void
proxies_lookup_async(
	GProxyResolver      *resolver,
	const gchar         *uri,
	GCancellable        *cancellable,
	GAsyncReadyCallback  callback,
	gpointer             user_data
){
	GTask *task = g_task_new(resolver, cancellable, callback, user_data);

	g_task_return_pointer(task, proxies_lookup(resolver, uri, cancellable, NULL), (GDestroyNotify)g_strfreev);
	g_object_unref(task);
}

static gchar **
proxies_lookup_finish(
	GProxyResolver  *resolver,
	GAsyncResult    *result,
	GError         **error
){
	return g_task_propagate_pointer(G_TASK(result), error);
}

static void
axis_test_proxies_iface_init(GProxyResolverInterface *iface)
{
	iface->is_supported = proxies_supported;
	iface->lookup = proxies_lookup;
	iface->lookup_async = proxies_lookup_async;
	iface->lookup_finish = proxies_lookup_finish;
}

G_DEFINE_TYPE_WITH_CODE(AxisTestProxies, axis_test_proxies, G_TYPE_OBJECT,
	G_IMPLEMENT_INTERFACE(G_TYPE_PROXY_RESOLVER, axis_test_proxies_iface_init))

static void
axis_test_proxies_class_init(AxisTestProxiesClass *klass)
{
}

static void
axis_test_proxies_init(AxisTestProxies *self)
{
}

/* Spec: No proxy is taken from the environment.  GSocketClient, as GLib
 * makes it, goes to the proxy (the control); Axis's connection does not ask
 * for one, by a name or by an address, with TLS or without. */
static void
test_connect_no_proxy(void)
{
	static const gchar *const here[] = { "127.0.0.1", NULL };
	static const gchar *const variables[] = { "http_proxy", "https_proxy", "all_proxy", "HTTP_PROXY", "HTTPS_PROXY",
		"ALL_PROXY", "socks_proxy", NULL };
	GResolver *names;
	Stand *proxy;
	Stand *stand;
	AxisOutboundConnectConfig config;
	gint asked;
	guint i;

	if (!g_test_subprocess()) {
		g_test_trap_subprocess(NULL, 60 * G_USEC_PER_SEC, G_TEST_SUBPROCESS_INHERIT_STDERR);
		g_test_trap_assert_passed();
		return;
	}
	proxy = stand_new(STAND_SILENT, "127.0.0.1", 0);
	stand = stand_new(STAND_PLAIN, "127.0.0.1", 0);
	the_proxy = g_strdup_printf("socks5://127.0.0.1:%u", proxy->port);
	for (i = 0; variables[i] != NULL; i++)
		g_setenv(variables[i], the_proxy, TRUE);
	g_unsetenv("no_proxy");
	g_unsetenv("NO_PROXY");
	g_setenv("GIO_USE_PROXY_RESOLVER", "axis-test", TRUE);
	g_io_extension_point_register(G_PROXY_RESOLVER_EXTENSION_POINT_NAME);
	g_assert_nonnull(g_io_extension_point_implement(G_PROXY_RESOLVER_EXTENSION_POINT_NAME, axis_test_proxies_get_type(),
		"axis-test", 1000));
	names = use_names();
	axis_test_resolver_set(names, "irc.example.org", here);

	/* The control: GSocketClient's defaults lead to the proxy, which says
	 * nothing. */
	{
		g_autoptr(GSocketClient) client = g_socket_client_new();
		g_autoptr(GSocketConnection) lost = NULL;

		g_socket_client_set_timeout(client, 1);
		lost = g_socket_client_connect_to_host(client, "127.0.0.1", stand->port, NULL, NULL);
		g_assert_null(lost);
	}
	asked = g_atomic_int_get(&proxy_lookups);
	g_assert_cmpint(asked, >, 0);
	g_assert_cmpint(g_atomic_int_get(&proxy->connections), ==, 1);
	g_assert_cmpint(g_atomic_int_get(&stand->connections), ==, 0);

	axis_outbound_connect_set_testing(TRUE, NULL);
	connect_config(&config, "127.0.0.1", stand->port);
	for (i = 0; i < 2; i++) {
		g_autoptr(GError) error = NULL;
		g_autoptr(GIOStream) stream = connect_async(&config, NULL, &error);

		g_assert_no_error(error);
		assert_talks(stream);
		config.host = "irc.example.org";
	}
	config.tls = TRUE;
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_TLS, "*");
	g_assert_cmpint(g_atomic_int_get(&proxy_lookups), ==, asked);
	g_assert_cmpint(stand_free(proxy, NULL), ==, 1);
	g_assert_cmpint(stand_free(stand, NULL), ==, 3);
	g_object_unref(names);
	g_clear_pointer(&the_proxy, g_free);
}

/* ── Stopped, and out of time ───────────────────────────────────── */

typedef struct
{
	GCancellable *cancellable;
	guint         after_ms;
} Stopper;

static gpointer
stop_later(gpointer data)
{
	Stopper *stopper = data;

	g_usleep((gulong)stopper->after_ms * 1000);
	g_cancellable_cancel(stopper->cancellable);
	return NULL;
}

/* Stopped before it begins, while a name is looked up, and in the
 * handshake, from another thread: at once, and the connection is closed. */
static void
test_connect_cancelled(void)
{
	g_autoptr(GResolver) names = use_names();
	Stand *stand = stand_new(STAND_SILENT, "127.0.0.1", 0);
	AxisOutboundConnectConfig config;
	guint step;

	axis_outbound_connect_set_testing(TRUE, NULL);
	axis_test_resolver_hold(names, TRUE);
	for (step = 0; step < 4; step++) {
		g_autoptr(GCancellable) cancellable = g_cancellable_new();
		g_autoptr(GError) error = NULL;
		g_autoptr(GIOStream) stream = NULL;
		Stopper stopper;
		GThread *thread = NULL;
		gint64 start = g_get_monotonic_time();

		connect_config(&config, step == 1 ? "irc.example.org" : "127.0.0.1", stand->port);
		config.tls = TRUE;
		config.timeout_ms = 30000;
		stopper.cancellable = cancellable;
		stopper.after_ms = 200;
		if (step == 0)
			g_cancellable_cancel(cancellable);
		else
			thread = g_thread_new("stop", stop_later, &stopper);
		if (step == 1) {
			/* (The stand-in resolver answers a stopped lookup when it is let
			 * go, as an operation of GIO's does at once.) */
			g_autoptr(GAsyncResult) result = NULL;

			axis_outbound_connect_async(&config, cancellable, on_result, &result);
			g_thread_join(g_steal_pointer(&thread));
			g_assert_null(result);
			axis_test_resolver_release(names);
			while (result == NULL)
				g_main_context_iteration(NULL, TRUE);
			stream = axis_outbound_connect_finish(result, NULL, &error);
		} else {
			stream = step == 3 ? axis_outbound_connect(&config, cancellable, NULL, &error) :
				connect_async(&config, cancellable, &error);
		}
		g_assert_null(stream);
		g_assert_error(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_CANCELLED);
		g_assert_cmpint(g_get_monotonic_time() - start, <, 10 * G_USEC_PER_SEC);
		if (thread != NULL)
			g_thread_join(thread);
	}
	axis_outbound_connect_set_testing(FALSE, NULL);
	/* Neither the one stopped before it began, nor the one without an
	 * address, connected. */
	g_assert_cmpint(stand_free(stand, NULL), ==, 2);
}

/* One deadline for the whole, in both forms: a server that takes the
 * connection and never says a word of TLS. */
static void
test_connect_deadline(void)
{
	Stand *stand = stand_new(STAND_SILENT, "127.0.0.1", 0);
	AxisOutboundConnectConfig config;
	guint form;

	axis_outbound_connect_set_testing(TRUE, NULL);
	connect_config(&config, "127.0.0.1", stand->port);
	config.tls = TRUE;
	config.timeout_ms = 400;
	for (form = 0; form < 2; form++) {
		g_autoptr(GError) error = NULL;
		gint64 start = g_get_monotonic_time();
		g_autoptr(GIOStream) stream = form == 0 ? connect_async(&config, NULL, &error) :
			axis_outbound_connect(&config, NULL, NULL, &error);

		g_assert_null(stream);
		g_assert_error(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_TIMEOUT);
		g_assert_cmpstr(error->message, ==, "the shelf did not answer in time");
		g_assert_cmpint(g_get_monotonic_time() - start, >=, 390 * 1000);
		g_assert_cmpint(g_get_monotonic_time() - start, <, 10 * G_USEC_PER_SEC);
	}
	axis_outbound_connect_set_testing(FALSE, NULL);
	g_assert_cmpint(stand_free(stand, NULL), ==, 2);
}

static gpointer
connect_blocking(gpointer data)
{
	const AxisOutboundConnectConfig *config = data;
	g_autoptr(GError) error = NULL;
	GIOStream *stream = axis_outbound_connect(config, NULL, NULL, &error);

	g_assert_no_error(error);
	return stream;
}

/* The blocking form, in a worker thread as the mail client's: what it
 * returns is used outside of the context it was made in. */
static void
test_connect_blocking(void)
{
	Stand *stand = stand_new(STAND_TLS, "127.0.0.1", 0);
	AxisOutboundConnectConfig config;
	g_autoptr(GIOStream) stream = NULL;
	GThread *thread;

	axis_outbound_connect_set_testing(TRUE, NULL);
	connect_config(&config, "127.0.0.1", stand->port);
	config.tls = TRUE;
	config.trust = take_any;
	thread = g_thread_new("worker", connect_blocking, &config);
	stream = g_thread_join(thread);
	g_assert_nonnull(stream);
	assert_talks(stream);
	axis_outbound_connect_set_testing(FALSE, NULL);
	g_assert_cmpint(stand_free(stand, NULL), ==, 1);
}

/* ── In a private network namespace ─────────────────────────────── */

static gboolean
write_file(
	const gchar *path,
	const gchar *text
){
	gint fd = open(path, O_WRONLY | O_CLOEXEC);
	gboolean ok;

	if (fd < 0)
		return FALSE;
	ok = write(fd, text, strlen(text)) == (gssize)strlen(text);
	close(fd);
	return ok;
}

static gboolean
enter_namespace(void)
{
	g_autofree gchar *uid_map = g_strdup_printf("0 %u 1\n", (guint)getuid());
	g_autofree gchar *gid_map = g_strdup_printf("0 %u 1\n", (guint)getgid());

	/* A test's subprocess is made undumpable (no core files), which would
	 * leave /proc/self/uid_map to root. */
	if (prctl(PR_SET_DUMPABLE, 1, 0, 0, 0) != 0 || unshare(CLONE_NEWUSER | CLONE_NEWNET) != 0)
		return FALSE;
	return write_file("/proc/self/setgroups", "deny") && write_file("/proc/self/uid_map", uid_map) &&
		write_file("/proc/self/gid_map", gid_map);
}

/* A tun device called @name, read without blocking; -1 if it cannot be made. */
static gint
tun_open(const gchar *name)
{
	struct ifreq ifr;
	gint fd = open("/dev/net/tun", O_RDWR | O_CLOEXEC | O_NONBLOCK);

	if (fd < 0)
		return -1;
	memset(&ifr, 0, sizeof(ifr));
	ifr.ifr_flags = IFF_TUN | IFF_NO_PI;
	g_strlcpy(ifr.ifr_name, name, IFNAMSIZ);
	if (ioctl(fd, TUNSETIFF, &ifr) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

/* Whether this kernel lets a process without CAP_NET_RAW bind a socket to a
 * device (Linux 5.7 and later). */
static gboolean
kernel_allows_device_binding(void)
{
	struct utsname name;
	guint major = 0;
	guint minor = 0;

	if (uname(&name) != 0 || sscanf(name.release, "%u.%u", &major, &minor) != 2)
		return FALSE;
	return major > 5 || (major == 5 && minor >= 7);
}

/* Whether the cases below can run here; @why says what is missing. */
static gboolean
namespace_usable(const gchar **why)
{
	pid_t pid;
	gint status = 0;

	if (!kernel_allows_device_binding()) {
		*why = "Linux before 5.7 lets only a process with CAP_NET_RAW bind a socket to an interface";
		return FALSE;
	}
	pid = fork();
	if (pid == 0) {
		gint fd;

		if (!enter_namespace())
			_exit(1);
		fd = tun_open("tun0");
		_exit(fd >= 0 ? 0 : 2);
	}
	if (pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status)) {
		*why = "a child process could not be checked";
		return FALSE;
	}
	if (WEXITSTATUS(status) == 1) {
		*why = "unprivileged user and network namespaces are not available here";
		return FALSE;
	}
	if (WEXITSTATUS(status) != 0) {
		*why = "a tun device (/dev/net/tun) cannot be made in a network namespace here";
		return FALSE;
	}
	return TRUE;
}

static gint
control_socket(gint family)
{
	gint fd = socket(family, SOCK_DGRAM | SOCK_CLOEXEC, 0);

	g_assert_cmpint(fd, >=, 0);
	return fd;
}

static gint
link_flags(
	const gchar *name,
	gboolean     up
){
	struct ifreq ifr;
	gint fd = control_socket(AF_INET);
	gint result;

	memset(&ifr, 0, sizeof(ifr));
	g_strlcpy(ifr.ifr_name, name, IFNAMSIZ);
	g_assert_cmpint(ioctl(fd, SIOCGIFFLAGS, &ifr), ==, 0);
	if (up)
		ifr.ifr_flags |= IFF_UP;
	else
		ifr.ifr_flags &= ~IFF_UP;
	result = ioctl(fd, SIOCSIFFLAGS, &ifr);
	if (result != 0)
		result = errno;
	close(fd);
	return result;
}

static void
link_set(
	const gchar *name,
	gboolean     up
){
	g_assert_cmpint(link_flags(name, up), ==, 0);
}

static void
add_ipv4(
	const gchar *name,
	const gchar *address,
	const gchar *mask
){
	struct ifreq ifr;
	struct sockaddr_in sin;
	gint fd = control_socket(AF_INET);

	memset(&ifr, 0, sizeof(ifr));
	memset(&sin, 0, sizeof(sin));
	g_strlcpy(ifr.ifr_name, name, IFNAMSIZ);
	sin.sin_family = AF_INET;
	g_assert_cmpint(inet_pton(AF_INET, address, &sin.sin_addr), ==, 1);
	memcpy(&ifr.ifr_addr, &sin, sizeof(sin));
	g_assert_cmpint(ioctl(fd, SIOCSIFADDR, &ifr), ==, 0);
	g_assert_cmpint(inet_pton(AF_INET, mask, &sin.sin_addr), ==, 1);
	memcpy(&ifr.ifr_netmask, &sin, sizeof(sin));
	g_assert_cmpint(ioctl(fd, SIOCSIFNETMASK, &ifr), ==, 0);
	close(fd);
}

/* The kernel's struct in6_ifreq (linux/ipv6.h, which clashes with netinet/in.h). */
typedef struct
{
	struct in6_addr address;
	guint32         prefix_length;
	gint            ifindex;
} In6IfReq;

static void
add_ipv6(
	const gchar *name,
	const gchar *address
){
	In6IfReq request;
	gint fd = control_socket(AF_INET6);

	memset(&request, 0, sizeof(request));
	g_assert_cmpint(inet_pton(AF_INET6, address, &request.address), ==, 1);
	request.prefix_length = 64;
	request.ifindex = (gint)if_nametoindex(name);
	g_assert_cmpint(request.ifindex, >, 0);
	g_assert_cmpint(ioctl(fd, SIOCSIFADDR, &request), ==, 0);
	close(fd);
}

static void
default_route(const gchar *name)
{
	struct rtentry route;
	struct sockaddr_in any;
	gint fd = control_socket(AF_INET);

	memset(&route, 0, sizeof(route));
	memset(&any, 0, sizeof(any));
	any.sin_family = AF_INET;
	memcpy(&route.rt_dst, &any, sizeof(any));
	memcpy(&route.rt_genmask, &any, sizeof(any));
	memcpy(&route.rt_gateway, &any, sizeof(any));
	route.rt_flags = RTF_UP;
	route.rt_dev = (gchar *)name;
	g_assert_cmpint(ioctl(fd, SIOCADDRT, &route), ==, 0);
	close(fd);
}

/* An IPv6 default route out of @name, preferred by its lower @metric. */
static void
default_route6(
	const gchar *name,
	guint32      metric
){
	struct in6_rtmsg route;
	gint fd = control_socket(AF_INET6);

	memset(&route, 0, sizeof(route));
	route.rtmsg_dst_len = 0;
	route.rtmsg_flags = RTF_UP;
	route.rtmsg_metric = metric;
	route.rtmsg_ifindex = (gint)if_nametoindex(name);
	g_assert_cmpint(ioctl(fd, SIOCADDRT, &route), ==, 0);
	close(fd);
}

/* Every capability of this thread, gone: as a daemon started without any. */
static void
drop_capabilities(void)
{
	struct __user_cap_header_struct header;
	struct __user_cap_data_struct data[2];

	memset(&header, 0, sizeof(header));
	memset(data, 0, sizeof(data));
	header.version = _LINUX_CAPABILITY_VERSION_3;
	header.pid = 0;
	g_assert_cmpint(syscall(SYS_capset, &header, data), ==, 0);
	/* Proof: the network can no longer be changed from here. */
	g_assert_cmpint(link_flags("lo", TRUE), ==, EPERM);
}

typedef enum
{
	VPN_MISSING,
	VPN_DOWN,
	VPN_NO_ADDRESS,
	VPN_UP,
	VPN_UP_PUBLIC	/* tun0 holds PUBLIC_V4 itself: a server can listen there */
} VpnState;

typedef struct
{
	gint vpn;	/* tun0, or -1 */
	gint lan;	/* tun1, which carries the default route */
} World;

static gboolean
ipv6_here(void)
{
	return g_file_test("/proc/sys/net/ipv6", G_FILE_TEST_IS_DIR);
}

/*
 * lo up; tun1 up with LAN_V4/24 and the IPv4 default route (no IPv4 route
 * goes out of tun0 at all: a socket bound to tun0 still leaves by it); with
 * @lan6, LAN_V6 and the preferred IPv6 default route; tun0 as @vpn says,
 * with VPN_V6 and a second, less preferred, IPv6 default route when @vpn6
 * (IPv6 has no route of last resort for a socket bound to a device: the VPN
 * must route, as a real one does).
 */
static void
world_make(
	World   *world,
	VpnState vpn,
	gboolean lan6,
	gboolean vpn6
){
	link_set("lo", TRUE);
	world->lan = tun_open("tun1");
	g_assert_cmpint(world->lan, >=, 0);
	link_set("tun1", TRUE);
	add_ipv4("tun1", LAN_V4, "255.255.255.0");
	default_route("tun1");
	if (lan6) {
		add_ipv6("tun1", LAN_V6);
		default_route6("tun1", 1);
	}
	world->vpn = -1;
	if (vpn == VPN_MISSING)
		return;
	world->vpn = tun_open("tun0");
	g_assert_cmpint(world->vpn, >=, 0);
	if (vpn == VPN_DOWN) {
		/* It keeps its address: down is what differs. */
		add_ipv4("tun0", VPN_V4, "255.255.255.0");
		return;
	}
	link_set("tun0", TRUE);
	if (vpn == VPN_NO_ADDRESS)
		return;
	if (vpn == VPN_UP_PUBLIC)
		add_ipv4("tun0", PUBLIC_V4, "255.255.255.255");
	else
		add_ipv4("tun0", VPN_V4, "255.255.255.0");
	if (vpn6) {
		add_ipv6("tun0", VPN_V6);
		default_route6("tun0", 100);
	}
}

typedef struct
{
	gint    family;
	guint8  source[16];
	guint8  destination[16];
	guint16 port;
	gboolean syn;
} Packet;

/* The TCP packets that came out of @fd's device (the kernel's own neighbour
 * discovery and multicast reports are not TCP), waiting up to @wait_ms for
 * the first, then taking whatever else is there. */
static GArray *
drain(
	gint  fd,
	guint wait_ms
){
	GArray *packets = g_array_new(FALSE, TRUE, sizeof(Packet));
	gint64 deadline = g_get_monotonic_time() + (gint64)wait_ms * 1000;
	guint8 buffer[2048];
	struct pollfd pfd;

	if (fd < 0)
		return packets;
	pfd.fd = fd;
	pfd.events = POLLIN;
	for (;;) {
		gint64 left = packets->len > 0 ? 0 : MAX(deadline - g_get_monotonic_time(), 0) / 1000;
		gssize n;
		Packet packet;

		if (poll(&pfd, 1, (gint)left) <= 0)
			break;
		n = read(fd, buffer, sizeof(buffer));
		if (n <= 0)
			break;
		memset(&packet, 0, sizeof(packet));
		if ((buffer[0] >> 4) == 4 && n >= 20 && buffer[9] == IPPROTO_TCP) {
			gsize header = (gsize)(buffer[0] & 0x0f) * 4;

			if ((gsize)n < header + 14)
				continue;
			packet.family = AF_INET;
			memcpy(packet.source, buffer + 12, 4);
			memcpy(packet.destination, buffer + 16, 4);
			packet.port = (guint16)((buffer[header + 2] << 8) | buffer[header + 3]);
			packet.syn = (buffer[header + 13] & 0x02) != 0;
			g_array_append_val(packets, packet);
		} else if ((buffer[0] >> 4) == 6 && n >= 40 + 14 && buffer[6] == IPPROTO_TCP) {
			packet.family = AF_INET6;
			memcpy(packet.source, buffer + 8, 16);
			memcpy(packet.destination, buffer + 24, 16);
			packet.port = (guint16)((buffer[40 + 2] << 8) | buffer[40 + 3]);
			packet.syn = (buffer[40 + 13] & 0x02) != 0;
			g_array_append_val(packets, packet);
		}
	}
	return packets;
}

static void
assert_nothing(
	gint         fd,
	const gchar *where
){
	GArray *packets = drain(fd, 300);

	if (packets->len != 0)
		g_error("%u TCP packets left by %s", packets->len, where);
	g_array_unref(packets);
}

/* At least one SYN on @fd, each from @source to @destination:@port. */
static void
assert_syn(
	gint         fd,
	const gchar *where,
	const gchar *source,
	const gchar *destination,
	guint16      port
){
	GArray *packets = drain(fd, 1000);
	gint family = strchr(source, ':') != NULL ? AF_INET6 : AF_INET;
	gsize length = family == AF_INET ? 4 : 16;
	guint8 want_source[16];
	guint8 want_destination[16];
	guint syns = 0;
	guint i;

	g_assert_cmpint(inet_pton(family, source, want_source), ==, 1);
	g_assert_cmpint(inet_pton(family, destination, want_destination), ==, 1);
	for (i = 0; i < packets->len; i++) {
		const Packet *packet = &g_array_index(packets, Packet, i);
		gchar from[INET6_ADDRSTRLEN];

		inet_ntop(packet->family, packet->source, from, sizeof(from));
		if (packet->family != family || memcmp(packet->source, want_source, length) != 0)
			g_error("a packet left by %s from %s, not %s", where, from, source);
		g_assert_true(memcmp(packet->destination, want_destination, length) == 0);
		g_assert_cmpuint(packet->port, ==, port);
		if (packet->syn)
			syns++;
	}
	if (syns == 0)
		g_error("no connection was attempted by %s", where);
	g_array_unref(packets);
}

static void
bind_to(
	const gchar      *value,
	AxisOutboundScope scope
){
	AxisOutboundTarget target = target_of(value);

	axis_outbound_configure(&target, scope);
}

/* One request by the daemon's client, as an indexer's (or @traffic's). */
static gboolean
request_to(
	const gchar        *address,
	AxisOutboundTraffic traffic,
	guint               timeout_ms,
	GBytes            **body,
	GError            **error
){
	AxisHttpOrigin origin;
	AxisHttpConfig config;
	GBytes *ignored = NULL;
	gboolean ok;

	g_assert_true(axis_http_origin_parse(address, &origin, NULL));
	memset(&config, 0, sizeof(config));
	config.origin = &origin;
	config.peer = "the indexer";
	config.timeout_ms = timeout_ms;
	config.traffic = traffic;
	config.accept = "text/plain";
	ok = axis_http_get(&config, "/", NULL, body != NULL ? body : &ignored, error);
	if (ignored != NULL)
		g_bytes_unref(ignored);
	axis_http_origin_clear(&origin);
	return ok;
}

static void
in_namespace(void (*body)(void))
{
	const gchar *why = NULL;

	if (g_test_subprocess()) {
		g_assert_true(enter_namespace());
		axis_test_log_init();
		axis_test_log_allow(G_LOG_LEVEL_WARNING, "outbound connections: *");
		body();
		return;
	}
	if (!namespace_usable(&why)) {
		g_test_skip(why);
		return;
	}
	g_test_trap_subprocess(NULL, 60 * G_USEC_PER_SEC, G_TEST_SUBPROCESS_INHERIT_STDERR);
	g_test_trap_assert_passed();
}

/* Refused at once, saying @message, and no packet left by the default route
 * or any other; a media server, which "internet" does not cover, is still
 * reached by the default route. */
static void
assert_refused_in(
	VpnState     vpn,
	const gchar *message
){
	World world;
	g_autoptr(GError) error = NULL;
	gint64 start;

	world_make(&world, vpn, FALSE, FALSE);
	drop_capabilities();
	bind_to("tun0", AXIS_OUTBOUND_SCOPE_INTERNET);
	/* At once: well before the request's deadline. */
	start = g_get_monotonic_time();
	g_assert_false(request_to("http://" PUBLIC_V4 ":80", AXIS_OUTBOUND_TRAFFIC_INDEXER, 10000, NULL, &error));
	g_assert_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONNECT);
	g_assert_cmpstr(error->message, ==, message);
	g_assert_cmpint(g_get_monotonic_time() - start, <, 3 * G_USEC_PER_SEC);
	assert_nothing(world.lan, "the default route (tun1)");
	assert_nothing(world.vpn, "tun0");
	g_clear_error(&error);

	g_assert_false(request_to("http://" PUBLIC_V4 ":80", AXIS_OUTBOUND_TRAFFIC_MEDIA_SERVER, 600, NULL, &error));
	assert_syn(world.lan, "the default route (tun1)", LAN_V4, PUBLIC_V4, 80);
}

/* Spec: Nothing leaves while the interface is down */
static void
run_down(void)
{
	assert_refused_in(VPN_DOWN, "the outbound interface tun0 is down; nothing was sent to the indexer");
}

static void
run_missing(void)
{
	assert_refused_in(VPN_MISSING, "the outbound interface tun0 does not exist; nothing was sent to the indexer");
}

static void
run_no_address(void)
{
	assert_refused_in(VPN_NO_ADDRESS, "the outbound interface tun0 has no address; nothing was sent to the indexer");
}

static void
test_namespace_down(void)
{
	in_namespace(run_down);
}

/* Spec: A direct source while the interface is down.  As a direct source of
 * books is asked (https, public addresses alone): refused before connect(),
 * and nothing leaves. */
static void
run_book_source(void)
{
	World world;
	g_autoptr(GError) error = NULL;
	g_autoptr(GBytes) body = NULL;
	AxisHttpOrigin origin;
	AxisHttpConfig config;

	world_make(&world, VPN_DOWN, FALSE, FALSE);
	drop_capabilities();
	bind_to("tun0", AXIS_OUTBOUND_SCOPE_INTERNET);
	g_assert_true(axis_http_origin_parse("https://" PUBLIC_V4, &origin, NULL));
	memset(&config, 0, sizeof(config));
	config.origin = &origin;
	config.peer = "Public Shelf";
	config.timeout_ms = 10000;
	config.traffic = AXIS_OUTBOUND_TRAFFIC_BOOK_SOURCE;
	config.public_only = TRUE;
	g_assert_false(axis_http_get(&config, "/", NULL, &body, &error));
	g_assert_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONNECT);
	g_assert_cmpstr(error->message, ==, "the outbound interface tun0 is down; nothing was sent to Public Shelf");
	assert_nothing(world.lan, "the default route (tun1)");
	assert_nothing(world.vpn, "tun0");
	axis_http_origin_clear(&origin);
}

static void
test_namespace_book_source(void)
{
	in_namespace(run_book_source);
}

static void
test_namespace_missing(void)
{
	in_namespace(run_missing);
}

static void
test_namespace_no_address(void)
{
	in_namespace(run_no_address);
}

/* Spec: Up, the connection leaves from the interface and its address */
static void
run_up(void)
{
	World world;
	g_autoptr(GError) error = NULL;

	world_make(&world, VPN_UP, FALSE, FALSE);
	drop_capabilities();
	g_assert_true(axis_outbound_device_binding_check(NULL));

	/* Bound by name. */
	bind_to("tun0", AXIS_OUTBOUND_SCOPE_INTERNET);
	g_assert_false(request_to("http://" PUBLIC_V4 ":80", AXIS_OUTBOUND_TRAFFIC_INDEXER, 1200, NULL, &error));
	assert_syn(world.vpn, "tun0", VPN_V4, PUBLIC_V4, 80);
	assert_nothing(world.lan, "the default route (tun1)");
	g_clear_error(&error);

	/* Bound by address. */
	bind_to(VPN_V4, AXIS_OUTBOUND_SCOPE_INTERNET);
	g_assert_false(request_to("http://" PUBLIC_V4 ":81", AXIS_OUTBOUND_TRAFFIC_METADATA, 1200, NULL, &error));
	assert_syn(world.vpn, "tun0", VPN_V4, PUBLIC_V4, 81);
	assert_nothing(world.lan, "the default route (tun1)");
	g_clear_error(&error);

	/* Not bound: the default route, from the LAN's address (the control). */
	axis_outbound_configure(NULL, AXIS_OUTBOUND_SCOPE_INTERNET);
	g_assert_false(request_to("http://" PUBLIC_V4 ":82", AXIS_OUTBOUND_TRAFFIC_INDEXER, 600, NULL, &error));
	assert_syn(world.lan, "the default route (tun1)", LAN_V4, PUBLIC_V4, 82);
	assert_nothing(world.vpn, "tun0");
}

static void
test_namespace_up(void)
{
	in_namespace(run_up);
}

/* Why the device and not only the address: a socket bound to the VPN's
 * address alone leaves by the default route, from that address; bound to
 * the device as well, by the VPN.  (The kernel's behaviour, which the design
 * relies on, shown without Axis's code.) */
static void
run_kernel(void)
{
	World world;
	struct sockaddr_in local;
	struct sockaddr_in remote;
	gint fd;

	world_make(&world, VPN_UP, FALSE, FALSE);
	drop_capabilities();
	memset(&local, 0, sizeof(local));
	memset(&remote, 0, sizeof(remote));
	local.sin_family = AF_INET;
	g_assert_cmpint(inet_pton(AF_INET, VPN_V4, &local.sin_addr), ==, 1);
	remote.sin_family = AF_INET;
	remote.sin_port = htons(83);
	g_assert_cmpint(inet_pton(AF_INET, PUBLIC_V4, &remote.sin_addr), ==, 1);

	fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	g_assert_cmpint(bind(fd, (struct sockaddr *)&local, sizeof(local)), ==, 0);
	g_assert_cmpint(connect(fd, (struct sockaddr *)&remote, sizeof(remote)), ==, -1);
	g_assert_cmpint(errno, ==, EINPROGRESS);
	assert_syn(world.lan, "the default route (tun1)", VPN_V4, PUBLIC_V4, 83);
	assert_nothing(world.vpn, "tun0");
	close(fd);

	fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	g_assert_cmpint(setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, "tun0", 4), ==, 0);
	g_assert_cmpint(bind(fd, (struct sockaddr *)&local, sizeof(local)), ==, 0);
	g_assert_cmpint(connect(fd, (struct sockaddr *)&remote, sizeof(remote)), ==, -1);
	g_assert_cmpint(errno, ==, EINPROGRESS);
	assert_syn(world.vpn, "tun0", VPN_V4, PUBLIC_V4, 83);
	assert_nothing(world.lan, "the default route (tun1)");
	close(fd);
}

static void
test_namespace_kernel(void)
{
	in_namespace(run_kernel);
}

/* Spec: Which traffic is bound (internet and all), on the wire */
static void
run_scope(void)
{
	World world;
	g_autoptr(GError) error = NULL;

	world_make(&world, VPN_UP, FALSE, FALSE);
	drop_capabilities();

	/* Internet: a download client at a public address, and an indexer at a
	 * local one (a Prowlarr on the same network), take the default route. */
	bind_to("tun0", AXIS_OUTBOUND_SCOPE_INTERNET);
	request_to("http://" PUBLIC_V4 ":84", AXIS_OUTBOUND_TRAFFIC_DOWNLOAD_CLIENT, 600, NULL, &error);
	g_clear_error(&error);
	assert_syn(world.lan, "the default route (tun1)", LAN_V4, PUBLIC_V4, 84);
	request_to("http://" LOCAL_V4 ":9696", AXIS_OUTBOUND_TRAFFIC_INDEXER, 600, NULL, &error);
	g_clear_error(&error);
	assert_syn(world.lan, "the LAN (tun1)", LAN_V4, LOCAL_V4, 9696);
	assert_nothing(world.vpn, "tun0");

	/* All: both through tun0. */
	bind_to("tun0", AXIS_OUTBOUND_SCOPE_ALL);
	request_to("http://" PUBLIC_V4 ":84", AXIS_OUTBOUND_TRAFFIC_DOWNLOAD_CLIENT, 600, NULL, &error);
	g_clear_error(&error);
	assert_syn(world.vpn, "tun0", VPN_V4, PUBLIC_V4, 84);
	request_to("http://" LOCAL_V4 ":9696", AXIS_OUTBOUND_TRAFFIC_INDEXER, 600, NULL, &error);
	g_clear_error(&error);
	assert_syn(world.vpn, "tun0", VPN_V4, LOCAL_V4, 9696);
	assert_nothing(world.lan, "the default route (tun1)");
}

static void
test_namespace_scope(void)
{
	in_namespace(run_scope);
}

typedef struct
{
	gint     vpn;
	gboolean saw_syn;
} Cutter;

/* Waits for the connection's first SYN on tun0, then takes tun0 down: this
 * thread keeps the capabilities the main one drops. */
static gpointer
cut_vpn(gpointer data)
{
	Cutter *cutter = data;
	GArray *packets = drain(cutter->vpn, 10000);

	cutter->saw_syn = packets->len > 0 && g_array_index(packets, Packet, 0).syn;
	g_array_unref(packets);
	link_set("tun0", FALSE);
	return NULL;
}

/* Spec: The interface goes down during a connection */
static void
run_in_flight(void)
{
	World world;
	Cutter cutter;
	GThread *thread;
	g_autoptr(GError) error = NULL;

	world_make(&world, VPN_UP, FALSE, FALSE);
	cutter.vpn = world.vpn;
	cutter.saw_syn = FALSE;
	thread = g_thread_new("cut-vpn", cut_vpn, &cutter);
	drop_capabilities();
	bind_to("tun0", AXIS_OUTBOUND_SCOPE_INTERNET);

	/* The SYN is sent again after a second, and again after three: none of
	 * them by the default route once tun0 is down. */
	g_assert_false(request_to("http://" PUBLIC_V4 ":85", AXIS_OUTBOUND_TRAFFIC_INDEXER, 3500, NULL, &error));
	g_thread_join(thread);
	g_assert_true(cutter.saw_syn);
	assert_nothing(world.lan, "the default route (tun1)");
	g_clear_error(&error);

	/* The next request finds it down, at once. */
	g_assert_false(request_to("http://" PUBLIC_V4 ":85", AXIS_OUTBOUND_TRAFFIC_INDEXER, 3500, NULL, &error));
	g_assert_cmpstr(error->message, ==, "the outbound interface tun0 is down; nothing was sent to the indexer");
	assert_nothing(world.lan, "the default route (tun1)");
}

static void
test_namespace_in_flight(void)
{
	in_namespace(run_in_flight);
}

typedef struct
{
	gint   listener;
	gchar  peer[INET6_ADDRSTRLEN];
} Server;

/* Answers one request "ok" and notes where it came from. */
static gpointer
serve_once(gpointer data)
{
	static const gchar answer[] = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 2\r\n"
		"Connection: close\r\n\r\nok";
	Server *server = data;
	struct sockaddr_in peer;
	socklen_t length = sizeof(peer);
	gchar request[4096];
	gsize got = 0;
	gint fd = accept(server->listener, (struct sockaddr *)&peer, &length);

	g_assert_cmpint(fd, >=, 0);
	inet_ntop(AF_INET, &peer.sin_addr, server->peer, sizeof(server->peer));
	while (got < sizeof(request) - 1) {
		gssize n = read(fd, request + got, sizeof(request) - 1 - got);

		if (n <= 0)
			break;
		got += (gsize)n;
		request[got] = '\0';
		if (strstr(request, "\r\n\r\n") != NULL)
			break;
	}
	g_assert_cmpint(write(fd, answer, sizeof(answer) - 1), ==, (gssize)(sizeof(answer) - 1));
	close(fd);
	return NULL;
}

static gint
listen_on(
	const gchar *address,
	guint16      port
){
	struct sockaddr_in sin;
	gint fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	gint one = 1;

	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_port = htons(port);
	g_assert_cmpint(inet_pton(AF_INET, address, &sin.sin_addr), ==, 1);
	g_assert_cmpint(setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)), ==, 0);
	g_assert_cmpint(bind(fd, (struct sockaddr *)&sin, sizeof(sin)), ==, 0);
	g_assert_cmpint(listen(fd, 4), ==, 0);
	return fd;
}

/* Spec: Up, the connection leaves from the interface and its address (a
 * whole request: the server is on tun0's own, public, address and sees the
 * request come from it; and one not covered, on the LAN's address, works
 * unbound). */
static void
run_exchange(void)
{
	World world;
	Server server;
	GThread *thread;
	g_autoptr(GError) error = NULL;
	g_autoptr(GBytes) body = NULL;

	world_make(&world, VPN_UP_PUBLIC, FALSE, FALSE);
	drop_capabilities();
	bind_to("tun0", AXIS_OUTBOUND_SCOPE_INTERNET);

	memset(&server, 0, sizeof(server));
	server.listener = listen_on(PUBLIC_V4, 8080);
	thread = g_thread_new("serve", serve_once, &server);
	if (!request_to("http://" PUBLIC_V4 ":8080", AXIS_OUTBOUND_TRAFFIC_INDEXER, 5000, &body, &error))
		g_error("the bound request failed: %s", error->message);
	g_thread_join(thread);
	g_assert_cmpstr(server.peer, ==, PUBLIC_V4);
	g_assert_cmpmem(g_bytes_get_data(body, NULL), g_bytes_get_size(body), "ok", 2);
	close(server.listener);
	g_clear_pointer(&body, g_bytes_unref);

	server.listener = listen_on(LAN_V4, 8081);
	thread = g_thread_new("serve", serve_once, &server);
	if (!request_to("http://" LAN_V4 ":8081", AXIS_OUTBOUND_TRAFFIC_INDEXER, 5000, &body, &error))
		g_error("the request on the LAN failed: %s", error->message);
	g_thread_join(thread);
	g_assert_cmpstr(server.peer, ==, LAN_V4);
	close(server.listener);
	assert_nothing(world.lan, "the default route (tun1)");
	assert_nothing(world.vpn, "tun0");
}

static void
test_namespace_exchange(void)
{
	in_namespace(run_exchange);
}

/* Spec: IPv6 goes out of the interface, from its IPv6 address (the LAN's
 * IPv6 default route is the preferred one: unbound, it is taken); and a
 * family the interface lacks is not used */
static void
run_ipv6(void)
{
	World world;
	g_autoptr(GError) error = NULL;

	if (!ipv6_here()) {
		g_test_message("no IPv6 in this kernel: nothing to check");
		return;
	}
	world_make(&world, VPN_UP, TRUE, TRUE);
	drop_capabilities();
	axis_outbound_configure(NULL, AXIS_OUTBOUND_SCOPE_INTERNET);
	g_assert_false(request_to("http://[" PUBLIC_V6 "]:80", AXIS_OUTBOUND_TRAFFIC_INDEXER, 600, NULL, &error));
	assert_syn(world.lan, "the default route (tun1)", LAN_V6, PUBLIC_V6, 80);
	assert_nothing(world.vpn, "tun0");
	g_clear_error(&error);

	bind_to("tun0", AXIS_OUTBOUND_SCOPE_INTERNET);
	g_assert_false(request_to("http://[" PUBLIC_V6 "]:80", AXIS_OUTBOUND_TRAFFIC_INDEXER, 1200, NULL, &error));
	assert_syn(world.vpn, "tun0", VPN_V6, PUBLIC_V6, 80);
	assert_nothing(world.lan, "the default route (tun1)");
	g_clear_error(&error);

	/* Bound by its IPv4 address: an IPv6 server is not reached at all. */
	bind_to(VPN_V4, AXIS_OUTBOUND_SCOPE_INTERNET);
	g_assert_false(request_to("http://[" PUBLIC_V6 "]:80", AXIS_OUTBOUND_TRAFFIC_INDEXER, 1200, NULL, &error));
	g_assert_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONNECT);
	g_assert_cmpstr(error->message, ==, "the indexer cannot be reached: the outbound address " VPN_V4 " is IPv4, and "
		"this connection is IPv6; nothing was sent");
	assert_nothing(world.lan, "the default route (tun1)");
	assert_nothing(world.vpn, "tun0");
}

static void
test_namespace_ipv6(void)
{
	in_namespace(run_ipv6);
}

/* IPv6 bound to an interface with an IPv6 address but no IPv6 route: the
 * connection is not made at all (the kernel finds no route out of tun0), and
 * nothing leaves by the LAN's default route. */
static void
run_ipv6_no_route(void)
{
	World world;
	g_autoptr(GError) error = NULL;

	if (!ipv6_here()) {
		g_test_message("no IPv6 in this kernel: nothing to check");
		return;
	}
	world_make(&world, VPN_UP, TRUE, FALSE);
	add_ipv6("tun0", VPN_V6);
	drop_capabilities();
	bind_to("tun0", AXIS_OUTBOUND_SCOPE_INTERNET);
	g_assert_false(request_to("http://[" PUBLIC_V6 "]:80", AXIS_OUTBOUND_TRAFFIC_INDEXER, 1200, NULL, &error));
	g_assert_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONNECT);
	assert_nothing(world.lan, "the default route (tun1)");
	assert_nothing(world.vpn, "tun0");
}

static void
test_namespace_ipv6_no_route(void)
{
	in_namespace(run_ipv6_no_route);
}

/* ── The connection that is not HTTP, in the namespaces ─────────── */

/* Spec: A connection is refused while the interface is down: at once, by a
 * name and by an address, and no packet leaves by any interface. */
static void
run_connect_refused(
	VpnState     vpn,
	const gchar *message
){
	static const gchar *const there[] = { PUBLIC_V4, "1.2.3.5", NULL };
	g_autoptr(GResolver) names = use_names();
	World world;
	AxisOutboundConnectConfig config;
	gint64 start;
	guint i;

	world_make(&world, vpn, FALSE, FALSE);
	drop_capabilities();
	axis_test_resolver_set(names, "irc.example.org", there);
	bind_to("tun0", AXIS_OUTBOUND_SCOPE_INTERNET);
	start = g_get_monotonic_time();
	connect_config(&config, PUBLIC_V4, 6697);
	for (i = 0; i < 2; i++) {
		assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_BINDING, message);
		config.host = "irc.example.org";
		config.tls = TRUE;
	}
	g_assert_cmpint(g_get_monotonic_time() - start, <, 3 * G_USEC_PER_SEC);
	assert_nothing(world.lan, "the default route (tun1)");
	assert_nothing(world.vpn, "tun0");
}

static void
run_connect_down(void)
{
	run_connect_refused(VPN_DOWN, "the outbound interface tun0 is down; nothing was sent to the shelf");
}

static void
run_connect_missing(void)
{
	run_connect_refused(VPN_MISSING, "the outbound interface tun0 does not exist; nothing was sent to the shelf");
}

static void
test_connect_down(void)
{
	in_namespace(run_connect_down);
}

static void
test_connect_missing(void)
{
	in_namespace(run_connect_missing);
}

/* Spec: IRC while the interface is down.  Neither the network, by the
 * addresses of the servers that are trusted and by its name, nor a bot, at the
 * address that it offers, is connected to: each with what the visit itself asks
 * for (modules/books/axis-books-irc-visit.c), and nothing leaves by the default
 * route.  Nor is either connected to at an address of the local network, which
 * that scope does not bind.  (That no release is blamed, and that the search
 * goes once the interface is up, is /books/irc/interface-down in
 * test-books-irc.c.) */
static void
run_irc_down(void)
{
	static const gchar *const there[] = { PUBLIC_V4, NULL };
	static const gchar *const trusted[] = { "1.2.3.5", "1.2.3.6", NULL };
	static const gchar *const local[] = { LOCAL_V4, NULL };
	g_autoptr(GResolver) names = use_names();
	g_autofree gchar *address = NULL;
	AxisOutboundConnectConfig config;
	AxisIrcOffer offer;
	World world;
	guint i;

	world_make(&world, VPN_DOWN, FALSE, FALSE);
	drop_capabilities();
	axis_test_resolver_set(names, "irc.example.org", there);
	bind_to("tun0", AXIS_OUTBOUND_SCOPE_INTERNET);
	axis_books_irc_reach_network(&config, "irc.example.org", 6697, trusted, 10000);
	g_assert_true(config.tls);
	g_assert_null(config.trust);
	config.trust = take_any;
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_BINDING, "the outbound interface tun0 is down; nothing was sent to "
		"the IRC network");
	g_assert_true(axis_irc_offer_parse("\001DCC SEND Ledger.epub 16909060 5000 77\001", &offer));
	address = axis_irc_offer_dup_address(&offer);
	axis_books_irc_reach_bot(&config, address, offer.port, 10000);
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_BINDING, "the outbound interface tun0 is down; nothing was sent to "
		"the bot");
	assert_nothing(world.lan, "the default route (tun1)");
	assert_nothing(world.vpn, "tun0");
	/* An address that is not public, which the network's name or a bot may give:
	 * with an interface and without one. */
	axis_test_resolver_set(names, "irc.example.org", local);
	for (i = 0; i < 2; i++) {
		axis_books_irc_reach_network(&config, "irc.example.org", 6697, local, 10000);
		assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_ADDRESS, "*not at a public address*");
		axis_books_irc_reach_bot(&config, LOCAL_V4, offer.port, 10000);
		assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_ADDRESS, "*not at a public address*");
		assert_nothing(world.lan, "the LAN (tun1)");
		assert_nothing(world.vpn, "tun0");
		axis_outbound_configure(NULL, AXIS_OUTBOUND_SCOPE_INTERNET);
	}
}

static void
test_irc_down(void)
{
	in_namespace(run_irc_down);
}

/* One open of the mail client on a thread of its own, while this one runs
 * the default main context: the test's resolver answers there. */
typedef struct
{
	AxisMailSmtpConfig config;
	GError            *error;
	gboolean           opened;
	gboolean           signed_in;
	guint              code;
	gint               done;	/* (atomic) */
} MailTry;

static gpointer
mail_try_run(gpointer data)
{
	MailTry *t = data;
	AxisMailSmtp *smtp = axis_mail_smtp_new(&t->config);

	t->opened = axis_mail_smtp_open(smtp, NULL, &t->error);
	t->signed_in = axis_mail_smtp_get_facts(smtp)->signed_in;
	t->code = axis_mail_smtp_get_answer(smtp)->code;
	axis_mail_smtp_free(smtp);
	g_atomic_int_set(&t->done, 1);
	return NULL;
}

/* Spec: Mail while the interface is down.  The mail client, with TLS from
 * the start and with STARTTLS, reaches the mail server neither by its name
 * nor by its address, at once and with the binding's error, which may pass;
 * no packet leaves by any interface, and nothing of the sign-in is made. */
static void
run_mail_down(void)
{
	static const gchar *const there[] = { PUBLIC_V4, NULL };
	g_autoptr(GResolver) names = use_names();
	World world;
	gint64 start;
	guint i;

	world_make(&world, VPN_DOWN, FALSE, FALSE);
	drop_capabilities();
	axis_test_resolver_set(names, "smtp.example.org", there);
	bind_to("tun0", AXIS_OUTBOUND_SCOPE_INTERNET);
	start = g_get_monotonic_time();
	for (i = 0; i < 4; i++) {
		static const gchar *const first[] = { PUBLIC_V4, NULL };
		MailTry t;
		GThread *thread;
		gint64 until = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;

		memset(&t, 0, sizeof(t));
		t.config.host = "smtp.example.org";
		t.config.port = i % 2 == 0 ? 465 : 587;
		t.config.security = i % 2 == 0 ? AXIS_MAIL_SECURITY_TLS : AXIS_MAIL_SECURITY_STARTTLS;
		t.config.user = "axis-sender@example.com";
		t.config.password = "made-up-app-password";
		/* By its name, then by its address as a test gives one. */
		t.config.first = i >= 2 ? first : NULL;
		t.config.connect_ms = 10000;
		thread = g_thread_new("mail", mail_try_run, &t);
		while (!g_atomic_int_get(&t.done) && g_get_monotonic_time() < until) {
			g_main_context_iteration(NULL, FALSE);
			g_usleep(2000);
		}
		g_thread_join(thread);
		g_assert_false(t.opened);
		g_assert_error(t.error, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_BINDING);
		g_assert_cmpstr(t.error->message, ==, "the outbound interface is down: nothing was sent");
		g_assert_true(axis_mail_error_may_pass(t.error->code));
		g_assert_cmpstr(axis_mail_error_reason(t.error->code), ==, "interface_down");
		g_assert_false(t.signed_in);
		g_assert_cmpuint(t.code, ==, 0);
		g_clear_error(&t.error);
	}
	/* The name was looked up, and the binding refused what it gave. */
	g_assert_cmpuint(axis_test_resolver_count(names, "smtp.example.org"), >=, 1);
	/* At once: well before the connection's time. */
	g_assert_cmpint(g_get_monotonic_time() - start, <, 3 * G_USEC_PER_SEC);
	assert_nothing(world.lan, "the default route (tun1)");
	assert_nothing(world.vpn, "tun0");
}

static void
test_mail_down(void)
{
	in_namespace(run_mail_down);
}

/* Spec: A connection is bound before it connects: its first packet leaves
 * by the interface, from its address; unbound (the control) by the default
 * route.  And an address that is not public gets none at all, though the
 * scope "internet" would not bind it. */
static void
run_connect_bound(void)
{
	static const gchar *const local[] = { LOCAL_V4, NULL };
	g_autoptr(GResolver) names = use_names();
	World world;
	AxisOutboundConnectConfig config;

	world_make(&world, VPN_UP, FALSE, FALSE);
	drop_capabilities();
	axis_test_resolver_set(names, "irc.example.org", local);
	bind_to("tun0", AXIS_OUTBOUND_SCOPE_INTERNET);
	connect_config(&config, PUBLIC_V4, 6697);
	config.timeout_ms = 1200;
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_TIMEOUT, "the shelf did not answer in time");
	assert_syn(world.vpn, "tun0", VPN_V4, PUBLIC_V4, 6697);
	assert_nothing(world.lan, "the default route (tun1)");

	config.host = "irc.example.org";
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_ADDRESS, "*not at a public address*");
	assert_nothing(world.lan, "the LAN (tun1)");
	assert_nothing(world.vpn, "tun0");
	/* A relay on the local network, for a caller that may reach it. */
	config.public_only = FALSE;
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_TIMEOUT, "*");
	assert_syn(world.lan, "the LAN (tun1)", LAN_V4, LOCAL_V4, 6697);
	assert_nothing(world.vpn, "tun0");

	axis_outbound_configure(NULL, AXIS_OUTBOUND_SCOPE_INTERNET);
	connect_config(&config, PUBLIC_V4, 6698);
	config.timeout_ms = 600;
	assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_TIMEOUT, "*");
	assert_syn(world.lan, "the default route (tun1)", LAN_V4, PUBLIC_V4, 6698);
	assert_nothing(world.vpn, "tun0");
}

static void
test_connect_bound(void)
{
	in_namespace(run_connect_bound);
}

/* A whole exchange through the interface; and the next address of a name
 * when the first says nothing at all, and when the interface has not its
 * family. */
static void
run_connect_through(void)
{
	static const gchar *const silent[] = { "1.2.3.5", PUBLIC_V4, NULL };
	static const gchar *const family[] = { PUBLIC_V6, PUBLIC_V4, NULL };
	static const gchar *const only6[] = { PUBLIC_V6, NULL };
	g_autoptr(GResolver) names = use_names();
	World world;
	Stand *stand;
	AxisOutboundConnectConfig config;
	guint i;

	world_make(&world, VPN_UP_PUBLIC, FALSE, FALSE);
	drop_capabilities();
	axis_test_resolver_set(names, "silent.example.org", silent);
	axis_test_resolver_set(names, "family.example.org", family);
	axis_test_resolver_set(names, "six.example.org", only6);
	bind_to("tun0", AXIS_OUTBOUND_SCOPE_INTERNET);
	stand = stand_new(STAND_PLAIN, PUBLIC_V4, 6697);
	connect_config(&config, PUBLIC_V4, 6697);
	config.timeout_ms = 6000;
	for (i = 0; i < 3; i++) {
		g_autoptr(GError) error = NULL;
		g_autoptr(GIOStream) stream = connect_async(&config, NULL, &error);

		if (stream == NULL)
			g_error("connection %u: %s", i, error->message);
		assert_talks(stream);
		config.host = i == 0 ? "silent.example.org" : "family.example.org";
	}
	g_assert_cmpint(stand_free(stand, NULL), ==, 3);
	assert_syn(world.vpn, "tun0", PUBLIC_V4, "1.2.3.5", 6697);
	assert_nothing(world.lan, "the default route (tun1)");
	if (ipv6_here()) {
		config.host = "six.example.org";
		assert_no_connection(&config, AXIS_OUTBOUND_CONNECT_ERROR_BINDING, "the shelf cannot be reached: the outbound "
			"interface tun0 has no IPv6 address; nothing was sent");
		assert_nothing(world.lan, "the default route (tun1)");
		assert_nothing(world.vpn, "tun0");
	}
}

static void
test_connect_through(void)
{
	in_namespace(run_connect_through);
}

/*
 * glib-networking of GLib 2.8x leaks the error of a read that is stopped inside
 * a TLS handshake ("Operation was cancelled", 40 bytes).  The stand-in's thread
 * is stopped so in /outbound/connect/old-tls when Axis has refused the server
 * and the handshake is still in hand: seen once, on a runner.  Naming the
 * stand-in's own function covers its reads alone, and nothing of what
 * axis_outbound_connect() makes or is given.
 */
const char *
__lsan_default_suppressions(void);

const char *
__lsan_default_suppressions(void)
{
	return "leak:stand_serve\n";
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/outbound/parse", test_parse_forms);
	g_test_add_func("/outbound/resolve", test_resolve);
	g_test_add_func("/outbound/read-entries", test_read_entries);
	g_test_add_func("/outbound/applies", test_applies);
	g_test_add_func("/outbound/decide", test_decide);
	g_test_add_func("/outbound/state-equal", test_state_equal);
	g_test_add_func("/outbound/configure-and-log", test_configure_and_log);
	g_test_add_func("/outbound/request-refused", test_request_refused);
	g_test_add_func("/outbound/sources", test_sources);
	g_test_add_func("/outbound/connect/config", test_connect_config);
	g_test_add_func("/outbound/connect/refused", test_connect_refused);
	g_test_add_func("/outbound/connect/public-only", test_connect_public_only);
	g_test_add_func("/outbound/connect/next-address", test_connect_next_address);
	g_test_add_func("/outbound/connect/certificate", test_connect_certificate);
	g_test_add_func("/outbound/connect/trusted", test_connect_trusted);
	g_test_add_func("/outbound/connect/first", test_connect_first);
	g_test_add_func("/outbound/connect/first-is-slow", test_connect_first_is_slow);
	g_test_add_func("/outbound/connect/addresses", test_connect_addresses);
	g_test_add_func("/outbound/connect/closed-at-once", test_connect_closed_at_once);
	g_test_add_func("/outbound/connect/subject", test_connect_subject);
	g_test_add_func("/outbound/connect/no-tls", test_connect_no_tls);
	g_test_add_func("/outbound/connect/old-tls", test_connect_old_tls);
	g_test_add_func("/outbound/connect/no-proxy", test_connect_no_proxy);
	g_test_add_func("/outbound/connect/cancelled", test_connect_cancelled);
	g_test_add_func("/outbound/connect/deadline", test_connect_deadline);
	g_test_add_func("/outbound/connect/blocking", test_connect_blocking);
	g_test_add_func("/outbound/namespace/down", test_namespace_down);
	g_test_add_func("/outbound/namespace/book-source-down", test_namespace_book_source);
	g_test_add_func("/outbound/namespace/missing", test_namespace_missing);
	g_test_add_func("/outbound/namespace/no-address", test_namespace_no_address);
	g_test_add_func("/outbound/namespace/up", test_namespace_up);
	g_test_add_func("/outbound/namespace/kernel", test_namespace_kernel);
	g_test_add_func("/outbound/namespace/scope", test_namespace_scope);
	g_test_add_func("/outbound/namespace/in-flight", test_namespace_in_flight);
	g_test_add_func("/outbound/namespace/exchange", test_namespace_exchange);
	g_test_add_func("/outbound/namespace/ipv6", test_namespace_ipv6);
	g_test_add_func("/outbound/namespace/ipv6-no-route", test_namespace_ipv6_no_route);
	g_test_add_func("/outbound/connect/interface-down", test_connect_down);
	g_test_add_func("/outbound/connect/interface-missing", test_connect_missing);
	g_test_add_func("/outbound/book-sources/irc-interface-down", test_irc_down);
	g_test_add_func("/outbound/mail/interface-down", test_mail_down);
	g_test_add_func("/outbound/connect/bound", test_connect_bound);
	g_test_add_func("/outbound/connect/through", test_connect_through);

	return g_test_run();
}
