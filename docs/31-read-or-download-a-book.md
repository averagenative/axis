# Read a book, download it, or send it to a Kindle

This page shows you how to read a book in your browser, on Axis's own
pages, how to download a book's file to read it in another program or on a
reader, and how to have Axis mail a book to your Kindle, to several Kindles
at once, or to a family member's Kindle from your own account. It also
shows an administrator how to let a user do all three and how to set up the
mail server, and explains what the reader shows of a book and what it
leaves out. The example book is "The Saltmere Ledger" by Ann Example, the
example Kindle is "Kitchen tablet", and the example family member's Kindle
is "Mira's Kindle". Allow about 5 minutes to read, and 15 minutes to set up
sending.

Axis shows the text and the pictures of an EPUB or a KEPUB, a chapter at a
time, cut into pages. It keeps your place in each book for you alone. A
MOBI, an AZW or an AZW3 is shown through an EPUB copy that Axis makes of
it: see [Read a MOBI, AZW or AZW3 book](#read-a-mobi-azw-or-azw3-book). A
PDF is offered for download only. Axis downloads a book's file as it is,
and never changes it.

## Before you begin

You need:

- The Books module switched on, and the book in Axis with its file. See
  [Find and download a book](29-find-and-download-a-book.md).
- The book's file in a library folder that Axis keeps. A book that Axis
  handed to an ingest folder has no file in Axis to read or download: you
  read it in the program that took it. See
  [Hand books to Calibre-Web-Automated](30-hand-books-to-calibre-web-automated.md).
- An administrator account, or a user account that an administrator
  allowed to read and send books. A requester account can't read,
  download or send books.
- To send a book to a Kindle: a mail account that Axis sends from, which an
  administrator sets up once (see
  [Set up sending books to a Kindle](#set-up-sending-books-to-a-kindle)),
  and the address of each Kindle that you send to, yours or a family
  member's, which an administrator approves (see
  [Add your Kindle's address](#add-your-kindles-address)).

## Let a user read and download books

An administrator always may read and download books. A user may only while
the switch **May read and send books** is on for that user. The switch is
off for every user until an administrator turns it on.

1. Sign in as an administrator.
2. Open **System**, then **Access and network**, then **Users**. While the
   Books module is on, each user's row says whether the user may read and
   send books.
3. In the user's row, click **Allow reading and sending books**.

The change takes effect at the user's next page. To take it back, click
**Stop reading and sending books** in the same row. The switch shows only
for users, and only while the Books module is on. When you change a user's
role and change it back, the switch keeps its state.

## Read a book in the browser

1. Open **Media**, then **Books**, and open "The Saltmere Ledger".
2. On the book's page, find the **Read** card, and click
   **Start reading**. When you read the book before, the button is
   **Continue reading**, and it opens the page where you stopped.
3. Read the page. Under and above the text are the reader's buttons:
   - **Next** opens the next page, or the first page of the next chapter.
   - **Previous** opens the page before, or the last page of the chapter
     before.
   - **Contents** opens the book's table of contents.
   - **Page 2 of 5** says where you are in the chapter.

The **Contents** page lists the book's chapters as the book names them,
with a button to start reading or to continue. A link inside the book, to
another chapter or to a place in a chapter, opens the right page at that
place.

Axis keeps your place in each book: the last page that you opened from
Axis's own pages. Another person's place in the same book is theirs, and
you don't see it. A page opened from a link on another site doesn't move
your place. When the book's file changes, for example when the book is
downloaded again, your place starts again at the beginning, and the
**Contents** page says so.

## Read a MOBI, AZW or AZW3 book

The reader shows EPUB only. For a book whose file is a MOBI, an AZW or an
AZW3 (the MOBI family), Axis makes an EPUB copy and shows the copy. The
book's own file stays as it arrived: Axis never replaces or changes it,
and the copy is a second file of Axis's own.

The copy keeps the book's text, its headings, its pictures and its table
of contents. It drops the book's styles and fonts, so formatting that the
book carried only in its styles, such as a centered line or a small-caps
heading, is lost. The reader drops them anyway.

### Where the copy is kept

Axis keeps each copy in a hidden folder named `.axis-converted` at the top
of the disk that holds the book's file, for example
`/media/disk1/.axis-converted` for a book under `/media/disk1/books`. The
copy is not in the book's own folder. Axis names the copy by numbers of
its own, so open it through Axis, not from the folder. A copy takes about
as much room as the book's file.

### When the copy is made

1. Axis files the book, as
   [Find and download a book](29-find-and-download-a-book.md) shows.
2. In the background, Axis makes the EPUB copy. A book usually takes less
   than a second. Until the copy is ready, the **Read** card says
   "This book is a MOBI file. Axis reads it through an EPUB copy that it
   makes; until then, download it to read it."
3. When the copy is ready, the **Read** card offers **Start reading**,
   **Download the file** and **Download as EPUB (made by Axis)**, and says
   when Axis made the copy.

When you open **Contents** before the copy is ready, Axis puts this book's
copy ahead of the others, and the page says "Axis is making an EPUB copy
of this book, for reading and sending." Reload the page after a few
seconds.

**Download as EPUB (made by Axis)** saves the copy under the name
`<Title> - <Author>.epub`, for example
`The Saltmere Ledger - Ann Example.epub`. **Download the file** saves the
book's own file, as for any book.

### What Axis converts and what it doesn't

- Axis converts a MOBI, an AZW or an AZW3 that it keeps in a library
  folder. It converts nothing else: no PDF, nothing to MOBI or AZW3, and no
  book handed to an ingest folder.
- Axis never removes DRM. A file locked by DRM gets no copy, and its page
  says "This file is locked by DRM, and Axis does not convert it."
  Download the file and read it in the program that it was sold for.
- A print replica isn't converted. The page says "Axis does not convert
  this kind of MOBI file (such as a print replica)."
- A KFX file isn't filed as a book, so it isn't converted either.
- A file named `.prc` is filed as a MOBI, and converted, when it's a
  Mobipocket book inside. Axis doesn't take any other `.prc` file.
- The **Never converted** choice of the **Keep list** doesn't hold back
  the EPUB copy: Axis makes a copy of a book on the list too, because the
  book's own file stays as it is. See
  [Filter, delay and protect](27-filter-delay-and-protect.md).

### When Axis uses the copy

Axis checks at each page, picture and download that the copy still
matches the book's file:

- The book's file is still there. When its disk is offline or a scan
  can't find the file, Axis doesn't offer the copy, and the **Contents**
  page says "The book's file cannot be found on Disk one right now. Axis
  offers the EPUB copy only while the file is there." The copy stays for
  when the file is back.
- The book's file is the one that Axis converted. When the file changes on
  the disk, Axis reads it again. When its content is the same, for example
  after a backup tool copied it back, Axis goes on using the copy. When
  its content differs, Axis doesn't use the copy again, and makes a new
  one.
- The copy is still there and whole. When someone removes the copy or
  replaces it, Axis makes the copy again, and the page says "Axis is
  making the EPUB copy again."

Axis makes a copy again too when a newer Axis comes with a newer
converter. Until the new copy is ready, you read the old one. When the new
copy is ready, your place in the book starts again at the beginning, and a
page that you had open goes to **Contents**, which says "Axis made the
EPUB copy of this book again since that page was shown, so the place in it
starts again."

### Settings for the EPUB copies

An administrator finds these settings in the **Books** card under
**System**, then **General**, then **Settings**:

| Setting | Default | What it does |
| --- | --- | --- |
| **Make an EPUB copy of each MOBI, AZW and AZW3 book** | On | Off: Axis makes a copy only when someone opens **Contents** of the book, or when an administrator clicks **Make an EPUB copy** on the book's page. |
| **EPUB copies made again per hour** | 20 | When a newer Axis has a newer converter, how many copies it makes again in an hour, in the background. A copy that someone waits for goes first. |
| **Folder of the book converter's programs** | `/usr/lib/axis/helpers` | Where the converter's two programs are. The image installs them there; change it only for an installation of your own. |

The converter is two helper programs, `axis-book-convert` and
`axis-book-normalise`, which run in the same sandbox as Axis's other
helper programs, with no network. **System**, then **Health**, then
**Helper programs** shows their versions, when each last passed its
self-test, and the notice and licence of libmobi, the library that reads
the MOBI file.

### When a copy can't be made

Some problems are the book's: the file is locked, broken, or too large for
the converter. Axis then makes no copy, says why on the book's page, and
tries again only when a newer Axis comes with a newer converter. An
administrator can click **Try the EPUB copy again** on the book's page.

Other problems are Axis's, and Axis waits and tries again by itself:

- Axis runs read-only, or the disk is mounted read-only. The page says
  "Disk one is read-only, so Axis cannot keep an EPUB copy there."
- The disk is short of room. The page says "There is not enough room on
  Disk one to convert the book."
- The converter's programs don't run or don't pass their self-test. The
  page says "Axis's converter is not working; an administrator has a
  notice."

When the converter stops on the same book three times, for example
because it took too long or ran out of memory, Axis gives up on that book
and the administrators get a notice that names the book and links to its
page. When the converter doesn't run at all, the administrators get one
notice, **Open Helper programs**, until it works again. See
[See what needs your attention](19-see-what-needs-your-attention.md).

Axis sends a book of the MOBI family to a Kindle as its EPUB copy, once
the copy is ready. See [Send a book to your Kindle](#send-a-book-to-your-kindle).

## Set up sending books to a Kindle

Axis mails a book to a Kindle through one mail server that an
administrator sets, over TLS only. Amazon delivers a book that arrives at
a Kindle's Send to Kindle address from an address on that Kindle's
approved list. Axis sends one message to one device address at a time,
and nothing else: it doesn't read mail.

The simple way is a Gmail account with an app password. Make an account
only for Axis's sending, not a person's own mailbox. An app password opens
the whole mailbox, reading and deleting mail included, and a password
typed on a page is in every backup of Axis's database.

1. Make a Gmail account for Axis, for example `axis-sender@example.com`.
2. In that Google Account, turn on 2-Step Verification.
3. Open App passwords in the Google Account
   (<https://myaccount.google.com/apppasswords>) and make one named Axis.
   Google shows 16 letters.
4. In Axis, sign in as an administrator, open **Media**, then **Books**,
   then **Sending books**.
5. In the **The mail server** card, set:
   - **Send books to a Kindle**: **An SMTP server**.
   - **Mail server**: `smtp.gmail.com`.
   - **Mail server's port**: `587`.
   - **How TLS begins**: **STARTTLS (port 587)**.
   - **Mail user name**: the Gmail address.
   - **Mail password**: the 16 letters, without the spaces. Better, leave
     the field empty and give the password to the deployment from a file
     (below).
   - **Address Axis sends from**: leave it empty. For a Gmail account it is
     the same as the user name, and when it is empty Axis sends from the
     user name. The **Sending books** page then says "the mail user name"
     beside the address.
6. Click **Save**.
7. Click **Check the server**. Axis connects, begins TLS, checks the
   server's certificate, signs in and leaves. It sends no message. The
   **Check the server** card says which TLS version the server agreed to,
   whom its certificate names, the largest message it takes, and whether
   it took the sign-in. The check waits at most 30 seconds for the server
   in all, so the page never waits longer: a server that hasn't answered
   by then fails the check with "the mail server did not answer in time".

For another mail provider, take the server's name, its port and how TLS
begins from the provider's help page for mail apps: port 465 is TLS from
the start, port 587 is STARTTLS. Axis never sends mail without TLS, and
always checks the server's certificate against the name you set. A mail
server's name is a name, never an IP address. A relay on your network with
a certificate of your own authority is trusted when you add that authority
to the container's trust store.

When **Address Axis sends from** is empty and **Mail user name** isn't a
mail address, which is the case for many relays, Axis has no address to
send from. Axis then refuses to save with sending switched on, and says to
fill in the field. The one address that Axis sends from is the same in the
message's From line, in the envelope, in the steps that people see for
Amazon's approved list, and on the **Sending books** page.

To keep the password out of the database and its backups, give it to the
deployment as a file, the way the other secrets are given. With Compose:

```yaml
services:
  axis:
    environment:
      AXIS_BOOKS_SMTP_PASSWORD_FILE: /run/secrets/axis_mail_password
    secrets:
      - axis_mail_password
secrets:
  axis_mail_password:
    file: ./secrets/axis-mail-password.txt
```

The file holds the 16 letters and nothing else. While the deployment gives
the password, the **Mail password** field says "Given by
AXIS_BOOKS_SMTP_PASSWORD_FILE", and the page can't change it.

The same card holds the limits:

| Setting | Default | What it does |
| --- | --- | --- |
| **Domains of device addresses** | `kindle.com` | Axis takes a device address only at one of these domains. Every address at a domain that you add here can be approved, so never add a general mail domain. |
| **Largest message when the server announces no limit, in bytes** | 25000000 | A server that says how large a message it takes is held to what it says instead. |
| **Sends a person may make in 24 hours** | 20 | Sends when a book arrives count too. |
| **Sends of every person in 24 hours** | 100 | For the whole Axis. |

Amazon takes a document of up to 50 MB by mail (believed). A book larger
than the smallest limit has no **Send** button, and its page says which
limit.

The largest message that the server announced is the limit for a day after
the session that saw it, and then it is forgotten. A book refused by that
limit says so, "the mail server said it takes ... when Axis last connected
to it", and asks an administrator to click **Check the server**, which
reads the server's limit again. **Sending books** shows the limit with the
time that Axis saw it.

Each answer of the mail server has its time in all, however slowly it
comes: 2 minutes for an answer, 10 minutes for the answer to the end of a
message, and 10 seconds for the answer to the goodbye (`QUIT`). A whole
send, from the connection to the end of its message, has 30 minutes. A
server that answers a byte at a time can't hold the sends longer than
that.

## Add your Kindle's address

Each person keeps the addresses of their own devices, and an administrator
approves each one before Axis mails a book to it.

1. On Amazon, open **Manage Your Content and Devices**, then
   **Preferences**, then **Personal Document Settings**. Each Kindle and
   Kindle app is listed there with its Send to Kindle e-mail address, which
   ends in `@kindle.com`. A Kindle also shows the address in its own
   settings.
2. On the same Amazon page, under **Approved Personal Document E-mail
   List**, add the address that Axis sends from. Amazon delivers mail only
   from an address on that list.
3. In Axis, open your account page (your name at the top), and in
   **Your devices for Send to Kindle**, click **Open your devices**.
4. Type a **Name**, such as `Kitchen tablet`, and the
   **Send to Kindle e-mail address**, and click **Add the device**. Both
   fields keep exactly what you type: a phone doesn't correct, capitalize
   or spell-check them.

The address waits for an administrator. An administrator opens
**Sending books** and, in **Device addresses**, clicks **Approve**. An
address that an administrator adds for themselves is approved at once.
When two people add the same address, such as a household's shared Kindle,
the row says "also a device of" the other person. To change a device's
name, edit the name in its row and click **Rename**. An address can't be
changed, because an administrator approves addresses: remove the device
and add another. A new name applies to later sends. The sends in the
history keep the name that the device had then. An administrator can **Revoke** an
approved address, and a send to it that is on its way stops before its
end.

## Choose your default device

Your default device is the one that is already ticked when you send a book
and you have two approved devices or more. Until you choose one, it is the
device that you added first.

To choose another device:

1. Open **Your devices**.
2. In the row of the device, for example **Mira's Kindle**, click
   **Make default**.

The row then says "Default". You can tick other devices, or untick the
default one, each time you send a book. A send doesn't change your default.

If you remove the default device, the device that you added first among
those that remain becomes the default. While your default device can't take
a book, for example while it waits for approval, Axis ticks the approved
device that you added first.

## Add a family member's Kindle to your account

A device in Axis doesn't have to be your own Kindle. When a family member
doesn't use Axis, you can add their Kindle as one of your devices and send
books to it from your account. Amazon delivers to a Kindle only mail from
an address on the approved list of the Amazon account that the Kindle
belongs to, so your family member does one step on their own account. For
example, for a Kindle of Mira's:

1. Mira opens Amazon with her own account, then **Manage Your Content and
   Devices**, then **Preferences**, then **Personal Document Settings**,
   and gives you her Kindle's Send to Kindle e-mail address, which ends in
   `@kindle.com`.
2. On the same page of her account, under **Approved Personal Document
   E-mail List**, Mira adds the address that Axis sends from. Your
   **Your devices** page shows that address. An address on your own
   Amazon account's list doesn't count for her Kindle.
3. In Axis, open **Your devices**, type a **Name** of your choosing, such
   as `Mira's Kindle`, and her address, and click **Add the device**.
4. An administrator approves the address on **Sending books**, as for any
   device.
5. On a book's page, tick **Mira's Kindle** in the **Send to Kindle** card,
   and click **Send**.

Mira doesn't need an account in Axis. The device is yours: you send to it,
and an administrator sees it under your name on **Sending books**.

## Send a book to your Kindle

1. Open the book's page, for example "The Saltmere Ledger".
2. In the **Send to Kindle** card, choose where the book goes:
   - With one approved device, it is in **Send to**.
   - With two approved devices or more, tick each device that gets the
     book, for example **Kitchen tablet** and **Mira's Kindle**. When the
     page opens, only your default device is ticked. See
     [Choose your default device](#choose-your-default-device).
3. Click **Send**.
4. The card follows each send while it runs: "Waiting to be sent.",
   "Preparing the book for a Kindle.", "Sending.", and then what became of
   it. A send to two devices is two rows, each naming its device.

Axis sends one message to each device ticked, all of them or none. When one
device can't take the book, for example because an administrator revoked
its address, nothing is sent, and the page names the device: untick it and
click **Send** again. Each device counts as one send toward the limits of
the last 24 hours. When a limit leaves room for fewer sends than the
devices you ticked, nothing is sent, and the page says how many sends you
asked for and how many the limit still allows.

When the mail server took the message, the card says "Sent to Kitchen
tablet at 14:02: the mail server took it." That is all that "sent" means.
Amazon delivers the book when the address that Axis sends from is on the
approved list of the Amazon account that the Kindle belongs to: yours, or
your family member's for their Kindle. When a book doesn't arrive, Amazon
may have refused it:
Amazon says so by mail to the address that Axis sends from, which Axis
doesn't read. Look in that mailbox.

Axis sends the book's file as it is filed, an EPUB as an EPUB and a PDF as
a PDF. A MOBI, an AZW or an AZW3 is sent as its EPUB copy, once the copy is
ready. The **Send to Kindle** card says which: "Sends the EPUB file,
0.6 MB", "Sends the PDF file, 0.6 MB" or "Sends the EPUB copy that Axis
made, 0.6 MB", followed by the mail server's limit, Amazon's limit and how
many books you sent in the last 24 hours. A KEPUB isn't sent: download it instead. Axis reads the file once
for each send and checks it against the checksum it recorded when it filed
the book, so a file that changed on the disk since is not sent.

Axis never sends one send's message twice by itself. When the mail server
refused the end of the message, or when Axis can't tell whether the server
took it (the connection was lost at the end, say), the card says so, and
**Send again** can deliver a second copy if the server took the first
after all. Look on the device first.

A second send of the same book to the same device within 24 hours asks you
to confirm. When you tick several devices and one of them got the book in
the last 24 hours, one page lists each device with what happens to it, for
example "Kitchen tablet: sent on 27 December at 14:02; it is sent again."
and "Mira's Kindle: not sent yet; it is sent now." Click **Send to these 2
devices**, or **Send it again** for one device, to send; or click **Back to
the book**. Nothing is sent before you click.

A server that answers, or closes the connection, before Axis sends the end
of the message can't have taken it. Axis then doesn't send the end, and
tries the send again a few minutes later, as for a connection lost in the
middle of the message.

The book's history says that a copy was sent to a Kindle, or why a send
failed. It names neither the person nor the device. On the book's page,
you see your own sends, and an administrator sees every person's.

## Send a book when it arrives

On the page of a book that has no file yet, the **Send to Kindle** card
offers **Send to Kitchen tablet when it arrives** for each of your approved
devices. When Axis files the book, it sends it once to that device, for
you, with the same checks and limits as a send by hand. On a followed
series's or author's own page, **Send its new books to Kitchen tablet when
they arrive** does the same for each book that the follow adds and Axis
files.

A book that Axis hands to an ingest folder isn't sent, nor a book that a
send can't take (a KEPUB, a book past a limit, a device address that still
waits for approval). The book's page says why, to you alone. A book that
Axis recognizes on the disk, or that a person links by hand, wasn't just
downloaded, and isn't sent. While sending books is off, or the mail server
isn't set up, Axis doesn't take the choice: "Not chosen: sending books is
off."

Axis makes the send in the import that files the book. When it can't make
it then, its hourly check makes it, for a book that Axis filed in the last
2 days. A book filed longer ago is never sent by itself. So a followed
series's book that Axis sent once isn't mailed again when the history's
clean-up removes the record of that send, a year later by default.

## What the reader shows and what it leaves out

A book is a file that someone else made, so Axis never copies a book's own
markup into its pages. It reads each chapter and builds the page again
from a fixed list of the elements of text: headings, paragraphs, emphasis,
lists, quotations, tables, code, line breaks, and pictures. Axis's own
style shows the text in one column, in the theme that you chose.

The reader shows:

- The book's text, its headings, lists, quotations and tables. A wide
  table scrolls inside the column.
- Pictures in JPEG, PNG, GIF and WebP. Axis checks each picture's first
  bytes and its size before it sends it.
- A cover drawn as an SVG that holds one picture, as that picture.

The reader leaves out, or shows in their place a short note in italics:

- The book's styles, fonts, colors and layout.
- Scripts, forms, frames, embedded objects, sound and video. The text
  inside them stays when there is any.
- Drawings in SVG and formulas in MathML.
- Pictures past the page's limit: after 100 pictures, or 200 million
  pixels, on one page, a picture is shown as its description.
- An animated picture of more than 1,000 frames, or one that is too large,
  is shown as its description. So is a picture with a frame that is larger
  than the picture says it is.

A link to a page outside the book is not a link in the reader. Its text
stays, followed by the address in brackets, for example
`[https://www.example.org/ledger]`, so that you can copy the address and
decide whether to open it. The address always reads from left to right, and
nothing in the book's text can turn it around.

A book laid out page by page, such as a picture book, shows its text and
pictures in one column, and the **Contents** page says that it may read
better downloaded.

## Download a book

On the book's page, in the **Read** card, click **Download**. Your browser
saves the book's file as it is, under the name that it has on the disk,
for example `The Saltmere Ledger.epub`.

The **Download** button is the only way to read a PDF from Axis. The
**Read** card says so: "This book is a PDF. Download it to read it." For a
MOBI, an AZW or an AZW3 with an EPUB copy, the card has two buttons:
**Download the file** for the book's own file, and
**Download as EPUB (made by Axis)** for the copy.

Only the people who may read a book may download it: an administrator, and
a user with **May read and send books** on.

## Troubleshooting

| What you see | Why | What to do |
| --- | --- | --- |
| The book's page has no **Send to Kindle** card. | You are a user without **May read and send books**. | Ask an administrator to allow it under **Users**. |
| "Sending books to a Kindle is off" | No administrator set up the mail server. | An administrator sets it on **Sending books**. |
| "Your device address waits for an administrator's approval." | Nobody approved your address yet. | Ask an administrator to approve it on **Sending books**. |
| "Not sent: the mail server refused the sign-in and asks for an app password (534 5.7.9)" | Gmail takes an app password only, not the account's own password. | Make an app password and type it in **Mail password**. |
| "the mail server does not offer TLS, and Axis sends mail only over TLS" | The server on that port offers no STARTTLS. | Check the port and **How TLS begins** on the provider's help page. |
| "the mail server's certificate is not valid for its name" | The certificate names another server, or an authority that Axis doesn't trust signed it. | Use the name that the provider gives, or add your relay's authority to the trust store. |
| "the outbound interface is down" | Axis sends its connections through a VPN that is down. | Bring the VPN up: Axis tries again. See [Send Axis's connections through a VPN](22-send-axis-traffic-through-a-vpn.md). |
| "Sent to Kitchen tablet ... the mail server took it", and nothing arrives | Amazon refused the document, or the address that Axis sends from isn't on the approved list. | Look in the mailbox of the address that Axis sends from for Amazon's answer, and check the approved list. |
| "Sent to Mira's Kindle ... the mail server took it", and nothing arrives on a family member's Kindle | The address that Axis sends from is on your Amazon account's approved list, not on theirs. | Your family member adds it on their own Amazon account. See [Add a family member's Kindle to your account](#add-a-family-members-kindle-to-your-account). |
| "Tick at least one device." | You clicked **Send** with no device ticked. Nothing was sent. | Tick each device that gets the book, and click **Send**. |
| "Nothing was sent. Mira's Kindle: an administrator revoked the address. ..." | One of the devices that you ticked can't take a book. Axis sends to all the devices ticked, or to none. | Untick that device and click **Send** again, or ask an administrator about the address. |
| "Nothing was sent: you asked for 2 sends, one to each device you ticked, ..." | Each device counts as one send, and the limit of the last 24 hours leaves room for fewer. | Tick fewer devices, or send later. |
| "Axis cannot tell whether the mail server took it" | The connection was lost at the end of the message, or the server's answer could not be read. | Look on the device. Click **Send again** only when the book isn't there. |
| "Tried: the mail server answered or closed the connection before the end of the message, so it took nothing." | The server broke off the session while Axis wrote the message. | Nothing: Axis tries again in a few minutes. When it keeps failing, click **Check the server**. |
| "Not sent: the message is larger than the ... MB that the mail server said it takes when Axis last connected to it." | The server announced a smaller limit in the last day. | An administrator clicks **Check the server** on **Sending books**; when the server takes more now, send the book again. |
| **Check the server** says "the mail server did not answer in time" | The server didn't finish the check's steps within 30 seconds. | Check the server's name and port, and try again a minute later. |
| "Books cannot be sent to a Kindle through the mail server ..." under **Needs attention** | The server refused the sign-in, its certificate, or the sender, or offers no TLS. | Fix the settings on **Sending books**, then click **Check the server**. The notice ends when a send or a check passes. |
| The book's page has no **Read** card. | You are a user without **May read and send books**, the book has no file yet, or its file is in an ingest folder. | Ask an administrator to allow it under **Users**, or wait for the book's file. |
| "You may not read or download books: an administrator can allow it under Users." | The switch is off for your account. | Ask an administrator to turn it on. |
| "Axis cannot show this book: ..." on the **Read** card | Axis can't read the book's file: for example, it is locked by DRM, or it isn't a whole EPUB. | Download the file and read it in another program, if it can. |
| "Axis cannot show this book: Axis cannot open its file now" | The user that Axis runs as may not read the file or its folder, or the disk gives an error. | Let that user read the file and its folder, or check the disk. Then open the page again. |
| A MOBI, AZW or AZW3 book has no **Start reading** | Axis hasn't made its EPUB copy yet, or couldn't. The **Read** card says which. | Open **Contents** to put the copy first, and reload after a few seconds. When the card says why the copy can't be made, download the file. |
| "This file is locked by DRM, and Axis does not convert it." | The book's file is locked. Axis never removes DRM. | Download the file and read it in the program that it was sold for. |
| "Axis's converter is not working; an administrator has a notice." | The converter's programs are missing, aren't of this Axis, or don't pass their self-test. | An administrator opens **System**, then **Health**, then **Helper programs**, and reads the **The book converter** card. |
| "Disk one is read-only, so Axis cannot keep an EPUB copy there." | **Read-only storage** is on, or the disk is mounted read-only. | Switch **Read-only storage** off, or mount the disk read-write. Axis then makes the copy. |
| "Axis cannot show this chapter: ..." | That one chapter breaks a rule of the reader: for example, it isn't written in UTF-8, or it is larger than the reader takes. | Click **Next** for the next chapter, or download the book. |
| "Axis is busy showing other pages. Try again in a moment." | Axis builds two pages at a time, and more people are reading than it can serve now. | Wait a few seconds and reload the page. |
| "Too many files being sent" | Axis sends at most eight files at once, books and videos together. | Wait a few seconds and try again. |
| "The disk is not there" | The disk that holds the book's file is offline. | Try again when the disk is back. See [Add disks and library folders](02-add-disks-and-library-folders.md). |

## Verified

- No browser was used. The reader's pages, the pictures and **Download**
  were checked by the test programs `test-web-books-read` and
  `test-book-read`, which read the answers as HTML and as headers.
- The EPUB copy was checked by the test programs `test-books-convert`,
  `test-web-books-read`, `test-book-convert` and `test-book-normalise`, on
  made-up MOBI files, with the real converter in its sandbox: the copy
  made and placed, the reader and **Download as EPUB** reading it, a copy
  removed or replaced by a link made again, a disk offline, a restart in
  each step of a conversion, and the notices. No real book was converted
  for this page. How the
  pages look in a browser, the column and the theme, a wide table that
  scrolls, pictures that load as you scroll, and the file that a browser
  saves are not seen.
- The rebuild of a chapter, the table of contents and the check of a
  picture were run for 60 seconds each under a fuzzer, with hostile
  chapters, contents and pictures as seeds.
- The switch **May read and send books** on the **Users** page, and the
  user's next page that sees it, were checked by the test program
  `test-web-auth`.
- Sending a book to a Kindle: on 2026-12-24 the owner sent nine made-up
  EPUBs by hand through Gmail (`smtp.gmail.com`, port 587, STARTTLS, a
  sign-in with an app password) to a Kindle address whose approved list
  held the Gmail address: a control, and for each of four faults for which
  Amazon was believed to refuse an EPUB, one file as it is and one
  repaired. Gmail answered 250 to each, all nine arrived on the Kindle and
  open, and Amazon reported no refusal. So the app password works, and
  Amazon took the four faults as they were, which is why Axis sends a book
  as it is filed. That test was not made through Axis: Axis's own mail
  client has not talked to Gmail or any real mail server.
- Renaming a device, the fields that a phone doesn't correct, the empty
  **Address Axis sends from** (the From line and the envelope taken from
  the user name, the refusal when the user name isn't an address) and the
  words of the **Send to Kindle** card were checked by `test-books-kindle`
  and `test-web-books-kindle`, as HTML and headers, on made-up books and
  addresses. No phone or browser was used, so that a phone's keyboard
  leaves the fields alone is believed from the attributes, not seen.
- Sending one book to several devices in one click was checked by
  `test-books-kindle` and `test-web-books-kindle` on made-up books and
  addresses: two sends made together, two messages at the stand-in mail
  server each to its own address, the boxes ticked when the card opens,
  no box ticked, a revoked device or another person's device among those
  ticked (nothing sent), a limit with room for one of two (nothing sent),
  the confirmation page with nothing sent before its button, and a page of
  before that posts one device. No browser or phone was used, so how the
  boxes wrap on a phone is believed from the style sheet, not seen. That
  Amazon delivers to a family member's Kindle once their own account
  approves the address that Axis sends from is believed, not tried.
- The default device was checked by `test-web-books-kindle` on made-up
  books and addresses: the first device ticked before any choice, **Make
  default**, the default device removed, and another person's device
  refused. No browser or phone was used.
- Axis's mail client, the sends, the devices and the pages were checked by
  the test programs `test-mail`, `test-books-kindle` and
  `test-web-books-kindle`, against a stand-in mail server on this machine
  with a certificate of the tests' own: TLS and STARTTLS, a wrong
  certificate, a server without STARTTLS, text injected before TLS, a
  sign-in refused, the size limits and a limit forgotten after a day, every
  kind of answer to the end of a message, an answer or a close before the
  end, answers a byte at a time and a server that reads the message
  slowly, a handshake that never begins, **Check the server** within its
  30 seconds, a send revoked before its end, a restart in its states, a
  followed author's book after the history's clean-up, and the password,
  whole or a part of it given back across the cut of an answer, in no
  page, row or log line. What the server's answers say, and what Axis
  keeps of them with a secret placed in them, was read for two minutes
  under a fuzzer. That a mail connection is refused while the outbound
  interface is down was checked by `test-outbound` in a network namespace
  of its own.
- A security review of Send to Kindle was made on 2026-12-23 by an
  automated reviewer: an AI agent session that wrote none of its code. No
  person reviewed it. It read the mail client, the sends, the pages and the
  migration against the design, and tried them with test programs of its
  own against a mail server of its own on this machine, never a real one:
  who may send and to which address, TLS and the certificate, the
  message's headers, the limits, the forms, a connection dropped at each
  step, and the migration on a database with data. Those held. It found
  that part of the mail password, given back by a server, could be kept in
  a send's record; that a followed author's book could be mailed again a
  year later, after the history's clean-up; that a server answering a byte
  at a time could hold the sends for days; and five smaller faults. Each
  is fixed, with a test that fails without its fix. It didn't try a server
  that agrees only TLS 1.1, a shutdown while a server answers the end of a
  message, more than one send at a time, or a book of the MOBI family sent
  as its copy.
- Not tried: any mail service other than Gmail, a file near the size
  limits, a PDF or a large EPUB sent to a real Kindle, a book of the MOBI
  family sent as its copy, Amazon's answer to a document it refuses, and
  the pages in a browser or on a phone.
