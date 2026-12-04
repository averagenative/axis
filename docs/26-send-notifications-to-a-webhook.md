# Send notifications to a webhook

This page shows you how to have Axis tell Discord, ntfy, Gotify, or a server
of your own when something happens. The plugin sends to up to five
destinations, such as your phone and a chat channel, and each gets the events
you choose for it. Allow about 5 minutes.

## Before you begin

You need plugins turned on ([Use plugins](24-use-plugins.md)), and the
address of the service. Axis must be able to reach it. If you tied Axis's
connections to a VPN, the connection to the service goes through it, or is
refused while the VPN is down
([Send Axis's connections through a VPN](22-send-axis-traffic-through-a-vpn.md)).

## Set it up

Each destination has its own settings on the plugin's page, from
**Destination 1** to **Destination 5**. A destination is in use while it has
an address.

1. Go to **System**, then **General**, then **Plugins**, **Webhook notifier**, and switch it on.
2. Under **Destination 1**, give it a **Name**, such as Phone. The plugin uses
   the name when it says what each destination answered. Without one, it is
   "Destination 1".
3. Choose its **Service**, and fill in the rest:

   | Service | Address | Token | Header the token is sent in |
   | --- | --- | --- | --- |
   | **Discord** | the webhook's address | empty | empty |
   | **ntfy** | the topic's, such as `https://ntfy.example.com/axis` | `Bearer ` and the token, or empty | empty |
   | **Gotify** | the one that ends in `/message` | the application's token | `X-Gotify-Key` |
   | **JSON** | your server's | what it asks for, or empty | empty for `Authorization` |

   Leave **Room** empty: these services do not use it.
   The address is kept like a password, because a Discord address is one: it
   is not shown again, and it is in no log.
4. Under **Events**, choose what this destination hears of. Axis writes down
   only the events that some destination chose, and the others cost
   nothing. A destination without an address is sent nothing, but the
   events chosen for it are still written down, so clear its **Events** when
   you stop using it.
5. To add a destination, fill in **Destination 2** the same way, and so on.
6. If you want a link to Axis in a notice of **Needs attention**, set
   **Address of this Axis, for links** to the address you open Axis at, such
   as `https://axis.example.com`. Everyone who reads a notice sees it, so it
   must not hold a user name or a password. It must have no `?` or `#`, and
   after the host it may have only letters, digits, `-`, `.`, `_`, `~` and
   `/`, such as `https://example.com/axis`.
7. Save. Choose **Send a test event**: every destination in use gets it.
   Look at your phone.

**Seconds each may take** is how long each destination may take to answer:
15 unless you change it, and at most 25. The destinations are sent to one
after another. So a test waits for each destination in turn: with five
destinations that do not answer, the page answers after up to five times
these seconds, about two minutes at most. If a reverse proxy in front of
Axis waits less, such as 60 seconds, your browser shows an error page
meanwhile, and the test still runs to its end.

If a destination's address does not begin with `https://` or `http://`, the
plugin does not start, and its page says which destination it is. If
**Address of this Axis, for links** is set and is not such an address, the
plugin does not start either, and its page says what is wrong with it.

## What is sent

Discord, ntfy and Gotify get one line, such as "Download finished: The
Lantern Keepers (2031)". A title that has `@everyone` in it calls nobody.
For **Something needs your attention**, the line is the level and the
sentence of the notice, such as "Not working: The disk Attic has been offline
for 10 minutes.", and then the link to its page when you set **Address of this
Axis, for links**. For **Something no longer needs your attention**, it is
"No longer needs attention: ", the sentence, and the link in the same way.

JSON gets the whole event, as
[Plugin events and decisions](PLUGIN-EVENTS.md#variables-of-a-script)
describes it, in a `POST`.

## When the service does not answer

It is tried again after 10 seconds, 40 seconds and so on, six times in about
an hour. An answer that will not change, such as 401, 403 or 404, ends it at
once for that destination. A redirect is not followed, so that the token goes
nowhere else.

When one destination takes an event and another does not answer, only the
other is sent it again. A destination that gave the event up, such as one
that answered 404, is not sent it again either. The plugin's page shows what
each destination answered, such as "Phone: The server answered 200. Chat:
The server answered 404, given up.", and at a later try "Chat: Given up at
an earlier attempt, when the server answered 404.".

When an event is given up and you choose **Deliver again**, it goes to every
destination that did not take it, those that gave it up included. If a
destination gave it up because its address or token was wrong, correct that
first.

A destination that does not answer delays the others. Axis delivers the
events of one thing, such as one download or one notice, in order. While an
event waits to be tried again for a destination that is down, the later
events of the same thing wait too, for every destination, up to about an
hour until Axis gives the first up. For example, your phone hears of failed
downloads, and a server that is down hears of started ones. When a download
starts and then fails, your phone hears of the failure only after Axis has
given up telling the server of the start. In the same way, the end of a
notice can reach your phone an hour late. Each try of a destination that
does not answer also takes up to **Seconds each may take**, and the plugin
works on two events at a time. So when many events come at once, such as the
imports of a season, the other destinations can hear of them minutes late.
Remove or correct a destination that stays down.

A notification can come twice, if Axis was stopped right after it was sent.

## What can go wrong

| What you see | Why |
| --- | --- |
| "The server answered 401." or 403 | The token is wrong, or is sent in the wrong header. |
| "The server answered 404." | The address is wrong. For Gotify, it ends in `/message`. |
| "The server answered 301." or 302 | The address redirects. Use the one it leads to. |
| A certificate that cannot be verified | Use an address with a certificate that the system trusts. Axis does not skip the check. |
| Nothing comes | No event is chosen under **Events**. A test event is sent whatever is chosen. |

## Verified

- The four kinds, the token's header, redirects, refusals, errors, slow and
  endless answers, a certificate that is not trusted, several destinations
  with their own events, an event tried again for the destination that did
  not take it, **Deliver again** after a destination gave an event up, and
  the checks of **Address of this Axis, for links** are covered by the test
  suite with a local server (`tests/test-plugin-builtins.c`).
- Not tried with the real Discord, ntfy or Gotify. What they take is written
  from their documentation.
