# Get music from Soulseek

This page shows you how to let Axis ask Soulseek for your albums. Soulseek is
a network on which people share their music with each other. Axis doesn't
connect to it. It asks slskd, a Soulseek program with a web page that you run
yourself, to search and to download under your Soulseek account. The page also
shows you how to read what Axis does there, and what to do when it stops. The
example album is "Copperfen Nights" by Bo Sample. Allow about 30 minutes when
slskd isn't running yet.

Axis asks Soulseek for an album only when your indexers have no release of a
format that the album's format profile prefers. It chooses among the folders
that people share as it chooses among releases, asks one person for one
folder, and checks and files the songs as it does for any download. It never
replaces or removes an album that is in your library because Soulseek has
another copy.

Everything here is off until you switch it on, and nothing is sent to Soulseek
before you confirm the account.

> **Caution:** Axis acts under your own Soulseek account. Other people see its
> name with each search and each download. If Soulseek's server ends the
> account's access, you lose it for your own use too, with any privileges you
> bought. A person who bans the account stops your own downloads from them too.
> The files come from strangers. What the law where you live allows you to
> take and to share is yours to answer for.

Movies, TV and Books have no such source.

## Before you begin

You need:

- An administrator account, the Music module switched on, and a library folder
  for Music. See [Find and download music](39-find-and-download-music.md).
- slskd 0.26.0 or later, and below 1.0.0, that you run and that is logged in to
  Soulseek. The next section starts one. You make the Soulseek account by
  logging in from slskd for the first time with a name that nobody has; Axis
  never asks for the account's password.
- A disk that Axis knows, which holds slskd's downloads folder, and on which
  Axis can read and write.
- **Read-only storage** switched off in **Settings**.

### What the network's rules say

