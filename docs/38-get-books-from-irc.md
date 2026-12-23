# Get books from IRC

This page shows you how to let Axis ask a channel of an IRC network for your
books. In such a channel, a search bot answers a question with a list of
files, and the bots of the channel's members give the files. Axis asks the
search bot, reads the list, chooses the best release as from any other
source, and fetches the file from a member's bot that has it. The page also
shows you how to read what Axis is doing there, and what to do when it stops.
The example book is "The Saltmere Ledger" by Ann Example. Allow about
10 minutes, and a few more for the first answer.

IRC is a direct source that is built into Axis. It's off, and has no
nickname, until you set one and switch it on. Your indexers, your download
clients and your other direct sources work as before.

> **Caution:** Everyone in the channel can see the nickname and each title
> that Axis asks for. Others in the channel may see your internet address, or a
> part of it. The bot that gives a file always sees it. The files come from
> strangers, unencrypted. The channel's operators set its rules, and have banned
> programs that searched too much. What the law where you live allows you to
> take from the channel is yours to answer for. Axis doesn't decide it for you.

IRC gives ebooks only. Movies and TV have no such source.

## Before you begin

You need:

- An administrator account. Only administrators see **Book sources**.
- The Books module switched on, a library folder for Books, and a book in
  **Books**. See [Find and download a book](29-find-and-download-a-book.md).
- A disk that Axis can write to. Axis receives a file in its own work folder,
  `.axis-work`: on the disk of a library folder of the kind **Downloads**, or,
  when you have none, on the disk of the library folder that the book is filed
  in. See [Add disks and library folders](02-add-disks-and-library-folders.md).
- **Read-only storage** switched off in **Settings**.
- A nickname that you use nowhere else.

Before you switch it on, stop any other program of yours that uses the same
channel. Two programs at one address ask twice as much, and the network can
take the second for a copy of the first.

You don't need to open a port. Axis makes every connection itself, and
listens for none.

## Set up IRC

1. Open **Media**, then **Books**, then **Book sources**.
2. In the **IRC** card, read what it says, and follow the link to the
   network's rules.
3. Enter a **Nickname** of 3 to 24 letters, digits, `-` and `_`. Don't use
   your real name. Axis keeps the nickname and never makes one up, because the
   operators dislike names that a program draws.
4. Leave **Network**, **Channel** and **Search bot** empty to use the ones
   that the fields show, and leave **List bot** empty.
5. Select **Save the settings**, then **Switch IRC on**.

   The card says "Switched on by" your name, and when. Axis doesn't connect
   yet, because it has nothing to ask.

6. Select **Try the connection**.

   Axis connects, joins the channel, reads its topic and leaves. It writes
   nothing in the channel. The card follows the visit by itself. Axis connects
   once a minute at most, so when it was there a moment ago, the card says at
   what time it connects.

