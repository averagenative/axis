# Let other people ask for titles

This page shows you how people who are not administrators ask Axis for a
movie, for seasons of a series or for a book, and how you, as an
administrator, approve or decline what they ask for. Allow about 15 minutes.

Books can be requested while the **Books** module is on, in Axis's own pages
and in the request portal. While the module is off, neither of them speaks of
books. Music can't be requested yet: neither of them speaks of albums. A
person who isn't an administrator can find the artists and albums that Axis
has stored with the search box while the **Music** module is on, and Axis
asks MusicBrainz nothing for them.

A request is a person, a title, and for a series a list of seasons. A person
never types anything into a request, and never chooses a library folder or a
quality profile. A request waits for an administrator, and while it waits
Axis adds nothing and searches for nothing.

If people already ask for titles in a request service such as Jellyseerr or
Overseerr, that service can keep deciding, and hand Axis what it approved
through the API: see [Hand Axis what a request service
approved](35-drive-axis-from-an-agent-or-script.md#hand-axis-what-a-request-service-approved).
Axis then uses the library folders and quality profiles of
[Set where approved titles go](#set-where-approved-titles-go-administrators).
An app of your own can be the window in which a person asks for a movie, a
series, a book or an album: see [Offer a window to ask for
titles](35-drive-axis-from-an-agent-or-script.md#offer-a-window-to-ask-for-titles).
It is the only way to ask for an album.

Requests work in two places. Inside Axis's own pages, a person with a
**User** account asks with a **Request** button, and still sees the other
pages of Axis. In the request portal, a separate small site, a person with a
**Requester** account can ask and can see nothing else. The request portal
is optional and had a security review, made by automated reviewers and not
by a person (the deployment guide, "The security review"). See
[Set up the request portal](#set-up-the-request-portal-administrators).

## Before you begin

- You need an administrator account to approve requests and to set limits.
- Each person who asks needs an account with the role **User**. See
  [Add and manage accounts](12-themes-and-accounts.md#add-and-manage-accounts-administrators).
- The **Requests** module must be on. It is on by default. To check, open
  **System**, then **General**, then **Modules**.
- To approve a movie request, Axis needs a library folder for movies and a
  quality profile. To approve a series request, it needs a library folder
  for TV. To approve a book request, it needs a library folder for books and a
  format profile. See [Add disks and library folders](02-add-disks-and-library-folders.md).
- For requests for books, the **Books** module must be on. It is off by
  default. See [Find and download a book](29-find-and-download-a-book.md).

## Set where approved titles go (administrators)

1. Open **Media**, then **Requests**.
2. In the **Defaults** card, choose a **Library folder for requested movies**
   and a **Quality profile for requested movies**. Do the same for series.
   While the **Books** module is on, choose a **Library folder for requested
   books** and a **Format profile for requested books** too. An import folder
   and a Calibre library are not in the list, because no book is filed there.
   While the **Music** module is on, the card also has a **Music folder for
   albums added through the API** and a **Format profile for albums added
   through the API**. An import folder is not in that list. Only an app that uses the API adds albums this way;
   nobody asks for one on these pages or on the portal.
3. Select **Save the defaults**. Axis shows "The defaults were saved."

Each approval starts with these choices, and you can change them for one
request. If you set no defaults, every approval asks you for the folder and
the profile, and no request is approved automatically.

## Ask for a movie (users)

1. Find the movie. Use the search box at the top of any page, or open the
   movie's page.
2. Read its state. Every title shows one:

   | State | What it means |
   | --- | --- |
   | **Can be requested** | Nobody asked for it, and it is not in the library. |
   | **Requested** | Someone asked, and the request waits for an administrator. |
   | **Approved** | An administrator approved it. Axis is looking for it, or looks for it when it is out. |
   | **Downloading** | Axis found it and is downloading it. |
   | **Partly available** | A series: some of its aired episodes are in the library. |
   | **Available** | It is in the library. |
   | **Declined** | An administrator declined the last request for it. You can ask again. |
   | **Closed to requests** | An administrator decided that nobody can ask for it. |

   On a card in search results and on **Discover**, a title that is in the
   library or being downloaded shows the state of the **Movies**, **TV** or
   **Books** page in place of **Available** or **Downloading**, for example **In
   library**: one mark, not two with the same meaning. The title's own page
   shows both.

3. Select **Request**. Axis shows "Requested. It waits for an administrator."

A movie that is not out yet is looked for only when it is out. By default,
that is the day it comes out to buy, rent or stream (see [Know when a movie
counts as released](04-find-and-download-a-movie.md#know-when-a-movie-counts-as-released)).
Once such a request is approved, it says when, for example "Approved: Axis
looks for it when it is released, expected 2031-05-17". If no date is known,
it says "Approved: Axis looks for it when it is released; no date is known
yet".

If someone asked for the same movie before you, Axis shows "It was requested
already: you now follow that request." Following a request counts nothing
against your limit, and the request is listed among your own.

## Ask for seasons of a series (users)

1. Open the series' page. The **Requests** table lists each season with its
   state.
2. Choose what to ask for: **The whole series**, **The first season**, **The
   latest season**, or **The seasons ticked below**. For the last choice, tick
   the seasons.
3. Select **Request**.

Axis turns your choice into a list of seasons at that moment. The whole
series is every season the series has then, without the specials. To ask for
the specials, tick **Specials**. A season that is announced later is not part
of an earlier request: ask for it when it exists.

Seasons that are in the library, or that someone asked for already, are left
out of your request. You follow the requests that hold them. You cannot ask
for a single episode.

## Ask for a book (users)

You can ask for a book while the **Books** module is on.

1. Find the book with the search box at the top of any page. Choose **Books**
   beside the box to look for books only. The result shows the author under
   the title, so that you can tell two books of the same name apart.
2. Select **Request** on the result, or open the book's page and select it
   there. On the pages **Series** and **Authors** of **Books**, each book of
   a series or an author that Axis follows has its own **Request** button.

You ask for one book at a time. You cannot ask for a whole series, for an
author, or for a certain edition or format: the administrator's format
profile decides which file Axis takes.

A result can say "Several books in one." or "A part of a book." You can ask
for it, but check first whether the book itself is listed too.

A book that is in the library, that was handed to another library
application, or that is in a Calibre library that Axis reads is
**Available**, and there is nothing to ask for.

A book that is not out yet says so once it is approved, for example
"Approved: Axis looks for it when it is out, expected in March 2031". Axis
says no more than the details provider knows: a year, a month or a day.

If you search for many books in a short time, Axis can say "Axis cannot look
up more books for you right now. Try again in 20 seconds." Books that Axis
looked up before are still shown, and you can search for movies and TV as
before. The service that knows the books answers a limited number of
questions, and everyone who uses this Axis shares them.

## See what became of your requests (users)

Open **Media**, then **Requests**. The page is called **My requests**.

- **What you can still ask for** shows what is left of your limits, for
  example "Movies: 2 of 5 left this week."
- **What you asked for** lists each request with its **Title**, **What** you
  asked for (a movie, seasons or a book), its **State** and when you asked.

A request that failed says why in one of three sentences:

| What you see | What it means |
| --- | --- |
| "The title could not be added." | An administrator has to look at it. |
| "A download failed. Axis is looking again." | Axis tries the next release by itself. |
| "A download finished and needs the administrator." | The download arrived, and an administrator must decide how to import it. |

An approved movie that is not out yet says when Axis looks for it, for
example "Approved: Axis looks for it when it is released, expected
2031-05-17". Nothing is wrong: Axis searches for it on that day by itself.

A request that reads **Removed from Axis** is closed: an administrator
removed the title after it was added. You can ask for the title again. The
closed request still counts against your limit for the window it was made in.

To take back a request that still waits, select **Withdraw**. Withdrawing
gives its count back. If other people follow the request, the first of them
takes it over if they have room in their limit. To stop following another
person's request, select **Stop following**.

You cannot change a request after you make it, and you cannot withdraw one
that was approved.

## Approve or decline a request (administrators)

1. Open **Media**, then **Requests**. The **Waiting for you** card lists the
   requests that wait, the oldest first. Each row shows who asked, what for
   (a movie, seasons or a book), how many other people asked for the same thing, how many aired
   episodes an approval looks for, and how often the title was declined
   before.
2. To approve, check the **Library folder** and the **Quality profile**, and
   select **Approve**. Axis adds the title and starts its search. For a
   series, Axis monitors the seasons of the request and changes no other
   season. For a series that Axis already has, the series keeps its own
   folder and profile.
3. To decline, enter a **Reason for declining** of at most 300 characters and
   select **Decline**. The person who asked sees the reason, and so does
   everyone who follows the request. Nobody else does.

### Requests for books

A book's row has a **Format profile** in place of the quality profile. When
you select **Approve**, Axis adds the book to **Books** and approves the
request in one step. If the book cannot be added, for example because you
chose a folder that was removed a moment ago, nothing is approved: the page
says why, and the request still waits. The search follows as for any book you
add: within 15 minutes, or when the book is out.

If Books has the book already, the row shows the library folder and the format
profile that the book has, and does not ask for others: an approval keeps them.

The row also names each possible issue with the book, so that you can decide:

| What the row says | What to do |
| --- | --- |
| "It looks like the same book as ..., which is in Books." | The details provider can list one book twice, or a translation as a book of its own. Open the link. If it is the same book, decline the request and say so in the reason. Two books can share a title and an author, so Axis does not decide this. The row says so too when the other record was removed from Books, was asked for, or was closed to requests. |
| "Axis could not read its details, so it cannot tell whether Books has it already." | The details provider did not answer, or the person had used their part of the look-ups. Axis tries again when you open the page: load the page again after some seconds, and the row says what Axis found. You can also approve or decline without the details. |
| "It holds several books in one." | An omnibus or a box set. Decline it if you want the books one by one. |
| "It is a part of a book, not a whole one." | Look for the whole book, and decline this one. |
| "Its author is not known, ..." | Axis matches a file by its author and title, so it is likely to find nothing. Axis compares such a book with your other books by the title alone, so the row can name a book by someone else. |
| "It was removed from Books before." | You or another administrator removed it. |
| "Books has it and does not look for it: ..." | An approval switches **Monitored** on again on the book's page. A book with no library folder gets the one you choose. |
| "Its editions are in French, which the format profile for requested books does not take." | Choose a format profile that takes the language, or Axis finds nothing. |

A book with an issue from the first seven rows always needs your approval,
even when the person's requests are approved automatically. The person who
asked reads only that the request waits for approval.

When you select **Approve**, Axis looks once more for a book that is the same.
If it finds one that the page did not name, it adds nothing and shows the
request again with "Not approved yet: it looks like the same book as another,
which this page now names." Open the link in the row. To add the book all the
same, select **Approve** again.

### While the Books module is off

If you switch the **Books** module off, nobody can ask for a book, and the
people who asked do not see their requests for books, in Axis's own pages or
in the request portal. The portal shows no **Books** tab. You still see them on
the **Requests** page. You can decline one, and the person reads your reason
when Books is on again. You cannot approve one until then. No request is
lost: when you switch Books on, everything is as it was.

### Close a title to requests

To stop requests for a title for good, tick **Do not ask again: close the
title to requests** when you decline, or select **Close the title to
requests** on the row. The **Closed to requests** card lists the closed
titles. Select **Open to requests again** to undo it.

When two administrators decide the same request at the same moment, one
decision counts. The other administrator sees "The request was already
decided."

## Try again when a title could not be added (administrators)

This is for movies and series. A book is added with its approval, or nothing
is approved (see [Requests for books](#requests-for-books)).

An approved request stays approved when Axis cannot add its title, for
example because the library folder was removed or its disk is offline. The
row in the **Decided** card shows the reason and a **Try adding it again**
button.

1. Choose another **Library folder** or **Quality profile** if the reason
   says that one is missing.
2. Select **Try adding it again**. Axis shows "The title was added and its
   search started."

Axis never removes what an approval added, even when the approval fails part
of the way. A series request can fail after Axis added the series and
monitored some of its seasons, for example when a season that the request
lists is no longer in the series' details. The series then stays in **TV**
with those seasons monitored, and **Try adding it again** monitors the rest.

**Try adding it again** is offered only while the title was never added. Once
the title is in Axis, what you change on its own page (for example a season
you stop monitoring) stays as you left it.

## Set limits and automatic approval for a person (administrators)

1. Open **Media**, then **Requests**. In the **Defaults** card, select
   **People: automatic approval and limits**. Or open **System**, then
   **Users**, and select **Request limits** on the person's row.
2. On the person's row, set any of the following and select **Save**:

   - **Movies a week**, **Seasons a week** and, while the **Books** module is
     on, **Books a week**: how many the person may ask for. The heading says a day or a month when you chose that window. Leave
     a field empty to use the limit for everyone, which the empty field
     shows. Enter 0 so that the person cannot ask for that kind.
   - **Approve automatically**, once for each kind. They are off for a new
     account unless you change that (see the next procedure).
     With a switch on, that person's requests of that kind are approved when
     they are made, with the default folder and profile.

   Administrators have no row, because they add titles directly and are not
   limited.

An automatic approval is bounded. The person's limit still applies. A series
request that lists more than three seasons waits for you. A request also
waits when no default folder and profile are set, or when one of them was
removed. A book with a possible issue always needs your approval: see
[Requests for books](#requests-for-books). The request's row says why it
waits.

When a switch is on and a default that it needs is missing, Axis says so in
three places, each with the link **Set the defaults** to the **Defaults**
card:

- On the person's row, for example "Automatic approval is on for this
  person, but the library folder for requested movies and the quality
  profile for requested movies are missing, so their movie requests wait for
  you."
- In the **New accounts** card, when a switch for new accounts is on, with
  "new accounts" in place of "this person".
- On the **User accounts** page, with the number of people whose requests
  wait for that reason. An administrator's account and a disabled account
  are not counted.

To have new accounts start with automatic approval, use the **New accounts**
card at the end of the same page:

1. Select **Approve movie requests automatically for new accounts**,
   **Approve series requests automatically for new accounts** and, while the
   **Books** module is on, **Approve book requests automatically for new
   accounts**, whichever you want, and select **Save**. The same settings are
   on the **Settings** page, under **Requests**.
2. Accounts that you create after that start with those switches on. Accounts
   that exist keep theirs: change those on their rows. Switching a setting
   off later does not switch anything off for an account made while it was
   on.

The bounds above apply as before: a default folder and profile are required, the person's limit applies, and a series request of more than the
most seasons approved automatically in one request still waits for you.

To change the limits for everyone, open **System**, then **General**, then
**Settings**, and find the **Requests** card:

| Setting | Default | What it does |
| --- | --- | --- |
| **A person's request limits count over** | A week, from Monday | The calendar window, in the server's local time. |
| **Movie requests for each person in that time** | 5 | A movie counts as one. |
| **Season requests for each person in that time** | 5 | Each season of a request counts as one. |
| **Book requests for each person in that time** | 5 | A book counts as one. |
| **Most seasons approved automatically in one request** | 3 | A longer request waits for you. |
| **Show people who asked for a title** | On | When off, only administrators and the person who asked see the name. |

A request that is declined keeps its count. A request that is withdrawn
gives it back. Administrators are not limited.

Besides these limits, a person who is not an administrator can make at most
100 requests in any 24 hours, whatever became of them. Withdrawing a request
does not give back its place under this ceiling. You cannot change it. It
stops a person, or someone who knows their password, from filling the
database by asking and withdrawing again and again.

A person whose limit for a kind is 0 cannot follow another person's request
of that kind either.

### How much people can look up

Looking up a book asks a details provider: Hardcover once Axis is signed in
to it, or Open Library. Hardcover answers 60 questions a minute and 5,000 a
day for one account, and one search for books is three questions. So that one
person cannot use them up, the people who are not administrators share a part
of them: at the same moment, all of them together can make three searches for
books. After that, one person can make one search each 10 seconds, and all of
them together one each 6 seconds. In a day, one person can make about 160
searches, and all of them together about 500. When a person asks for a book,
or opens its page, Axis reads the book's details if it does not have them,
which counts as a third of a search. What people look up in the request portal
counts in the same part. Your own
searches, the books you add and the series and authors that Axis follows are
not held to that part. You cannot change these numbers.

## What happens when an account goes

When you disable or delete an account on the **Users** page, Axis withdraws
the requests of that account that still wait. If another person follows one
of them, that person takes it over as for a withdrawal. Approved requests
and the titles that they added stay as they are.

## Set up the request portal (administrators)

The request portal is a separate program, `axis-portal`, with pages of its
own: a login, a search, a page for each title, and **My requests**. A person
who uses it needs a **Requester** account, and sees nothing else of Axis. You
do not need the portal to use requests inside Axis's own pages.

The portal is for movies, for series and, while the **Books** module is on, for
books. Nobody can read, download or send a book through it, whatever the
account: a book that is in the library says so, and nothing more.

The portal, its interface to Axis and the **Requester** role had a security
review, made by automated reviewers and not by a person. The deployment guide
([The security review](../deploy/README.md#the-security-review)) says what it
covered and what it left. Put the portal behind a reverse proxy with HTTPS,
and keep its token secret.

The portal runs in a container of its own, behind a reverse proxy with
HTTPS. It holds one secret, its token, and has no access to the database or
to your media. Allow about 30 minutes for the setup.

### Before you begin

- Axis runs in containers from one of the deployment examples: Traefik with
  Compose, Kubernetes, or Podman Quadlet. The minimal and full-stack Compose
  examples have no reverse proxy with HTTPS, so they have no portal.
- Your image contains `axis-portal`: the release 0.1.0-rc3 or a later one, or an image
  that you build with `make container`.
- You have a host name for the portal, such as `requests.example.com`,
  besides the one for Axis.
- You set the defaults for requests. See [Set where approved titles
  go](#set-where-approved-titles-go-administrators).

### The steps

Each deployment example has the commands for its own files. The steps are
the same in all of them:

1. Switch on the daemon's portal listener, tell Axis the portal's addresses,
   and start Axis again. The example says which lines to add. On the
   **Request portal** page (**System**, then **Access and network**, then
   **Request portal**), **The portal's listener** then says "On: the portal
   API is answered on port
   7801", and lists the portal's addresses. If the page says "The portal's
   addresses are not set", Axis answers no portal: set `AXIS_PORTAL_PEERS`
   as the page says.
2. On that page, select **Make a token**. Axis shows the token once. Copy
   it.
3. Give the token to the portal as a secret file. The example says where the
   file goes. Never put the token in a command line or in a compose file.
4. Create a requester account. See [The Requester role](#the-requester-role).
   Give the username and the password to the person.
5. Start the portal.
6. Open `https://requests.example.com/login`, with your host name. The page
   shows a **Username** field and a **Password** field. Log in as the
   requester.

The commands for each example:

- [Traefik with Compose](../deploy/examples/traefik/README.md#the-request-portal)
- [Kubernetes](../deploy/examples/kubernetes/README.md#the-request-portal)
- [Podman Quadlet](../deploy/examples/quadlet/README.md#the-request-portal)

When you finish, you have a requester account, a portal token, the portal
running, and a login page at your own address.

[The request portal](../deploy/README.md#the-request-portal) in the
deployment guide explains the networks, what the reverse proxy must do, and
what someone who takes over the portal can and cannot do.

To keep the portal's own log in files, with a line for each page a
requester opens, set `AXIS_PORTAL_LOG_DIR` and give the portal a volume
there. Each example has the lines to uncomment. The portal then writes
`axis.log` and `access.log` in that folder and rotates them itself. A line
of `access.log` names the requester's account, the address the request came
from, the path, and the status, and never a password, a cookie, the token or
what was searched for. The daemon's **Log files** page does not list these
files: read them in the portal's folder. See
[The request portal's log files](../deploy/README.md#the-request-portals-log-files).

### What a requester does in the portal

1. Open the portal's address and log in.
2. Search for a title with the search box, or pick one from the lists on the
   first page. To ask for a movie that can be downloaded now, pick one from
   **Released**: the movies that came out to buy, rent or stream in the last
   four months, in the region set in Axis. A movie that is still in cinemas
   often has no release to download yet. **Released** holds movies only; on
   the TV tab it is empty. Axis searches for a movie by its own rule, which in
   rare cases waits longer than the list does: see [Find a movie that is out
   to buy or stream](04-find-and-download-a-movie.md#find-a-movie-that-is-out-to-buy-or-stream).
   The search box at the top of each page looks for movies and TV. For a
   book, see [Ask for a book in the portal](#ask-for-a-book-in-the-portal).
   The lists show the titles in the languages that your browser asks for, by
   the original language of each title, so a film that is a hit in another
   country does not fill them. Below the list, **Show every language** shows
   every title, and **Show only my languages** brings the filter back. The
   choice stays while you move between the tabs and the pages, and starts
   again at your browser's languages on your next visit. If your browser asks
   for no language that the portal can use, there is no filter and no link. If
   the filter leaves a list empty, the page says so and offers **Show every
   language**. Search and a title's page are not filtered.
3. Open the title. The page shows its state, as in [Ask for a
   movie](#ask-for-a-movie-users). A movie that is not out yet also says so
   before you ask, and from when Axis looks for it, for example "Not out to
   buy or stream yet. Axis looks for it from 2031-03-04, the day it comes out
   to buy or stream."
4. Select **Request**. For a series, choose the whole series, the first
   season, the latest season, or the seasons that you tick. The title's page
   opens again and says once what Axis did, for example "Your request is
   made. It waits for the administrator." When you load the page again, or
   your phone reopens the tab later, you see the title's page as it is now,
   and nothing is asked for a second time.
5. Open **My requests** to see what became of each request. An approved
   movie that is not out yet says when Axis looks for it. To take back a
   request that still waits, select **Withdraw**. **My requests** opens
   again and says "The request is withdrawn."

#### Ask for a book in the portal

1. On the first page, select the **Books** tab, beside **Movies** and **TV**.
   There are no lists of books to look through: the tab is a search box.
2. Type the book's title, its author, or both, for example `saltmere ledger`,
   and select **Search**. Axis looks for the book when you select the button,
   not while you type.
3. Each result shows the book's authors and its state. "Several books in one"
   and "Part of a book" mark a result that is not one whole book: check first
   whether the book itself is listed too. Open the book that you want.
4. Select **Request this book**. As for a movie, the page says once what Axis
   did.

**My requests** lists the book with its authors. The line below the menu says
how many books you can still ask for, for example "Books: 4 of 5 left." A
book that is not out yet says when it is expected, for example "expected in
March 2031".

You ask for one book. You cannot ask for a series, an author, an edition or a
format, and you cannot read or download a book here.

If you search for several books in a short time, the search page comes back
with "Axis cannot look up more books for you right now. Try again in 20
seconds." What you typed is still in the box: wait, and select **Search**
again.

#### When something goes wrong in the portal

When something goes wrong, for example a title that is not there any more
or a form that has expired, the portal shows a page that says so. Below the
message, **Back to the page you came from** returns to the portal's page you
were on, such as your search, and **Back to the main page** (or **Go to the
main page**, when you are not logged in) opens the first page. The first link
is there only when the browser says that you came from a page of this same
portal; it is never shown for another site's page.

A requester cannot change a password in the portal. You set it on the
**Users** page.

### Two rules for administrators

- **Never type an administrator's password into the portal.** The portal's
  login accepts requesters only. Whoever controls the portal sees every
  password that is typed into it.
- **Nobody logs in to Axis from the portal's addresses.** You tell Axis the
  portal's addresses in one setting, `AXIS_PORTAL_PEERS`. Axis answers the
  portal's interface to those addresses only, and refuses a login at its own
  login page from them, whether the connection comes from such an address or
  a forwarding header names one. Axis answers as for a wrong password.
  A session that you already have keeps working. The rule does not expire,
  and a restart of Axis does not end it.

### If Axis refuses your own login after you set the portal up

Axis says "The username or password is incorrect" although your password is
right.

The cause: your browser reaches Axis from an address that is in
`AXIS_PORTAL_PEERS`. Either the setting holds more than the portal's own
addresses, or the portal and your browser reach Axis from one address, for
example through the same gateway.

Two other causes give the same answer while the portal is set up:

- Your login reached Axis from, or by way of, an IPv6 link-local address
  (one that begins with `fe80:`). Use another address of Axis.
- Axis started a moment ago and has not yet found the address of its
  reverse proxy's host name. Wait a few seconds, and try again.

To check, read the log of Axis. Look for a line that begins with
`audit: login refused:`. The line says which cause it was, and names the
address and the setting. Axis writes one such line, and after that one a
minute at most.

To get back in:

1. Open the configuration of Axis: the environment of its container, or
   `axis.conf`.
2. Set `AXIS_PORTAL_PEERS` (`portal_peers` in the `[server]` section of the
   file) to the portal's own addresses only. Each deployment example says
   which addresses those are.
3. Restart Axis, and log in.

Or log in from an address that is not in the list. You never need to change
the database to get back in.

### The Requester role

A **Requester** is an account for the request portal only. A requester cannot
log in to Axis's own pages at all, so a requester sees no file names, no
release names and no downloads.

1. Open **System**, then **Access and network**, then **Users**.
2. In the **New account** card, enter a **Username** and a **Password**, and
   set **Role** to **Requester (the request portal only)**.
3. Select **Create account**.

A requester's password needs at least 12 characters and must not contain the
username. Axis refuses a password that breaks the rule and states the rule.

To change an account's role, select **Change** on the account's row, and use
**Change role to user**, **Change role to administrator** or **Change role to
requester**. A change of role ends every session of that account at once, in Axis and in
the portal. If you change your own role, you are logged out. Axis refuses to
make the only enabled administrator a requester.

To give a requester another role, choose it beside **Change role**, type a new
password, and the same password again in **Password again**. The person typed
the old password into the portal, so it must not open Axis's own pages: Axis
refuses the change without a new password, or with the one the account has
now. The new password follows the rule of the new role (at least 10
characters). An account that you make a requester keeps its password.

When a requester is logged in through a portal, the account's row shows
**End 1 portal session** (or the number of sessions). Select it to log that
person out of the portal at once. Axis also refuses a login that it is
checking at that moment, and forgets the browsers that it remembers for the
account. The person can log in again with their password. To keep the person
out, disable the account. Disabling the account or setting a new password ends
the same things.

A requester's limits and automatic approval are set like any other person's.
See [Set limits and automatic approval for a
person](#set-limits-and-automatic-approval-for-a-person-administrators).

### The Request portal page

Open **System**, then **Access and network**, then **Request portal**. The
page shows three things.

- **The portal's listener** says whether Axis answers the portal's interface.
  It is off by default. To switch it on, set `portal_listen_port` in the
  `[server]` section of the configuration file, or `AXIS_PORTAL_LISTEN_PORT`
  in the environment, to a port that Axis does not use, and restart Axis.
  That port answers the portal's interface and nothing else: no page, no
  login form and no other part of Axis. Axis's main port never answers the
  portal's interface. The port listens on the same address as the main port
  unless you set `portal_listen_host` (or `AXIS_PORTAL_LISTEN_HOST`) to an
  address of its own. Use the address that Axis has on the network it shares
  with the portal alone, so that nothing else on your network reaches it.
- **Limits** shows what the requests made through the portal count today
  against the daily limit, how many logins through the portal failed in the
  last hour, and how often each of the two limits was reached in the last 24
  hours. Axis keeps these counts of reached limits in memory, so a restart of
  Axis clears them.
- **Tokens** lists the tokens that a portal identifies itself with. A token
  opens the portal's interface and nothing else, and by itself it acts as no
  one: every action also needs the session of a requester who logged in. The
  **From** column shows the address that last used each token.

To make a token, select **Make a token**. Axis shows the token once. Copy it
then: Axis keeps only a hash of it and cannot show it again. At most four
tokens can be active.

To replace a token without refusing the portal's calls, make a second token,
give it to the portal, then select **Revoke this token** on the first. A
revoked token is refused from the portal's next request.

When the portal starts with a new token, everyone who is logged in to the
portal must log in again. The portal signs its session cookies with a key
that it derives from its token, so a new token makes the old cookies
invalid. A restart with the same token logs nobody out.

The setting **Requests through the request portal in one day** (30 by
default, under **System**, then **General**, then **Settings**, in the
**Requests** card)
limits what all requests made through a portal count in one calendar day: a
movie or a book counts one and each season counts one. It bounds what a portal in the
wrong hands can ask for. One person's requests can count at most a third of
it, withdrawn ones included, so that one person cannot use up the day for
everyone.

Axis also limits how often a portal can call it: 600 calls a minute for a
token and 240 for each person. A call that a person's limit refuses does not
count against the token's, so one person cannot use up the portal for
everyone. Axis tells a portal that calls more often to wait.

Axis counts the logins that fail through the portal. After 30 failures in an
hour, over all usernames, Axis admits one login a minute from a browser that
it does not remember, until the hour has passed. A browser that logged in
before is not held to this limit.

When the portal reaches the daily limit for requests or the hourly limit for
failed logins, Axis shows a notice under **Needs attention**, in the group
**Worth a look**, for 24 hours. The notice says which limit was reached and
how often, and links to the **Request portal** page. It names no account.
While failed logins keep the hour full, Axis counts the hourly limit as
reached again in each hour. A limit that is reached again and again can mean
that someone guesses passwords, or that someone controls the portal.

Axis hides some titles from requesters: a title that Axis stored before this
version, and a title that came from an import or from a list that you
brought over. Axis cannot tell whether the provider marks such a title as
adult. The title stays hidden until Axis gets the title's record from its
provider again, from a search that finds the title or from the refresh of
the titles that Axis keeps up to date. Until then, an ordinary user cannot
ask for the title either.

## What can go wrong

| What you see | What to do |
| --- | --- |
| "No movie request is left until Monday." | You reached your limit. Wait for the next window, withdraw a request that still waits, or ask an administrator for a higher limit. |
| "The request lists 4 seasons and 3 seasons are left until Monday." | Ask for fewer seasons. Axis refuses the whole request and makes none. |
| "You cannot ask for series." | An administrator set your limit for that kind to 0. |
| "You made 100 requests in the last 24 hours, withdrawn ones included, and that is the most anyone may; ask again later." | You reached the daily ceiling. Wait until your oldest request of the last 24 hours is a day old. |
| "That library folder is not one for movies." | You chose a folder for TV to approve a movie, or the other way round. Choose a folder of the request's kind. |
| "Its title was added and is still in Axis." | **Try adding it again** applies only to a title that was never added. |
| "The title is closed to requests." | An administrator closed the title. Only an administrator can open it again. |
| "Series cannot be requested here." | The TV module is off. An administrator can switch it on under **System**, then **General**, then **Modules**. |
| "Books cannot be requested here." | The Books module is off. It is off until an administrator switches it on, on the same page. |
| "The Books module is switched off, and a book cannot be added while it is; ..." | You approved a request for a book while Books is off. Switch Books on and approve it again, or decline it. |
| "That is not a library folder for Books." | You approved a request for a book with a folder that was removed, or that became an import folder or a Calibre library. Nothing was approved. Choose another folder. |
| "The title changed at this moment; ask again." | An administrator added or removed the title while you asked. Nothing was requested. Load the page again, and select **Request** if it is still there. |
| "The book was removed from Books at this moment; ..." | Another administrator removed the book while you approved its request. Nothing was approved. Open the request again and decide. |
| "Not approved yet: it looks like the same book as another, which this page now names." | See [Requests for books](#requests-for-books). |
| "Axis cannot look up more books for you right now." | You, or everyone who is not an administrator together, looked up several books in a short time. Wait as long as the message says. Books that Axis looked up before are still found. |
| "Axis cannot look up more books for you today." | You, or everyone who is not an administrator together, used the day's look-ups. They begin again at midnight UTC. An administrator can still search for and add a book. |
| The portal has no **Books** tab | The Books module is off, or Axis or the portal is a version from before books came to the portal. Run both from the same image. When you update Axis after the portal, the tab appears within five minutes. |
| The portal says "Books cannot be requested at the moment." | The Books module was switched off while the page was open, or the address was saved earlier. |
| A book in the portal says "No picture" | Its cover has not arrived yet: Axis asks for covers slowly, after the questions of people. Search again after a minute. A cover that Open Library has, and not Hardcover, appears in the portal only after Axis has it from its own pages, because Open Library keeps its covers on another site and the portal does not make Axis follow it there. |
| "Choose a library folder and a format profile for it." | No default is set for books, and the approval named none. Choose both and approve again. |
| "Choose a library folder and a quality profile for it." | No default is set, and the approval named none. Choose both and approve again. |
| A request waits although the person's requests are approved automatically | No default library folder and profile are set for that kind, or one of them was removed; or it is a book that always waits (see [Requests for books](#requests-for-books)). The request's row, the **People who ask** page and a notice under **Worth a look** say so, with the link **Set the defaults**. Set them in the **Defaults** card. Approve by hand the requests that wait already. |
| "The request is no longer waiting." | An administrator decided it before you withdrew it. |
| "Request refused": "This request could not be verified. Load the page again and try again." | The portal refused a form that came from a page opened before your last login, or that your browser says another site sent. Nothing was asked for. Load the title's page again; it shows whether your request exists. Select **Request** again if it does not. |
| A request stays **Requested** although automatic approval is on | The row on the **Requests** page says why: no defaults are set, a default is missing, or the request lists too many seasons. |
| A page of yours shows no **Request** button | You are an administrator and use **Add**; or your limit for that kind is 0; or the title is closed, available, or requested already. |
| The portal is healthy, the reverse proxy answers 502 for the portal's host name, and the portal's log says "trusted proxy name traefik does not resolve" | On a host where firewalld runs, with rootful Podman, the portal's internal networks are not in firewalld's `trusted` zone, so the portal's container cannot reach their name server. Run `sudo firewall-cmd --get-active-zones`. If the portal's subnets (`172.30.1.0/24` and `172.30.2.0/24` in the Traefik example) are not listed under `trusted`, add them with `sudo firewall-cmd --zone=trusted --add-source=...`, add them again with `--permanent`, and restart the portal. The portal's container can then reach every port that the host listens on, at the host's address on each of those networks (the gateway). See [Rootful Podman with firewalld](../deploy/examples/traefik/README.md#rootful-podman-with-firewalld) and [What the address rule covers](../deploy/examples/traefik/README.md#what-the-address-rule-covers). |

## Verified

- Requests for books and their pages are covered by the test suite, under the
  sanitizers, with made-up books and stand-ins for Open Library and Hardcover:
  asking from a search result, a book's page and the lists of a series and an
  author, the limit, each state, the approval that adds the book in one step
  and that looks once more for the same book, each reason for which a book
  waits, the module switched off and on, the notices, and the part of the
  look-ups that people share. An administrator's search was answered within 4
  seconds after a person's six searches at the same moment, at Hardcover's
  pace, against the stand-in. Saved copies of the pages, with made-up
  requests, were looked at in Chrome, as wide as a computer and as a phone;
  nobody has clicked through them. No book has been requested against the real Hardcover or Open Library, and none that was requested has
  been downloaded.
- Books in the request portal are covered by the test suite, under the
  sanitizers, with made-up books and stand-ins for Open Library, Hardcover and
  Axis: the **Books** tab, the search, a book's page, the request, **My
  requests**, the limits and what they say, the Books module switched off and
  on, and what no page and no answer says of a book. The two readers of what
  the portal and Axis send each other were fuzzed for two minutes each. One
  test asks for a book through the real portal and the real Axis; there the
  search has no details provider to ask. A portal of the version before with
  this Axis, and this portal with the Axis of the version before, were both
  run: movies worked as before, and no page spoke of books. The pages
  were looked at in Chrome, as wide as a computer and as a phone, with made-up
  books from a stand-in; nobody has clicked through them on a phone. Not run:
  a search against the real Hardcover or Open Library through the portal, and
  this version of the portal behind a real reverse proxy or in a container.
- The portal's lists in the viewer's languages, read from the browser's
  `Accept-Language` header, are covered by the test suite and by one minute of fuzzing, with a
  stand-in for Axis and made-up titles. They have not been tried in a real
  browser.
- The requests model and its pages are covered by the test suite, under the
  sanitizers: asking, seasons, limits, followers, decisions, automatic
  approval, the states, who can read and change a request, and the two
  notices. The tests force two requests and two decisions to meet at the
  same moment.
- No request has been made in a real browser, and none has run against a
  real library, a real indexer, or a real download client. The pages have
  not been tried on a phone.
- The **Requester** role, the tokens and the portal's interface are covered
  by the test suite, under the sanitizers: what a token opens, what a
  requester's session opens, and what each answer holds.
- The portal program is covered by the test suite, under the sanitizers,
  against a stand-in for Axis and against a real Axis: its pages, its
  cookies, its limits, and what it sends on.
- That a request and a withdrawal are answered with a redirect, that the
  page after it says what Axis did once and to that session only, and that
  loading the page again asks for nothing, is covered by the test suite. It
  has not been tried in a phone's browser that reopens a tab.
- The setup steps were run with rootless Podman, by a script that does what
  the steps say: the image was built, the Traefik example was started with
  the portal, a requester logged in at the portal's host name through
  Traefik over HTTPS and asked for a movie, and the request waited on the
  **Requests** page. From the portal's container, the script tried
  PostgreSQL by name and by address, and the daemon's main port by name and
  at its address on Traefik's network: no connection opened. It then posted
  the administrator's correct password from the portal's container to
  Traefik, with the host name of Axis: Traefik answered 403, and no session
  was made.
- The Quadlet example was started with the portal the same way. It has no
  reverse proxy, so nobody logged in: the script sent one request as a proxy
  would, and the portal served its login form. From the portal's container,
  the daemon's main port is open in this example. The script posted the
  administrator's correct password to it: Axis answered as for a wrong
  password and made no session.
- **Back to the page you came from** on the portal's error page is covered by
  the test suite: a page of the portal, another site, another port or
  scheme, an address with a user name, a malformed one, and none. It has not
  been tried in a real browser.
- One state mark on a card for a title in the library or being downloaded
  is covered by the test suite, for search results. **Discover** draws the
  same piece and was not tested separately.
- The warnings about a missing default for automatic approval, on a
  person's row, in **New accounts** and on the **User accounts** page, are
  covered by the test suite.
- The portal's own log files (`AXIS_PORTAL_LOG_DIR`) are covered by the test
  suite, under the sanitizers: the real `axis-portal` against a real Axis
  wrote `axis.log` and `access.log` with the requester's name and the
  forwarded address, and no query string, password, cookie or token. The
  commented lines of the examples have not been run in a container.
- Not run: Docker, the Kubernetes manifests of the portal on a cluster of more
  than one node, a reverse proxy in front of the Quadlet example, a certificate from a real
  certificate authority, a real browser, and a phone.
- The request portal had a security review, made by automated reviewers and
  not by a person (the deployment guide, "The security review"). It was made
  before books came to the portal, and did not see them. Do not
  expose Axis itself, or the daemon's portal port, to the internet.
