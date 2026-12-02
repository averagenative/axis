# Send notifications to a webhook

This page shows you how to have Axis tell Discord, ntfy, Gotify, or a server
of your own when something happens. Allow about 5 minutes.

## Before you begin

You need plugins turned on ([Use plugins](24-use-plugins.md)), and the
address of the service. Axis must be able to reach it. If you tied Axis's
connections to a VPN, the connection to the service goes through it, or is
refused while the VPN is down
([Send Axis's connections through a VPN](22-send-axis-traffic-through-a-vpn.md)).

## Set it up

1. Go to **System**, then **General**, then **Plugins**, **Webhook notifier**, and switch it on.
2. Choose **What is at the address**, and fill in the rest:

   | Service | Address | Token | Header the token is sent in |
   | --- | --- | --- | --- |
   | **Discord** | the webhook's address | empty | empty |
   | **ntfy** | the topic's, such as `https://ntfy.example.com/axis` | `Bearer ` and the token, or empty | empty |
   | **Gotify** | the one that ends in `/message` | the application's token | `X-Gotify-Key` |
   | **JSON** | your server's | what it asks for, or empty | empty for `Authorization` |

   The address is kept like a password, because a Discord address is one: it
   is not shown again, and it is in no log.
   **Seconds it may take** is 15 unless you change it, and at most 25.
3. Under **Events**, choose what you want to hear of. Save. Axis writes down
   only those for the plugin: the others cost nothing.
4. Choose **Send a test event**, and look at your phone.

## What is sent

Discord, ntfy and Gotify get one line, such as "Download finished: The
Lantern Keepers (2031)". A title that has `@everyone` in it calls nobody.

JSON gets the whole event, as
[Plugin events and decisions](PLUGIN-EVENTS.md#variables-of-a-script)
describes it, in a `POST`.

## When the service does not answer

It is tried again after 10 seconds, 40 seconds and so on, six times in about
an hour. An answer that will not change, such as 401, 403 or 404, ends it at
once. The plugin's page shows what the service answered. A redirect is not
followed, so that the token goes nowhere else.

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
  endless answers and a certificate that is not trusted are covered by the
  test suite with a local server (`tests/test-plugin-builtins.c`).
- Not tried with the real Discord, ntfy or Gotify. What they take is written
  from their documentation.
