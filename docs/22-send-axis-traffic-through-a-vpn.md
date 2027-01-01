# Send Axis's connections through a VPN

This page shows you how to tie Axis's own connections to a VPN's network
interface, so that they fail closed: while the VPN is down, they are refused
and never sent another way. It also shows you where to see the state and
what stops while the VPN is down. Allow about 15 minutes.

Axis downloads nothing itself. The download clients do, and their traffic is
theirs to route: put them behind the VPN where they run. Axis makes
connections of its own: searches and release files to indexers, details and
artwork to TMDb, and API calls to the download clients and the media
servers. Those are the connections this page is about.

There are two ways to send them through a VPN:

- **Run Axis in the VPN container's network.** Everything Axis sends goes
  where the VPN container sends it, name lookups included, and the VPN
  container's kill switch decides what happens when the tunnel is down. Axis
  is not involved. [Sending Axis's traffic through a VPN](../deploy/README.md#sending-axiss-traffic-through-a-vpn)
  in the deployment notes shows how.
- **Tie Axis's connections to the VPN's interface.** This page. Use it when
  Axis runs on the host, in a pod with a VPN sidecar, or in a network where
  it can see the VPN's interface.

## Before you begin

You need:

- A VPN whose interface Axis can see, such as `tun0` or `wg0`. Axis sees
  only the interfaces of its own network namespace: on the host, in a pod
  with the VPN as a sidecar, or inside the VPN container's network. A
  container on a bridge network does not see the host's `wg0`.
- Linux 5.7 or later. On an older kernel, Axis without privileges cannot
  tie a connection to an interface, and every connection that must be tied
  is refused.
- Access to Axis's environment or its configuration file, and a way to
  restart it.

## Tie Axis to the VPN's interface

1. Set `AXIS_OUTBOUND_BIND` to the interface, such as `tun0`, or to an
   address that the interface holds, such as `10.8.0.2`. In the
   configuration file, it is `bind` in the `[outbound]` section. Axis
   refuses to start, and says why, if the value is neither an interface
   name nor an address.
2. Choose what to tie with `AXIS_OUTBOUND_BIND_SCOPE` (`bind_scope` in the
   configuration file):

   | Scope | What is tied |
   | --- | --- |
   | `internet` (the default) | Connections to public addresses: indexers, an indexer's own site after a redirect, TMDb, the book details providers (Open Library and Hardcover), MusicBrainz and the Cover Art Archive with the Internet Archive's hosts of its covers, the direct sources of books, with the servers that they keep their files on, and an IRC network, with the bots that give files there. |
   | `all` | Every connection except to this machine: also the download clients, the media servers, and Radarr and Sonarr when you migrate. |

   What a plugin sends through Axis, such as a notification, is tied as a
   connection to an indexer is. What a plugin or a script sends by itself is
   not: Axis does not see it.

   Some connections are never tied, whatever the scope: anything on this
   machine (`127.0.0.1`, `::1`), the database, and name lookups (DNS). Name
   lookups go through the DNS server that the host or the container is
   given, so that server sees which names Axis looks up. To send name
   lookups through the VPN too, run Axis in the VPN container's network.

3. Restart Axis. Axis does not wait for the interface at start, so a VPN
   that comes up later is used from then on.

## Check what Axis uses

1. Open **System**, then **Access and network**, then **Outbound network**.
   The page, **Outbound network and VPN**, is read when you open it. To read
   it again, reload it.
2. Read the **Interface Axis is bound to** card:

   | Fact | What it shows |
   | --- | --- |
   | **Bound to** | The interface, or the address and the interface that holds it. |
   | **Connections covered** | The scope in effect. |
   | **State now** | **Up**, **Missing**, **Down** or **No address**, with what is wrong. |
   | **Addresses used** | The addresses that tied connections leave from. |
   | **System allows binding** | Whether the kernel lets Axis tie a connection to the interface. |

   With no interface set, the card says "Not set: Axis's connections follow
   the system's routes, whatever they are."

3. Read **Which connections use the interface**. Each kind of traffic is
   **Bound**, **Not bound** or **Never bound**, with the route it takes.

## What "fails closed" means

Each tied connection is tied, as it is made, to the interface and to its
address. The kernel then sends it out of that interface only, whatever the
routing table says. If the interface goes down during a connection, its
packets are not sent at all.

When the interface is missing, down, or has no address, a connection that
must be tied is not made. The request fails at once, with the reason, for
example "the outbound interface tun0 is down", and nothing is sent another
way. A VPN that reconnects with a new address is used from the next
connection.

While the interface is down:

| What | What happens |
| --- | --- |
| Searches for movies, episodes and books | They fail. The title page says "The indexers could not be searched:" and the reason. Axis searches again on its schedule. |
| [Mail for books](31-read-or-download-a-book.md#set-up-sending-books-to-a-kindle) | Nothing is sent: a send to a Kindle waits and is tried again on its job's attempts, and its book's page says that the outbound interface is down. A mail server on your local network is reached directly under the scope `internet`, and bound under `all`. Google may question a sign-in to a Gmail account that comes from a VPN's address (believed). |
| [Direct sources of books](37-get-books-from-a-direct-source.md) | Nothing is sent to them, and no search is counted. A file on its way is given up. No file is fetched from any of them for an hour, or until one is fetched again. **Book sources** says that the interface is down. |
| [IRC as a source of books](38-get-books-from-irc.md) | Neither the network nor a bot is connected to. A search waits. A file that waits or is on its way is given up, and its release goes on no blocklist. The **IRC** card says that the interface is down. |
| [Soulseek](45-get-music-from-soulseek.md) | Axis doesn't connect to Soulseek: slskd does, through a VPN of its own if you gave it one. Axis reaches slskd as it reaches every download client, in the row below. |
| Details, posters and Discover's lists from TMDb, and the details and covers of books from Open Library and Hardcover | They are not fetched. Pages show what Axis already has. |
| Download clients and media servers | With the scope `internet`, they are reached as usual. With `all`, they are refused too. |
| Imports, scans, conversions and the pages | They go on. They need no connection that is tied. |
| YouTube | Axis does not run yt-dlp while Axis is bound to an interface, unless you set **Proxy for YouTube** or switch on **All of Axis's network goes through the VPN** ([Download a video from YouTube](17-download-from-youtube.md)). |

If the interface has not been up for 10 minutes, **Needs attention** has a
notice under **Not working**: "The outbound interface has not been up for"
how long, what is wrong, and what Axis does not send until it is up. The
notice links to **Outbound network and VPN**. It goes away by itself when
the interface is up again. The log has one line when Axis starts and one at
each change of state, checked every ten seconds, never one per request.

## What can go wrong

| What you see | What to do |
| --- | --- |
| **State now** is **Missing**: "the outbound interface tun0 does not exist" | Axis cannot see the interface. Check its name, and that Axis runs in the network namespace that has it. |
| **State now** is **Down**, or **No address** | Bring the VPN up. Axis uses it from the next connection. |
| **System allows binding** is **Refused** | The kernel is older than 5.7 and Axis has no `CAP_NET_RAW`. Use a newer kernel, or run Axis in the VPN container's network instead. |
| Searches fail with "the outbound interface tun0 is down" | The VPN is down. Nothing was sent another way. |
| Searches fail with "Error resolving" and a name, while the VPN is down | Axis runs in the VPN container's network, whose name lookups go through the tunnel. Bring the VPN up. Nothing was sent another way. |
| With the scope `all`, a download client, a media server or Prowlarr on a local network does not answer in time | Its connection is tied to the VPN's interface, and the VPN does not route to your local network. Use the scope `internet`, or give Axis an address for it that the VPN reaches. Only `127.0.0.1` and `::1` are never tied. |
| IPv6 connections fail | The VPN has no IPv6 route. Axis does not send them another way. |
| A Prowlarr beside Axis is reached directly | With the scope `internet`, an indexer at a local address is not tied. Prowlarr makes its own connections to the indexers: put Prowlarr behind the VPN, or set the scope to `all`. |
| "YouTube is switched on, but Axis does not run yt-dlp: Axis's connections are bound to a network interface (outbound.bind)" | Set **Proxy for YouTube**, or switch on **All of Axis's network goes through the VPN** in **Settings**, under **YouTube**. |

## Verified

- The binding was proven in a network namespace with a test interface
  (`tests/test-outbound.c`): a connection leaves by the interface only, is
  refused while the interface is missing, down or without an address, and
  is not sent another way.
- Run on a real installation in December 2026 (issue 31), with gluetun
  (WireGuard) under rootless Podman 6.2.1 on Linux 6.18:
  - Axis in the VPN container's network: searches, grabs and TMDb went out
    with the VPN's address over nine days. With the tunnel cut, connections
    to the internet timed out and nothing left another way, while the
    database, the download client and an indexer proxy on the same network
    were still reached.
  - The binding, with `AXIS_OUTBOUND_BIND=tun0` and the scope `internet` in
    that same network: Axis started before the interface existed, refused
    its connections, and went on within ten seconds of the interface coming
    up. With the interface down, the log said so within a second, and again
    when it was back.
- Run a second time in December 2026 (issue 31), with gluetun (OpenVPN)
  under Docker 29.10 on Linux 6.17, with Axis in the VPN container's
  network and `AXIS_OUTBOUND_BIND=tun0`:
  - With the scope `internet` and the interface up, a search asked a public
    torrent site through the tunnel (the tunnel's packet counter rose) and a
    Prowlarr on a container network directly.
  - With the interface taken down by hand, the log said so within five
    seconds. A test of an indexer given by its numeric address said "the
    outbound interface tun0 is down; nothing was sent to the indexer". An
    indexer given by name, and TMDb, failed at the name lookup instead,
    because the VPN container's DNS goes through the tunnel. The tunnel's
    packet counter did not move. The Prowlarr on the container network was
    still reached, and a search by hand listed its releases and named the
    indexers that did not answer.
  - The notice on **Needs attention** came 10 minutes after the interface
    went down, and went within ten seconds of the interface coming back.
  - With the scope `all`, the public site was still reached through the
    tunnel, and the Prowlarr and the download client on the container
    network were not: their connections were tied to the tunnel and timed
    out.
  - With YouTube switched on, **Needs attention** had the yt-dlp message. It
    went when **All of Axis's network goes through the VPN** was switched
    on.
- Not run: Axis on the host, or in a pod with a VPN sidecar.
- The notice on **Needs attention** is covered by the test suite.