Read [Soulseek's rules](https://www.slsknet.org/news/node/681) before you go
on. They say:

> Spammers, automated clients (robot/bot), combinations of such, or scripts
> otherwise failing to implement the full range of Soulseek features are not
> allowed to connect to the Soulseek service.

Soulseek has a search of its own for what a program repeats, the wishlist
search. slskd doesn't send it. Each search that Axis makes reaches the server
as an ordinary search, like one that you type in slskd. That's why Axis has
two switches: one for the searches that you ask for, and one for those of the
schedule. Whether to use either, and above all the second, is your decision.

### What you share

The network expects its users to share. Some people limit or refuse those who
share nothing. What is shared is your choice in slskd's configuration: see
[slskd's page about shares](https://github.com/slskd/slskd/blob/master/docs/config.md#shares).
Share only what you may legally share. Axis shares nothing itself, never
changes what slskd shares, and only shows how many folders and files slskd
says it shares.

If slskd shares its downloads folder, what Axis fetches is shared from the
moment it lands until Axis files it. Leave the downloads folder out of the
shares if you don't want that.

## Run slskd beside Axis

If slskd runs already, go on with [Make a key for Axis](#make-a-key-for-axis).

With Compose, add slskd to the file that runs Axis. Axis and slskd see the
same disk. Replace the values that are marked:

```yaml
services:
  axis:
    # Keep what your file has. Add the network with a fixed address.
    networks:
      soulseek:
        ipv4_address: 192.0.2.10   # EDIT: a free address in the subnet below; the key's cidr is this address
  slskd:
    image: slskd/slskd:0.26.2
    user: "1000:1000"           # EDIT: the user and group that Axis runs as
    restart: unless-stopped
    volumes:
      - slskd-app:/app
      - /path/to/data/downloads/slskd:/app/downloads   # EDIT: on a disk that Axis knows
    ports:
      - "127.0.0.1:5030:5030"   # slskd's web page, on this machine only
      - "50300:50300"           # the port that other people's programs connect to
    networks:
      - soulseek
networks:
  soulseek:
    ipam:
      config:
        - subnet: 192.0.2.0/24  # EDIT: a private subnet that you don't use yet
volumes:
  slskd-app:
```

1. Make the folder `/path/to/data/downloads/slskd`, owned by that user.
2. Keep every network that `axis` has in your file, and add `soulseek`.
3. Start it: `docker compose up -d`.
4. Open slskd's web page. Change its own sign-in, and set the Soulseek name and
   password in its configuration, as
   [slskd's documentation](https://github.com/slskd/slskd/blob/master/docs/config.md)
   says. Wait until it says that it's logged in.

With Kubernetes, run slskd as a Deployment with one replica and a Service on
port 5030, and mount the volume that holds its downloads into both pods.

If slskd runs inside a VPN container's network, Axis reaches it at that
container's address.

## Make a key for Axis

Axis signs in to slskd with an API key. Make one for Axis alone.

1. Make up a random text of 16 to 255 characters. For example, run
   `openssl rand -hex 24`.
2. In slskd's configuration file, `slskd.yml` in its `/app` folder, add:

   ```yaml
   web:
     authentication:
       api_keys:
         axis:
           key: the-random-text-that-you-made
           role: readonly
           cidr: 192.0.2.10/32
   ```

3. Set `cidr` to the one address that Axis reaches slskd from, here the address
   of the Compose file above.
4. Restart slskd.

[slskd's page about API keys](https://github.com/slskd/slskd/blob/master/docs/config.md#api-keys)
has the details.

> **Warning:** Keep this key as you keep a password. In slskd 0.26.2, any key, a
> read-only one too, can send messages and speak in rooms under your Soulseek
> account, read your private conversations, and cancel your downloads and
> uploads. It can also delete files in the downloads folder if you let slskd do
> that. Spam sent under an account gets it banned.

The real limit of a key is `cidr`. If a reverse proxy or a VPN container's
network stands between Axis and slskd, slskd sees that address instead, and
anything behind it can use the key. Anyone on the network can read a key that
is sent over plain `http`: use `https`, or limit the key to Axis's address.
slskd writes the first four characters of a key that it refuses into its log.

Axis stores the key as it stores every client's password: no page, log or
notice shows it.

## Add slskd to Axis

1. Open **System**, then **Sources**, then **Download clients**.
2. In **Add a download client**, fill in the form:

   - **Name**: for example `slskd`.
   - **Kind**: **slskd**.
   - **Address**: where Axis reaches slskd, such as `http://slskd:5030`.
   - **API key or password**: the key that you made.
   - **Downloads folder, as slskd sees it (slskd only)**: `/app/downloads`,
     unless you changed it in slskd.
   - **Category or label**: leave it empty. Axis then uses a folder
     `axis-slskd` in the downloads folder, and touches nothing outside it.

3. Select **Add the download client**.
4. Open the client. In **Path mappings**, enter `/app/downloads` as the
   **Client's path**, choose the **Disk**, enter the same folder as the **Path
   on the disk**, here `downloads/slskd`, and select **Add the mapping**.
5. Select **Test this download client now**.

   Axis asks slskd for its version and its state, puts an empty file into its
   own folder, and asks slskd whether it sees it. Nothing of this reaches
   Soulseek. The state is **Working**. When slskd isn't logged in, the note
   says so.

## Confirm the account and switch it on

1. Open **Media**, then **Music**, then **Music settings**, and find the card
   **Soulseek**.
2. Choose slskd in **slskd that Axis asks**.
3. Select **Search Soulseek**, and leave **Search Soulseek on the schedule**
   off.
4. Select **Save**.

   Axis doesn't switch it on yet. It opens a page that names the account that
   slskd is logged in with, and says what using it can cost.

5. Read it. If it's the account that you want, select **Use this account**.
   Otherwise, select **Cancel**: the switch stays off.

The card says **Starting**, and then **Working**.

Axis keeps who confirmed the account and when, and not its name. It asks again
when you choose another slskd, or change its address, its base path or its key.
If you log the same slskd in with another account later, Axis doesn't notice.

## Ask for an album

1. Open the album's page. It needs a library folder.
2. Select **Search now**.

   Axis asks your indexers. When none has a release of a format that the
   profile prefers, it asks Soulseek too, with the artist and the album's
   title. The **Search** card says "Soulseek: asked; the answer comes within
   about a minute."

3. Open the page again after a minute. The card says how many folders hold the
   album and how many people answered. Axis asks for the best one by itself.
   Until slskd has the folder, the album reads **Waiting to download**, and its
   page says what the folder waits for, such as slskd being busy. A folder that
   waits for 6 hours is given up. Once slskd has it, the album reads
   **Downloading**, and **Activity** shows the download.

While the answer is on its way, for an hour at most, Axis takes no release of
a lower format from your indexers.

To choose yourself, select **Search by hand**. Its list shows each folder with
the person who shares it, its format, its size, its files with their rate by
size, and below "The peer says" what that person's program claims: the rate,
whether a slot is free, how many files wait in its queue, and its speed. Axis
trusts the sizes and not the claims. Above the list, a line counts the folders
that Axis left out, with the reasons. Nothing is fetched until you select
**Grab this one**.

After the import, Axis deletes the download's folder in slskd's downloads
folder with everything in it, even a song that the import didn't file.

### Let the schedule ask too

With **Search Soulseek on the schedule** on, Axis also asks Soulseek by itself
for the albums that it still looks for: at most one every 12 minutes, the pace
that Soulseek gives wishlist searches, and at most three times for one album.
Read [the network's rules](#what-the-networks-rules-say) again before you
switch it on. While it's off, only your own **Search now** or **Search by
hand** searches Soulseek.

## Keep within the limits

| Setting | Default | Most | What it does |
| --- | --- | --- | --- |
| **Searches in an hour** | 10 | 20 | Searches in any 60 minutes, yours and the schedule's. |
| **Searches in a day** | 100 | 200 | The same for a day, from 00:00 UTC. |
| **Folders asked for in a day** | 10 | 20 | How many folders Axis asks people for. |
| **Wait in a person's queue, in minutes** | 120 | 720 | A folder that waits this long with no song coming is given up, and the next release is taken. |
| **Days before a failed folder is tried again** | 7 | 90 | For a folder that failed by the fault of the person who shares it. |

The schedule uses at most half of each of the first three. Two requests are at
least 30 seconds apart. A search of yours that can't be sent within 6 hours is
dropped, and the album's **Search** card says so. The card **Soulseek** shows
what is used today.

## When Axis stops

Axis can't tell whether Soulseek banned the account or the network was down. So
it goes by how long slskd's login is gone, and asks for nothing meanwhile:

| What Axis sees | What it does |
| --- | --- |
| The login is back within 5 minutes | It goes on. |
| The login is back after 5 to 60 minutes | It waits 10 minutes more, and uses half the day's limits for 24 hours. |
| The login is lost again within those 24 hours, for 5 minutes or longer | It stops. |
| slskd isn't logged in, or doesn't answer, for longer than an hour | It stops. |
| The login is lost after each of three requests in a row | It stops. |
| Three people ban the account within 30 days | It stops. |
| Nobody answers five searches in a row | It rests for 24 hours. When nobody answers the next search either, it stops. |

Only you end a stop. **Needs attention** has one notice, which links to the
page of the stop. To end it:

1. Select **Review the stop** in the notice or on the card.
2. Read what happened, what slskd says now, and what Axis asked for in the 24
   hours before.
3. In slskd, look at the log for "Disconnected from the Soulseek server" and its
   reason, at the **Downloads** list for transfers rejected with "Banned" or
   "File not shared.", and at your private messages. Axis never reads those, so
   a complaint reaches you only there.
4. Select **Try the connection**.
5. When slskd is logged in and the connection works, select
   **Switch Soulseek on again**. Axis waits 10 minutes, and uses half the day's
   limits for 24 hours. Otherwise, select **Keep it stopped**.

While slskd isn't logged in, it keeps trying by itself, about every 5 minutes.
If you think that the account is banned, disconnect slskd on its own page,
under **System**.

Before you stop slskd for longer than an hour, switch **Search Soulseek** off.
A line or a VPN that drops for longer than 5 minutes every day makes Axis stop
again and again. A faster reconnect is the cure.

### A person who banned the account

The card lists the people who banned the account, with their words. Axis asks
them for nothing. To let Axis ask one of them again, select **Allow again**,
read what it means, and confirm. Their own ban stands until they lift it.

## What Axis does at slskd, and what it doesn't

These are all the calls that Axis makes:

| For | Call |
| --- | --- |
| Whether slskd asks for a key | `GET /api/v0/session/enabled` |
| Its version, and its state | `GET /api/v0/application/version`, `GET /api/v0/application` |
| A search | `POST /api/v0/searches`, and `GET`, `PUT` (cancel) and `DELETE` of that search, and `GET` of its `responses` |
| One folder of a person | `POST /api/v0/users/{username}/directory` |
| The songs of one folder | `POST /api/v0/transfers/downloads/batches`, and `GET` of that batch |
| Cancel or remove a download of Axis's | `DELETE /api/v0/transfers/downloads/{username}/{id}` |
| What is in Axis's own folder | `GET /api/v0/files/downloads/directories/{folder}` |

Axis never:

- shares a file, or changes slskd's settings, shares or connection;
- sends or reads a message, or enters a room;
- lists, cancels or removes a download or a search that isn't its own;
- replaces an album that is in your library by itself.

Three things that you can see in slskd:

- Axis's searches are in slskd's list until Axis deletes them, soon after each
  answer.
- When Axis asks for a file that you fetched from the same person before,
  slskd marks your older entry as removed. Your file stays.
- When slskd restarts during a download of Axis's, it can ask for the same
  files again by itself. Those land outside Axis's folder, and are yours to
  keep or delete.

## Switch Soulseek off

On the card, clear **Search Soulseek** and select **Save**. Axis sends nothing
more to Soulseek. What waits is dropped. A download that slskd has already
goes on to its end, and is filed. Your settings stay.

## Retire Soularr

If Soularr searches Soulseek for you now, take these steps yourself. Axis
never stops or changes another program.

1. Add slskd to Axis, switch **Search Soulseek** on, and have one album found
   and filed through it.
2. Stop Soularr.
3. Only if you want the schedule to ask Soulseek, switch
   **Search Soulseek on the schedule** on. Never run it beside Soularr: together they make the
   searches of both.
4. In slskd's configuration, remove the key that you made for Soularr.
5. What Soularr fetched and never imported stays in slskd's downloads folder.
   Put the albums that you want into an import folder: see
   [Put music into an import folder](44-put-music-into-an-import-folder.md).
6. Delete Soularr's own files. Its configuration holds keys.

## Troubleshooting

| What you see | Why | What to do |
| --- | --- | --- |
| "Axis needs slskd 0.26.0 or later" on the client | slskd is too old to put a download into a folder that Axis names. | Update slskd. |
| **Access refused** on the client | slskd refused the key, or Axis's address isn't in the key's `cidr`. | Compare the key. Look in slskd's log for the address that it saw, and correct `cidr`. |
| **Setup needed**, "the path mapping does not lead to slskd's downloads folder" | Axis put a file where slskd doesn't see it. | Correct the path mapping, or **Downloads folder, as slskd sees it**. |
| "No account to confirm yet" | slskd isn't logged in, or doesn't answer. | Log slskd in, then select **Try the connection**. |
| The card says **Waits for you** | The address, the base path or the key of slskd changed, or you chose another slskd. | Select **Confirm the account**. |
| "Soulseek: waiting: the day's budget is used until ..." on an album | Axis asked as much as it may in a day. | Wait. If the line says that your search is dropped before then, select **Search now** again after that time. |
| "Soulseek: nobody answered on ..." | Nobody who is online shares the album under that name. | Try again another day. |
| Every folder is left out as "locked by the person who shares them" | Those people share only with their friends. | Nothing. |
| A folder waits for hours in a queue, and is given up | The person serves others first. | Nothing: Axis takes the next release. Or raise **Wait in a person's queue, in minutes**. |
| slskd deletes a finished download before Axis files it | slskd is set to delete completed files after a time. | Switch that off in slskd, or make the time longer. |

## What Axis doesn't do yet

- Axis asks Soulseek for whole albums, and not for one song.
- Axis takes no album in more than six disc folders.
- Axis can't see that the server drops or throttles your searches, unless
  nobody answers at all.

## Verified

- Nothing on this page ran against the Soulseek network or under a real
  account. The tests never connect to it.
- The card, the page of the account, the page of a stop, **Allow again**, the
  **Search** card, **Search by hand** and the notice are covered with a real
  database and a stand-in slskd (`tests/test-web-music.c`), and the form of the
  download client by `tests/test-web-downloads.c`. People's names, folders and
  words that hold markup are among the cases.
- The searches, the limits, the stops, the downloads and the import are covered
  the same way (`tests/test-music-soulseek.c`,
  `tests/test-music-soulseek-fetch.c`, `tests/test-download-slskd.c`).
- The calls were tried against a real slskd 0.26.2 that had no network
  (`make check-slskd`). How it answers while it is logged in is read from its
  source.
- The Compose file on this page was not run.
- The pages were looked at as saved files in one desktop browser, and not used
  in one.