7. If the card says that a server has a certificate that Axis doesn't know,
   see [Trust a server](#trust-a-server).
8. Read **The channel's topic, with its rules** on the card. If the channel's
   rules don't permit what you plan, switch IRC off.

## Ask for a book

1. Open the page of a book that is **Wanted**, such as "The Saltmere
   Ledger", and select **Manual search**.

   The releases of your indexers and other direct sources are listed at
   once. Above them is IRC's part: "IRC: waiting for its turn. Axis writes in
   the channel once a minute at most."

2. Wait. The part follows the search by itself. It says when the channel was
   asked, and when the list comes, IRC's releases join the list, each with how
   many bots have it, such as **IRC, 2 bots**. If your browser runs no scripts,
   reload the page. When the channel isn't asked, the part says why, and stops
   following.
3. Grab one, as from any source.

   **Activity**, then **Downloads**, lists it under **Direct sources**, and
   says which bot was asked, and when. A bot may keep a request in its queue
   for a while. Axis waits up to two hours for one that has answered.

Axis then checks the file and imports it as any download. See
[How Axis checks and files a book](29-find-and-download-a-book.md#how-axis-checks-and-files-a-book).

For the books that you don't search for by hand, the scheduler asks the
channel only when your other sources answered and had no release that the
book's format profile accepts. It doesn't ask at once: Axis goes to the
channel when five such books wait, or when one has waited for an hour. Until
then, the book's history says "IRC not asked", and why.

## What Axis does in the channel, and what it doesn't

| Axis does | Axis doesn't |
| --- | --- |
| Joins the channel only while it has something to ask or to fetch, and leaves when nothing waited for 10 minutes. | Stay in the channel all day. |
| Writes at most one message a minute, and at most 45 searches and 45 requests for files a day. | Let you set more. You can set fewer. |
| Leaves half of the day's searches for people. The scheduler asks only while fewer than half are used. With **Searches a day** set to 1, it asks for nothing by itself. | |
| Connects once a minute at most, also when Axis restarts again and again. | Connect at each restart. |
| Keeps each list for 30 days, and answers the same question from it. | Ask for one book twice in a day. |
| Says what it is when someone, or the network's server, asks its version. | Take another program's name, or answer anything else. |
| Stops when it's removed, banned or refused, until you select **Try the connection**. | Come back by itself, by another nickname, or by another way. |
| Connects only to a server whose certificate verifies, or that you have trusted. | Send anything to another one. |
| Connects to a member's bot only at a public address, only for the file that it asked for, and sends nothing on that connection. | Listen on a port, or open one at your router. |

A day begins at 00:00 UTC.

Axis takes the formats that the book's format profile accepts, such as EPUB,
MOBI, AZW3 and PDF. It leaves out archives, such as `.zip` and `.rar`, and
audiobooks.

## Trust a server

The servers of an IRC network often sign their own certificates, so that
nobody else vouches for them. When Axis meets such a server, it sends nothing,
closes the connection, and stops. **Needs attention** has a notice, and the
card shows the server's address, the name in its certificate, when the
certificate ends, and its SHA-256.

> **Caution:** Axis can't tell whether the server is genuine. Somebody
> between Axis and the network could be answering in its place. If the network
> publishes the SHA-256 of its servers' certificates, compare it first.

To connect to that server from now on, select **Trust this server**. Axis then
connects to a server that has exactly this certificate, and asks you about any
other.

A network has several servers, each with a certificate of its own, so Axis may
ask you a few times. It tries the servers that you trusted first. You can
trust 16. To stop trusting one, select **Remove** beside it under **Trusted
servers**. When you set another network, Axis forgets them all.

## Read the card

| On the card | What it tells you |
| --- | --- |
| **On**, **Off** | Whether Axis may go to the channel. |
| **On, and not asked now** | It's on, and Axis isn't asking for now. The card says why, and from when it asks again, or that it waits for you. |
| "Axis connects to the network at ..." | Axis was there less than a minute ago, and waits for the minute to end. |
| "In the channel since ..., as ..." | Axis is there, under that nickname, and how many requests are in hand. |
| "Not in the channel: nothing waits." | All is well, and there is nothing to do. |
| "Not in the channel. 2 searches and 1 file wait for the next visit." | Axis goes there by itself soon. |
| "Not in the channel. 2 searches and 0 files wait. ..." | The searches of today are used up, or the half of them that Axis uses by itself. The card says which searches wait, and until when. |
| **Use** | How many searches and files Axis asked for today, and the most. |
| **The last words to Axis** | What a bot or the network said last to Axis, and who said it. |
| **The last list** | How many lines the last list had, and how many of them Axis can use. |
| **The last file that a bot did not give** | Which bot, and why: it didn't answer, offered the file in a way that Axis doesn't take, or gave one that is no book. |

## What ends a stop

When an operator removes or bans Axis, or the network or the channel refuses
it, IRC stops. Nothing is sent, however long that takes. A notice says what
happened in Axis's own words, and the card has the operator's or the server's
own words too.

Those words often name Axis's nickname and your internet address, as a ban
does: `Closing Link: saltmere_reader[~axis@198.51.100.23] (G-lined)`. Axis keeps
them with the nickname as "Axis" and the address as `***`, and shows them only
on the card, which only administrators see. A book's page, its manual search,
its downloads and the notices say Axis's own sentence alone, such as "The
network put Axis out." A notice can leave your house when you
[get notices outside Axis](26-get-notices-outside-axis.md). Axis can't tell a
host name that the network made of your address from a server's name, so such a
name stays in the words on the card.

1. Read what the card says, and the channel's rules.
2. Ask the channel's operators whether Axis may come back.
3. If they permit it, select **Try the connection**. That ends the stop. If you opened the
   page before Axis was removed, it shows the reason first: read it, and then
   decide again.

Nothing else ends it: not another network, channel, search bot or nickname, not
switching IRC off and on, and not a restart of Axis. If the operators don't
permit it, switch IRC off.

Another stop, for a server that Axis doesn't know, ends when you trust the
server, or set another network. See [Trust a server](#trust-a-server).

## Switch IRC off

Select **Switch IRC off** on the card. Axis leaves the channel at once. A file
that is on its way is given up: its download fails, Axis searches for its book
again, and the release goes on no blocklist. Your nickname, your settings and
the servers that you trusted stay.

IRC is built in, so you can't remove it. While it's off, Axis holds no
connection and asks nothing.

## Troubleshooting

Nothing that fails at IRC ever puts a release on a book's blocklist: a bot
that gives a bad file, or none, says nothing about the files of the others.

| What you see | Why | What to do |
| --- | --- | --- |
| "Choose a nickname first." | IRC has no nickname. | Enter one, and save the settings. |
| "Axis's nickname is in use at the network, and so are its variants." | Someone else has it, or another program of yours is still there. | Stop the other program, or choose another nickname. Axis tries again by itself, or at once when you select **Try the connection**. |
| "The network gave Axis another nickname: the one set here belongs to someone else there." | The nickname is registered by another person, and the network renamed Axis. | Choose another nickname. |
| "The server at 192.0.2.7 has a certificate that Axis does not know. Nothing was sent." | The server signs its own certificate, or it isn't genuine. | See [Trust a server](#trust-a-server). |
| "Axis was removed from the channel ... Nothing is sent until you act." | An operator removed Axis. The card has the operator's words. | See [What ends a stop](#what-ends-a-stop). |
| "The network put Axis out: ..." | The network's server closed the connection with the words of a kill or a ban. The card shows the words, with Axis's nickname and your address taken out; other pages say only "The network put Axis out." | The same. |
| "Axis is banned from the channel" or "The network has banned Axis" | The same, for good. The ban may be meant for your address and not for you, such as the address of a VPN that others use too. | Ask the operators. Axis doesn't look for a way around a ban, and another nickname isn't one. |
| "The channel ... did not let Axis in: ..." | The channel refused Axis for a reason that Axis doesn't know. The card has the server's words. | Read them. Axis tries again after an hour, and stops after the third time in a row. |
| "The network sends Axis to another channel, ..., and not to ..." | The channel forwards those that it doesn't let in. Axis left the other channel at once, and stopped. | Ask the channel's operators. |
| "IRC was changed since you opened this page: ..." | Somebody else saved IRC's settings, or set another network, channel or search bot. | Look at what is set now, and save again what you want to change. |
| "Not reached since ..." | The network is down, or something blocks its port. | Nothing: Axis tries again by itself, less and less often. After an hour, there is a notice if a book waits. |
| "The outbound interface tun0 is down. Nothing is sent." | Axis is tied to a VPN that is down. | Bring the VPN up. |
| "The search bot did not answer the last three searches." | The search bot is away, or has another name now. | Axis asks again after a day. If the channel's topic names another search bot, enter it as **Search bot**, save the settings, and select **Try the connection**, which ends the wait. |
| "LanternServ offered a list for the last question, and Axis did not take it." | Someone other than the search bot sent a list. | If the topic names that nickname as a search bot, enter it as **List bot**. Otherwise, do nothing. |
| "IRC: the search bot found nothing on ..." | Nobody in the channel has the book, or it's listed under another title. | Nothing. After a day, **Ask the channel again** is there. The scheduler asks three times at most for one book. |
| "IRC: the search bot sent a list on ..., and it has no file that Axis can use." | The channel has the book only in archives, as an audiobook, or in lines that Axis can't read. | Nothing, as above. |
| "IRC: not asked. The 45 searches of today are used up." | Axis asked as much as it asks in a day. | Nothing. Axis asks from 00:00 UTC. |
| "IRC: not asked. Its title and its author make no question that the search bot could tell from another." | The book's title is too short or has too few letters that the search bot knows. | Search your other sources for it. |
| A download from IRC failed with "No bot is left to ask." | The bots that list the file gave none, a bad one, or no answer. | Nothing. Axis takes the next best release. A bot that failed isn't asked for a day. |
| A download failed with "None of the bots that list the file is in the channel" | The list is kept for 30 days, and its bots can be gone by then. | **Manual search**, then **Ask the channel again**. |
| "There is no disk to fetch the file to" | Axis has no disk to receive the file on. | Add a folder for Books under **Library folders**, on a disk that Axis can write to. |

**Needs attention** has a notice of IRC when it stopped until you act, and when
the network wasn't reached for an hour while a book waits. Each links to the
card, and goes when its cause does.

## What Axis doesn't do yet

- Axis takes no book from an archive.
- Axis can't register its nickname with the network, or give a password, so a
  channel that asks for either can't be used.
- Axis asks one channel of one network.
- Axis takes no file from a bot that asks Axis to listen for it (passive DCC).

## Verified

- Axis connected to the network once, on 2026-12-23: it trusted a server's
  certificate, joined the channel, read its topic, and left without a message.
  The topic asked people not to test scripts there, so no search and no file
  was tried with a real bot. How bots answer is taken from the standards of
  IRC and from the shape of real lists.
- The visit, the searches, the lists, the files, the stops and what ends them, a
  restart at each step, a clock that is put back, a database that is away when
  Axis is removed, and what Axis must not send are covered by the test suite
  with a made-up network on the test machine (`tests/test-books-irc.c`). So is
  that the words of a ban are kept without the nickname and the address, and
  that the manual search and the notice say Axis's own sentence.
- The card, trusting a server, two administrators at once, the manual search and
  the notices are covered with a real database
  (`tests/test-web-books-sources.c`).
- That nothing leaves while the outbound interface is down is covered by
  `tests/test-outbound.c`.
- Not tried in a browser.
