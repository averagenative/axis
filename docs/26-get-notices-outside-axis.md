# Get notices outside Axis

This page shows you how to have Axis tell you, on your phone or in a chat
room, when something needs your attention, and when it no longer does. It
also shows how to send other events, such as a failed download, to a service
or to a server of your own. Axis sends to up to five destinations, such as
your phone and a chat room, and each destination gets the events you choose
for it. The plugin **Webhook notifier** does the sending. Allow about 10
minutes. The notices of every module go out alike, those of Music
included: an album that needs you, a download that waits for you, a
followed artist that can't be read, Soulseek when it's stopped, and
MusicBrainz's answers that can't be read.

## Before you begin

You need three things:

- Plugins turned on ([Use plugins](24-use-plugins.md)). The **Notices** page
  says "Plugins are off in this Axis" until they are. Plugins run only on
  x86-64 for now: on an ARM64 machine, Axis loads no plugin, so it sends no
  notices outside Axis there.
- **Webhook notifier** switched on and approved, on its page under
  **Plugins**. You can set up destinations before you switch it on, once it
  has run, but nothing is sent until it is on.
- The address of the service. Axis must be able to reach it. If you tied
  Axis's connections to a VPN, the connection to the service goes through
  it, or is refused while the VPN is down
  ([Send Axis's connections through a VPN](22-send-axis-traffic-through-a-vpn.md)).

## Add a destination

1. Open **System**, then **General**, then **Notices**.
2. Choose **Add a destination**.
3. Give it a **Name**, such as Phone. Axis uses the name when it says what
   each destination answered. Without one, it is "Destination 1", and so on.
4. Choose its **Service**, and fill in the rest as the next section says.
   For Matrix, you can choose **Add a Matrix room** instead, and Axis finds
   the room and the token for you: see [Matrix](#matrix).
5. Under **Events**, choose what this destination hears of. A new
   destination has **Something needs your attention**, **Something no longer
   needs your attention**, **A download failed**, **An import needs a
   person** and **An import finished** chosen. Clear what you do not want.
   For more about the groups of events, see
   [Choose events by group](#choose-events-by-group).
6. Leave **Group repeated events** at **By title**, or choose **Off** to have
   every event sent at once. See [Group repeated events](#group-repeated-events).
7. Choose **Add this destination**. If a field is wrong, Axis shows the form
   again with what you typed and says what to correct. It saves nothing
   until the whole form is right.
8. Choose **Send a test** on the destination's line, and look at your phone
   or your room. See [Send a test](#send-a-test).

To change a destination, choose **Change** on its line. To stop using one,
choose **Remove** and confirm: Axis forgets its address, its token and its
events. **Five destinations is the most.**

The first paragraph of the page says what it is for. Its card **For every
destination** holds two settings that all destinations share. See
[Settings for every destination](#settings-for-every-destination).

### Choose events by group

Under **Events**, a destination's form shows the events in groups, in this
order:

| Group | Events |
| --- | --- |
| **Needs attention** | `attention.*` |
| **Downloads** | `grab.*`, `download.*` and `client.*` |
| **Imports** | `import.*` |
| **Library and files** | `title.*`, `library.*` and `file.*` |
| **Conversions** | `conversion.*` and `worker.*` |
| **Indexers** | `indexer.*` |
| **Disks** | `disk.*` |
| **Requests** | `request.*` |
| **YouTube** | `youtube.*` |
| **Axis itself** | `system.*`, `settings.*` and `job.*` |
| **Other** | any event that is in no other group; Axis's own events are all in the groups above |

The heading of each group says how many of its events are chosen, such as
**Downloads 2 of 13 chosen**. The number is the one when the form was
opened, and changes when you open the form again.

The first box of each group, such as **Every event in Downloads**, chooses
the whole group:

- To choose every event of a group, select its first box.
- To clear every event of a group, clear its first box. It is selected when
  every event of the group is chosen.
- To choose single events, select or clear their own boxes and leave the
  group's first box as it is.

Axis applies the group's first box when you save the form. Until then, a
line under the box says what saving does, such as "When you save, all 13 are
chosen." If you change the group's first box and also some of its events,
the group's first box decides. The page needs no script for any of this.

## Fill in a service

Each service needs a different address and token.

| Service | Address | Token | Header the token is sent in |
| --- | --- | --- | --- |
| **Discord** | the webhook's address | empty | empty |
| **ntfy** | the topic's, such as `https://ntfy.example.com/axis` | `Bearer ` and the token, or empty | empty |
| **Gotify** | the one that ends in `/message` | the application's token | `X-Gotify-Key` |
| **Matrix** | the homeserver's, such as `https://matrix.example.com` | the account's access token | not used |
| **JSON** | your server's | what it asks for, or empty | empty for `Authorization` |

The address is kept like a password, because a Discord address is one. Axis
does not show it again, and it is in no log. Axis never shows a token either:
the field says "Set. Leave empty to keep it." To remove a token, tick
**Remove the token**. Do not type a new token and tick the box together.

The page has no script, so every field is shown for every service. **Room**
says "Matrix only", and **Header the token is sent in** says "Not used for
Matrix".

An address must begin with `https://` or `http://`.

### Discord, ntfy, Gotify and JSON

Leave **Room** empty: these services do not use it.

Discord, ntfy and Gotify get one line, such as "Download finished: The
Lantern Keepers (2031)". JSON gets the whole event in a `POST`, as
[Plugin events and decisions](PLUGIN-EVENTS.md#variables-of-a-script)
describes it.

A Gotify message is sent with priority 5, so that Gotify's phone app
notifies you of it. Without a priority, a message takes the application's
default, which is 0 unless you changed it, and the app shows such a message
without a notification.

Run against a real ntfy server (2.38.4) and a real Gotify server (3.2.0),
each in a container: a test, a notice that appeared and an import that
finished arrived as written here. Run against the real Discord: a test and
a notice that appeared arrived in the channel. ntfy and Gotify were not
tried on a phone.

### Matrix

Axis can sign in to your homeserver, list the account's rooms, and save the
destination for you, so that you do not need to look up a room id or an
access token. You can also type them yourself: see
[Type the room id and the token](#type-the-room-id-and-the-token).

Use an account made for Axis. Its access token gives the same access as the
account. Axis does not make the account: make it on your homeserver as you
make any account there, by registering in your Matrix client or as the
homeserver's administrator. If you have no homeserver, [Run your own Matrix server for
notices](32-run-your-own-matrix-server.md) sets up a small one and its
accounts. The **Add a Matrix room** page lists the steps
under **If Axis has no Matrix account yet**.

Axis sends plain text, so choose a room without encryption. What a
homeserver does with a message sent in the clear to an encrypted room was
not established, so Axis does not offer an encrypted room.

#### Sign in and choose a room

1. On the **Notices** page, choose **Add a Matrix room**. To change the room
   of a Matrix destination that you have, choose **Change** on its line, and
   then **Choose the room by signing in**.
2. Under **Sign in with a password**, enter the following:
   - **Homeserver**: the address that your Matrix client shows as the
     homeserver, such as `https://matrix.example.com`. Axis does not read
     `.well-known`.
   - **User name**: the name alone, such as `axis`, or the whole Matrix id,
     such as `@axis:example.com`.
   - **Password**: the account's password.
3. Choose **Sign in**. Axis sends the password to the homeserver once, for
   an access token, and keeps only the token. The homeserver lists the new
   session as "Axis notices".
4. Axis lists the rooms that the account is in, by name, with each room's id
   under its name. A room without a name shows its alias, or its id alone.
   Invitations come after the rooms: when you choose one, the account joins
   the room. An encrypted room is listed, but you cannot choose it.
5. Choose a room. For a new destination, give it a **Name** and choose its
   **Events**, as in [Add a destination](#add-a-destination). A destination
   that you change keeps its name and its events.
6. Choose **Add this destination**, or **Use this room** for a destination
   that you change. Axis saves the homeserver's address, the room's id and
   the token, as the destination's form does.
7. Choose **Send a test** on the destination's line.

Axis lists 100 rooms and 20 invitations at the most, those with a name first.
The page says how many more there are. To use a room that is not listed,
type its id: see [Type the room id and the token](#type-the-room-id-and-the-token).

If the homeserver signs in another way, such as single sign-on, the page
says "This homeserver does not take a password from Axis". Use an access
token instead:

1. Get an access token from your Matrix client. In Element, it is under
   **Settings**, **Help & About**, **Advanced**. This is written from memory
   and not tried; other clients differ.
2. Under **Or use an access token**, enter the **Homeserver** and the
   **Access token**, and choose **Use this token**.
3. Axis asks the homeserver which account the token is for, and lists its
   rooms. Continue from step 4 of
   [Sign in and choose a room](#sign-in-and-choose-a-room).

#### Create a room for the notices

Axis can create the room and invite you to it.

1. Sign in as in [Sign in and choose a room](#sign-in-and-choose-a-room).
2. Choose **Create a room instead**.
3. Optional: to look a person up, under **Find the person to invite**, enter
   a name or a Matrix id in **Name or Matrix id**, and choose **Search**.
   Axis searches the homeserver's user directory and shows each person found
   with their display name and their Matrix id. Choose **Invite this person**
   for the person you want. Some homeservers list only the people who share
   a room with the account, or nobody; then type the person's Matrix id.
4. Under **The room**, change the **Room name** if you want; it is "Axis
   notices" until you do. Enter the **Person to invite**, such as
   `@ann:example.com`. Leave it empty if the account is your own.
5. For a new destination, give it a **Name** and choose its **Events**.
6. Choose **Create the room and add this destination**, or **Create the room
   and use it** for a destination that you change.
7. Accept the invitation in your Matrix client, and choose **Send a test** on
   the destination's line.

Axis creates a private room without encryption, with the topic "Notices
from Axis", and invites the person. The person gets the same power in the
room as the account, so that they can rename it and invite others. If the
homeserver turns on encryption for every new room by its own setting, Axis
says so, names the room, and does not use it. Leave or remove that room in
your Matrix client, and choose a room without encryption.

#### How long a sign-in lasts

Axis keeps the token of a sign-in in its memory, for you alone, until you
choose or create a room. Axis saves nothing before then. A sign-in ends when
any of the following happens:

- You do not use it for 15 minutes.
- You sign in again: the newer sign-in takes its place.
- You choose **Sign out and start again**.
- Axis stops.

When a sign-in ends without a room, Axis logs out the session that its sign-in
made, so that the token no longer works. Axis does not log out a token that
you typed, or a session left when Axis stopped: remove such a session in your
Matrix client if you no longer need it. When you choose another room by
signing in again, the destination's earlier token is not logged out either.

#### Type the room id and the token

On the form of a destination, you can type what the sign-in finds. The
account must have joined the room already: from the form, Axis does not join
a room or accept an invitation.

1. For **Address**, enter the homeserver's address, such as
   `https://matrix.example.com`. Axis does not read `.well-known`, so use
   the address that your Matrix client shows as the homeserver.
2. For **Room**, enter the room id. A room id begins with `!`, such as
   `!abc123:example.com`. Newer room versions have no `:server` part: an id
   can be `!` and a hash. A room alias, which begins with `#`, is not taken.
3. For **Token**, enter the account's access token. Axis sends it after
   "Bearer ".

In Element, the room id is under the room's settings, **Advanced**. This is
written from memory and not tried; other clients differ.

Run against a real homeserver (Synapse 1.165.0): a test, a notice that
appeared and an import that finished arrived in a room without encryption,
whose id has no `:server` part. Signing in with a password, the list of
rooms, the directory search and creating a room with a person invited were
run against the same homeserver. Joining a room from an invitation, signing
in with a token and a homeserver without password sign-in were not: they are
tested with a stand-in. The rest of this part is written from the Matrix
specification, version 1.19.

If you type a room id by hand, the account does not need to be in the room
beforehand. When the homeserver answers the first message with 403, Axis asks
the homeserver once to let the account join the room, and then sends the
message again. This works for a room that the account can join, such as a
public room. For an invite-only room, invite the account first. If the account
cannot join, Axis gives up on that event for that destination and the answer
says "the account is not in the room and could not join it". The token is not
the cause: a refused token is answered 401.

## Settings for every destination

On the **Notices** page, the card **For every destination** has two
settings.

**Address of this Axis, for links** is the address you open Axis at, such as
`https://axis.example.com`. With it, a notice sent to Discord, ntfy, Gotify
or Matrix ends with a link to its page. Everyone who reads a notice sees the
address, so it must not hold a user name or a password. It must have no `?`
or `#`, and after the host it may have only letters, digits, `-`, `.`, `_`,
`~` and `/`, such as `https://example.com/axis`. If it is set and is not
such an address, the plugin does not start, and the page says what is wrong
with it. Check it with care: a wrong address keeps the plugin from starting,
and nothing is sent until you correct it.

**Seconds each may take** is how long each destination may take to answer:
15 unless you change it, and at most 25. The destinations are sent to one
after another.

## Know what you hear of

The plugin tells your destinations about notices in two events:

- **Something needs your attention** is sent when a notice appears under
  **Needs attention**, and again when its level rises.
- **Something no longer needs your attention** is sent when a notice has
  stayed gone for five minutes.

Some things to know about when these come:

- A notice that flaps tells you at most one pair each time it stays away for
  five minutes.
- A notice has its own wait before it counts, such as 10 minutes for a disk
  that is offline. The notice reaches a destination after that wait, then up
  to about a minute more.
- A number that grows, a level that drops and a new sentence send nothing.
- Axis tells a notice only when it could read every source of notices. A
  notice whose source cannot tell yet, such as a disk that Axis has not
  checked since it started, is not gone.
- After a start, Axis does not tell that a notice told earlier has ended
  until it has run for an hour. A notice that ended while Axis was stopped
  is told ended up to an hour after the start.
- While plugins are off, or while Axis has lost its database lock, nothing
  is sent. A notice that stood meanwhile is told when sending is on again.
- When you add a destination, Axis does not send it the notices that stand
  already. It hears of what comes after.
- Dismissing a notice changes nothing of this. A dismissal belongs to you and
  to the bell ([See what needs your attention](19-see-what-needs-your-attention.md)).
  Everyone who hears of a notice hears when it ends.

## Switch a destination off

To quiet a destination for a while without losing what you set up, choose
**Switch off** on its line. Axis keeps its address, its token and its events,
and sends nothing to it. Its line says "Off since", the time and who switched
it off, in place of what it last answered.

What happens while a destination is off is not sent to it later. Axis does not
queue it. When you choose **Switch on**, the destination gets only what
happens from then on. The events that Axis held back for it, to send them as
one summary (see [Group repeated events](#group-repeated-events)), are dropped
when you switch it off.

The other destinations are not affected. **Send a test** still works on a
destination that is off, and its answer says that the destination is off. The
plugin's own **Send a test event** leaves it out, and says so. Each switch
writes a line in the audit log, such as "notices switched off".

If you remove a destination that is off, the next one that you add in its
place is on.

## Send a test

Choose **Send a test** on a destination's line. Axis sends a made-up
notice to that destination alone (a disk named "Example disk" that is
offline; its link opens the Notices page), and shows what the destination
answered
above the table and in the table's column **Last answer**, such as
"The server answered 200, 3 minutes ago, a test". The button is there only
while **Webhook notifier** is on.

Each destination in use gets the test, one after another, and each may take
**Seconds each may take**. With several destinations that do not answer, the
test can take up to about two minutes. If a reverse proxy in front of Axis
waits less, such as 60 seconds, your browser shows an error page meanwhile,
and the test still runs to its end.

On the plugin's own page, **Send a test event** sends to every destination in
use.

## What is sent

For **Something needs your attention**, the line is the level and the
sentence of the notice, such as "Not working: The disk Attic has been offline
for 10 minutes.", and then the link to its page when you set **Address of
this Axis, for links**.

For **Something no longer needs your attention**, the line says why the
notice ended, in one sentence that names what the notice was about, and then
the link in the same way:

```text
Resolved: The worker attic-gpu is back, after 25 minutes of silence. https://axis.example.com/workers
```

Axis works out the reason when it finds that the notice has ended, from
what it can read at that moment. Some examples:

- "The disk Attic is online again, after 25 minutes offline."
- "The download client Harbor works again, after 40 minutes down."
- "The indexer Gull was deleted."
- "No import is blocked or partly done now, down from 3."
- "Axis no longer checks whether the disk Attic is offline: its module is
  switched off."

How long the problem lasted is in the sentence only where the notice itself
said how long, such as a disk offline or a worker not heard from. Axis rounds
it down, and it can be up to a minute shorter than the problem was, never
longer. It is left out when the problem lasted less than a minute, or when
Axis does not know when it began. A notice that counted things says how many
there were, such as "down from 3". When Axis cannot tell which of several
causes ended a notice, the reason says what is true for all of them, such as
"Axis no longer counts the disk Attic as offline for 10 minutes or more."

When the reason cannot name what the notice was about, the line goes on with
"Earlier:" and what the notice said:

```text
Resolved: The disk was removed from Axis. Earlier: The disk Attic has been offline for 25 minutes. https://axis.example.com/storage/volumes/3
```

This happens when Axis can no longer tell the thing's name, such as a disk
that was removed after an earlier version of Axis told its notice, and for a
kind of notice that this version of Axis does not know, whose reason is "This
no longer applies." In the rare case that Axis could not read the
notices that were ending, the line is "No longer needs attention: ", the
sentence, and the link.

The line is the same on ntfy, Gotify, Discord and Matrix. A JSON destination
gets the reason in the field `reason`, and in the field `reason_stands_alone`
whether it names what the notice was about (`true` or `false`). A script gets
them in `AXIS_REASON` and `AXIS_REASON_STANDS_ALONE`. A title that has
`@everyone` in it calls nobody.

The sentences name your disks, titles and hosts, so these names reach the
service you send to. Send them only to a service that you trust with them. A
JSON destination gets all the fields of the event.

### A grab, a download or an import

A line about a title's grab, download or import names the one thing it is
about, says why when something went wrong, and links to the page where you
can act on it:

```text
Download failed: The Lantern Keepers (2031) S05E03, The.Lantern.Keepers.S05E03.1080p.WEB-DL-GRP. The posting is incomplete on the Usenet servers: too many of its parts are missing, so it cannot be completed. Axis puts the release on the blocklist and looks for another one. https://axis.example.com/series/3/releases?episode=83
```

The line has these parts, in this order:

1. What happened, such as "Download failed".
2. The title and its year. For a series, the episodes, such as `S05E03`, or
   `S05` for a whole season. For a book, its authors follow the title.
3. For a grab or a download, the name of the release.
4. Why, when the event has a reason.
5. For a failed download, what Axis does about it.
6. The link, when you set **Address of this Axis, for links**.

What Axis does about a failed download depends on who chose the release:

| The release | What the line says |
| --- | --- |
| Axis chose it | "Axis puts the release on the blocklist and looks for another one." |
| A person chose it | "Axis puts the release on the blocklist. It was chosen by hand, so Axis does not look for another: choose one in a manual search." |
| A YouTube video that Axis chose | "Axis looks for another release." |

A fake release, whose download held a program, is not a failed download:
Axis blocks it and searches again by itself, as "Fake releases" in
*Imports, leftovers and your own cleanup jobs* describes. It raises no
notice under **Needs attention**. A destination hears of it only
if you choose the event `grab.failed`, whose reason is `fake` and whose line
names the program, or `import.dismissed`, whose reason is `fake_release`.
Both link to the title's page.

The link opens the page where you can act on the event:

| Event | The link opens |
| --- | --- |
| A grab or a download of one episode | the releases of that episode |
| A grab or a download of a season | the releases of that season |
| An import of a series | the series, at its season |
| A grab, a download or an import of a movie | the movie |
| A grab, a download or an import of a book | the book |
| An import that needs a person, or that waits | the import |

Axis says why a download failed in plain words, and leaves out the links to
the download client's help. The **Downloads** page shows the same words.
Some of what SABnzbd says, and what Axis says instead:

| SABnzbd says | Axis says |
| --- | --- |
| "Aborted, cannot be completed - https://sabnzbd.org/not-complete" | "The posting is incomplete on the Usenet servers: too many of its parts are missing, so it cannot be completed." |
| "Repair failed, not enough repair blocks (187 short)" | "It could not be repaired: it is 187 repair blocks short." |
| "Unpacking failed, archive requires a password" | "It could not be unpacked: its archive asks for a password." |
| "Unpacking failed, write error or disk is full?" | "It could not be unpacked: the download client could not write its files, and its disk may be full." |
| "Duplicate NZB" | "The download client refused it as a duplicate of a download it had." |

A reason that Axis does not know is kept as the client gave it, without its
web addresses. A JSON destination gets the kind of reason in the field
`failure`, such as `incomplete` ([Plugin events](PLUGIN-EVENTS.md#why-a-download-failed)).

## Group repeated events

When Axis works on a title on its own, it can make many events in a row,
such as a failed download for each of 14 episodes. By default, a destination
gets the first of them at once, and the rest as one summary.

Each destination has three settings for this, on its form:

| Setting | Values | Default |
| --- | --- | --- |
| **Group repeated events** | **By title** or **Off** | **By title** |
| **Quiet time, in minutes** | 1 to 120 | 5 |
| **Longest wait, in minutes** | 1 to 1440 | 30 |

A destination that you added before this version of Axis groups by title
too: the upgrade sets **By title** for every destination that has an
address. Choose **Off** to have every event sent at once, as before. The
destinations' table says which a destination does, under its events.

### How events are grouped

With **By title**, Axis groups the events of each title's grabs, downloads
and imports (`grab.*`, `download.*`, `import.*` and `file.linked`) that Axis
made on its own:

1. The first event of a kind for a title, such as the first failed download
   of a series, is sent at once.
2. The next events of that kind for that title are held back. The plugin's
   own page shows each of them as "Held back, to be sent with the others of
   its kind for the title."
3. Axis sends what it held as one summary when no event of that kind came
   for the title for the quiet time, or at the longest wait after the first
   event it held, whichever comes first. Axis looks about every 30 seconds,
   so a summary can come up to about 30 seconds after that.
4. While the title stays busy, the events that come after the summary are
   held again. Once the title has been quiet for the quiet time, the next
   event is sent at once again.

For example, when you add a series, Axis searches for all of its episodes on
its own, so the events of those searches are grouped. You get the first
failed download of the series at once, so you know that the search started,
and the rest as summaries. When you add a movie, its first search is yours:
see [What is never held](#what-is-never-held).

Each destination groups on its own, and so does each kind of event: the
failed downloads and the finished imports of one title come in separate
summaries.

What Axis holds is kept in the database, so it is sent after a restart too.
A destination holds back the events of at most 100 titles and kinds at a
time; after that, a new title's events are sent at once. When you set a
destination to **Off**, Axis sends what it held at its next look. When you
remove a destination, what it held is dropped, and the log says how many
events were dropped.

### What a summary says

A summary is one line:

```text
The Lantern Keepers (2031): 2 more downloads failed for 2 episodes in the last 6 minutes (1 incomplete on Usenet, 1 could not be repaired). Axis put them on the blocklist and is looking for other releases. Episodes: S05E02 and S05E03. 9 episodes still have no file. https://axis.example.com/series/3?season=5
```

```text
The Lantern Keepers (2031): 6 more episodes were imported in the last 15 minutes. Episodes: S02E03-E04, S02E05-E06 and S02E07-E08. https://axis.example.com/series/3?season=2
```

It says "more" because the first event of the kind was sent on its own. The
summary has these parts:

- The title, how many more events of the kind came, how many different
  episodes they were for, and over how long, counted from the first event
  that was held. An episode counts once, however many downloads of it
  failed: 74 failed downloads of 10 episodes read "74 more downloads failed
  for 10 episodes". A season pack counts as the episodes of its season. When
  Axis cannot tell how many episodes there are, the summary leaves out "for
  N episodes" instead of giving a number that could be wrong.
- For failed downloads, how many failed for each reason.
- What Axis does about them, when each event said so.
- The episodes, at most 10, then how many more. When there are more than
  Axis keeps for a summary (200), it says "and more than N more" instead of
  a number.
- For failed downloads of a series, how many of its aired, monitored
  episodes still have no file.
- The link to the title's page, at the season when all were of one season.

A summary that stands for one event is that event's own line, as it would
have been sent at once.

### What is never held

These are always sent at once, each on its own:

- What a person asked for:
  - A release that a person chose, such as with **Grab this one** or **Grab
    it anyway**, or a YouTube video that a person picked.
  - A release of a manual search, and of **Search now** of a movie, of one
    episode or of a book. **Search now** of a season or of a whole series is work that
    Axis does on many episodes, so its events are grouped.
  - A release of the search that Axis makes when a person adds a movie, for
    15 minutes after the movie was added. A movie added for a request of the
    request portal counts too. This applies to movies only: the searches
    that Axis makes when you add a series or a book are grouped, even right
    after you add it.
  - An import that a person asked for, allowed with **Import anyway**, or
    whose files a person assigned.
- **Something needs your attention** and **Something no longer needs your
  attention**.
- **An import needs a person** (`import.needs-review`), and an import that
  took some of the files only (`import.partial`), which waits for a person
  too.
- **Send a test**.

The plugin **Quiet hours** holds back automatic grabs and conversions at the
hours you set. It does not hold back notices, and grouping does not depend on
it.

### A summary on a JSON destination

A JSON destination gets a summary as one event named `summary`. A single
event keeps its fields as before. The summary's `id` is `group-` and the id
of the first event it holds, and its `attempt` counts the tries of the
summary:

```json
{"event":"summary","id":"group-1042","time":1965000420,"attempt":1,"test":false,"fields":{"summary_of":"download.failed","title":"The Lantern Keepers","title_id":"7","title_kind":"series","year":"2031","count":"2","first":"1965000060","last":"1965000120","failures":"incomplete=1,repair=1","episodes":"S05E02, S05E03","episode_count":"2","season":"5","missing":"9","link":"/series/3?season=5","text":"The Lantern Keepers (2031): 2 more downloads failed for 2 episodes in the last 6 minutes (1 incomplete on Usenet, 1 could not be repaired). Axis put them on the blocklist and is looking for other releases. Episodes: S05E02 and S05E03. 9 episodes still have no file."}}
```

| Field | What it is |
| --- | --- |
| `summary_of` | the event that the summary stands for, such as `download.failed` |
| `title`, `title_id`, `title_kind`, `year` | the title |
| `count` | how many events it stands for |
| `first`, `last` | when the first and the last of them came, in seconds since 1970 |
| `failures` | for `download.failed`, how many of each kind of reason, such as `incomplete=13,repair=1` |
| `episodes`, `episode_count` | the episodes, and how many different episodes they are (an episode counts once, however many events name it), when Axis can tell; `episode_count` is left out when it cannot |
| `season` | the season, when all were of one |
| `missing` | for a series, how many aired, monitored episodes still have no file |
| `link` | the title's page in Axis, a path |
| `text` | the line that the other services get, without the link |

A field that has no value is left out. Every value is text. A summary of one
event is that event, with its own name and fields.

## When a service does not answer

Axis tries again after 10 seconds, 40 seconds and so on, six times in about
an hour. An answer that will not change, such as 401, 403 or 404, ends it at
once for that destination. A redirect is not followed, so that the token goes
nowhere else.

Each destination is tracked on its own. When one takes an event and another
does not answer, only the other is sent it again. A destination that gave the
event up, such as one that answered 404, is not sent it again either. The
**Last answer** column shows the last answer of each destination,
and the plugin's own page shows what each answered to an event, such as
"Phone: The server answered 200. Chat: The server answered 404, given up.",
and at a later try "Chat: Given up at an earlier attempt, when the server
answered 404."

When an event is given up and you choose **Deliver again** on the plugin's
page, it goes to every destination that did not take it, those that gave it
up included. If a destination gave it up because its address or token was
wrong, correct that first.

A destination that is down delays the later events of the same item to the
other destinations by up to about an hour. This is a known limit for 1.0.
Axis delivers the events of one thing, such as one download or one notice,
in order. While an event waits to be tried again for a destination that is
down, the later events of the same thing wait too, for every destination,
until Axis gives the first up. For example, your phone hears of failed
downloads, and a server that is down hears of started ones. When a download
starts and then fails, your phone hears of the failure only after Axis has
given up telling the server of the start. In the same way, the end of a
notice can reach your phone an hour late.

Each try of a destination that does not answer also takes up to **Seconds
each may take**, and the plugin works on two events at a time. So when many
events come at once, such as the imports of a season, the other destinations
can hear of them minutes late. Remove or correct a destination that stays
down.

A notice can come twice, if Axis was stopped right after it was sent.

## Use the plugin's own page

**Webhook notifier**'s own page, under **System**, **General**, **Plugins**,
shows the same settings in five groups, **Destination 1** to
**Destination 5**, and keeps working. Each setting there has the label of
the Notices page with "Destination N: " before it. The labels are **Name**,
**Service**, **Address**, **Room**, **Token**, **Header the token is sent
in**, **Events**, **Group repeated events**, **Quiet time, in minutes** and
**Longest wait, in minutes**, then **Seconds each may take** and **Address
of this Axis, for links**. A destination is in use while it has an address.

Change a destination on one page at a time, **Notices** or **Plugins**, not
both. A form of one page that you opened before a change on the other is not
refused, and it can save over the change. Reload the page you work on after
you change something on the other.

Axis writes down only the events that some destination chose, and the others
cost nothing. A destination without an address is sent nothing, but the
events chosen for it are still written down, so clear its **Events** when
you stop using it, or remove it on the Notices page.

## What can go wrong

| What you see | Why |
| --- | --- |
| "Plugins are off in this Axis, and notices outside Axis are sent by a plugin." | Set `AXIS_PLUGINS_ENABLED=true` where Axis runs, and start Axis again. |
| "Webhook notifier is off. Nothing is sent until you switch it on." | Open **Webhook notifier** and switch it on. |
| "Webhook notifier's file is not the one that was approved." | Approve it again on its page. |
| "Webhook notifier did not start:" and a reason | The reason names the destination or the setting to correct. A wrong **Address of this Axis, for links** is one such reason. |
| "The room must be a room id, which begins with !" | A Matrix room is a room id, not an alias that begins with `#`. |
| "A Matrix destination needs an access token." | Type the account's access token. |
| "The address must begin with https:// or http://." | Correct the address. |
| "The server answered 401." or 403 | The token is wrong, or is sent in the wrong header. For Matrix, only 401 means the token is wrong: see the next row for 403. |
| "The homeserver answered 403: the account is not in the room and could not join it" | The account is not in the room, and the homeserver did not let it join. Invite the account, or choose a room it can join. It can also mean that the account may not write in the room. |
| "The server answered 404." | The address is wrong. For Gotify, it ends in `/message`. |
| "The server answered 301." or 302 | The address redirects. Use the one it leads to. |
| A certificate that cannot be verified | Use an address with a certificate that the system trusts. Axis does not skip the check. |
| "This destination was changed or removed in the meantime" | You opened the form before the change. Open it again from the list. |
| "The homeserver refused the user name or the password (it answered 403)." | Check them. The user name can be the name alone, such as `axis`, or the whole Matrix id. |
| "This homeserver does not take a password from Axis" | The homeserver signs in another way, such as single sign-on. Use an access token from your Matrix client, under **Or use an access token**. |
| "Axis found no Matrix homeserver at this address" | Use the address that your Matrix client shows as the homeserver. It can differ from the server name in your Matrix id. |
| "The room is encrypted, and Axis sends plain text." | Choose another room, or create one. |
| "Your sign-in to Matrix has ended" | It was not used for 15 minutes, you signed in again since, or Axis started again. Sign in again. |
| "The homeserver no longer takes the access token (it answered 401). Sign in again." | The session was logged out, such as in your Matrix client. Sign in again. |
| "The homeserver asks Axis to wait (it answered 429)." | Wait a minute, and try again. |
| Nothing comes | No event is chosen under **Events**, or the destination's line says "Off since". Choose **Switch on**. A test is sent whatever is chosen. |
| A test answers "This destination is off, so only this test was sent." | The destination is switched off. Choose **Switch on** to send it events again. |
| Only the first failed download of a title comes, and the rest later | **Group repeated events** is **By title**. The rest come as one summary after the quiet time, or at the longest wait. Choose **Off** to have each sent at once. |
| "The quiet time must be a whole number of minutes from 1 to 120." | Type a whole number of minutes from 1 to 120. |
| "The longest wait must be a whole number of minutes from 1 to 1440." | Type a whole number of minutes from 1 to 1440. |
| "Axis is busy. Try again in a few seconds." | Many pages or tests were in progress. Wait and try again. |

## Verified

- The four kinds, the token's header, redirects, refusals, errors, slow and
  endless answers, a certificate that is not trusted, several destinations
  with their own events, an event tried again for the destination that did
  not take it, **Deliver again** after a destination gave an event up, and
  the checks of **Address of this Axis, for links** are covered by the test
  suite with a local server (`tests/test-plugin-builtins.c`). The Notices
  page, its checks and its forms are covered in the same way
  (`tests/test-web-notify.c`).
- Switching a destination off and on is covered by the same two test
  programs: an event sent to the destination that is on and not to the one
  that is off, only later events after it is switched on, held events
  dropped, a test that says the destination is off, the audit lines, a
  person who is not an administrator, a post without the token, and a
  destination removed or replaced while it is off. It was not tried against a
  real server.
- The Matrix sign-in is covered by the test suite with a stand-in
  homeserver (`tests/test-web-notify-matrix.c`): a password and a token, a
  wrong password, a homeserver without password sign-in, the list of rooms
  with names, aliases, ids, invitations, encrypted rooms and more rooms than
  are listed, a room created with a person invited, the directory search,
  what a homeserver answers that holds markup or is too long, the password
  and the token kept out of every page, address and log line, a sign-in that
  ended, a destination changed meanwhile, and a person who is not an
  administrator. A fuzz target reads what a homeserver answers
  (`tests/fuzz/fuzz-matrix-parse.c`).
- Run against real servers on 2026-12-09, from an Axis that manages a real
  library: ntfy 2.38.4 and Gotify 3.2.0 in containers, and a Matrix
  homeserver (Synapse 1.165.0). Each got a test from the Notices page, a
  notice that appeared (a conversion run paused by a person) within 15
  seconds, the notice that it no longer needed attention five minutes after
  the run was resumed, and an import that finished.
- The Notices page was looked at in a browser at 390 and 1280 pixels.
- The groups of events on a destination's form, the first box of each
  group, and the numbers in their headings are covered by the test suite
  (`tests/test-web-notify.c`), and were looked at in the demo instance in
  Chrome at 390 and 1440 pixels. They have not been used on a real
  installation.
- Run against the real Discord, with a webhook of a real server: a test and
  a notice that appeared (a conversion run paused by a person) arrived in
  the channel, each with its link.
- The Matrix sign-in was run against the same homeserver on 2026-12-09:
  signing in with a password, the list of the account's rooms, the directory
  search, and a room created with a person invited, which became a
  destination and took a test. Neither the password nor the token was in any
  page that came back.
- The lines of a failed download, a grab and an import, their links, and
  grouping by title are covered by the test suite with a local server and
  the tests' own clock (`tests/test-plugin-builtins.c`): the first event at
  once and the next ones held, a summary after the quiet time and at the
  longest wait, a summary of one event, **Off**, a restart, what a person
  asked for, what is never held, a series' imports, the count of distinct episodes (runs, season packs and a summary that was written before the count existed), and the JSON summary.
  The plain words for the clients' reasons are covered by
  `tests/test-download-words.c` and a fuzz target
  (`tests/fuzz/fuzz-download-sabnzbd.c`), the fields that each event carries
  by `tests/test-plugin-events.c`, the form's three settings by
  `tests/test-web-notify.c`, and the upgrade's default by
  `tests/test-db-migrate.c`. Grouping has not been run against a real
  service or a real library yet.
- Not run: a restart with a notice standing, ntfy or Gotify on a phone, and,
  against a real homeserver, joining a room from an invitation, signing in
  with a token, and a homeserver without password sign-in.
