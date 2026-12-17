# Run your own Matrix server for notices

This page shows you how to run a small Matrix homeserver of your own, so that
Axis can send its notices to a Matrix room and you can read them in a Matrix
app on your phone. Allow about 45 minutes, and a few more for the phone.

If you use a coding agent, it can follow the skill
`.claude/skills/matrix-server-setup/SKILL.md` in a copy of this repository,
which walks through this page with you and stops for your word before it
changes anything outside the new server's own folder.

## What you get and what it costs

When you finish, you have:

- A homeserver that runs in a container beside Axis, for you and your
  household, and not for the public.
- An account for you, an account for Axis, and a room that holds Axis's
  notices.
- The notices in a Matrix app on your phone, with a push notification when one
  arrives.

It costs one small container, about 150 MB of memory when idle, and a disk
folder that grows with what you say in your rooms. You look after it: you
back it up and you upgrade it ([Keep it](#keep-it)).

What the phone must reach decides how you set it up. Choose one:

| The phone is | What you do | Cost |
| --- | --- | --- |
| On the home network only | Publish the homeserver's port on the server's address. | Nothing more. No notice reaches you away from home. |
| Away from home, through a VPN to your home network | As above, and the VPN brings the phone home. | A VPN you already run. |
| Anywhere, through the internet | Put the homeserver behind a reverse proxy with TLS, as [Run behind a reverse proxy](13-run-behind-a-reverse-proxy.md) does for Axis. | A host name, a certificate, and a port open to the internet. |

Federation, which lets your server talk with other Matrix servers, is
optional and off in this page. Notices and household chat do not need it.
Leave it off unless you know why you want it.

## Choose the homeserver

This page uses Tuwunel. The facts below were checked on 2026-12-17 in the
projects' own documentation and repositories.

- **Tuwunel** (`matrix-construct/tuwunel`) is a Matrix homeserver written in
  Rust, the successor of conduwuit. Its latest release is 2.1.1, of
  2026-12-15, and its repository had a change the day it was checked. It
  publishes container images, `ghcr.io/matrix-construct/tuwunel` and
  `docker.io/jevolk/tuwunel`, with a tag for each release, such as `v2.1.1`.
  It keeps its data in an embedded database (RocksDB) in one folder: there is
  no second database to run. It ships a health check, and its documentation
  has a Compose file, backup and upgrade pages.
- **Synapse** (`element-hq/synapse`) is the reference homeserver, with an
  image `ghcr.io/element-hq/synapse`, and its latest release is 1.167.1, of
  2026-12-17. It is also maintained and well documented. Its documentation
  recommends PostgreSQL for anything but a test, so a household runs two
  containers and a configuration file to start, and it uses more memory.
- **Continuwuity** is another maintained fork of conduwuit, with the same
  shape as Tuwunel. This page does not use it.

For a household that wants notices and a little chat, Tuwunel is the smaller
thing to run and to back up: one container, one folder. Choose Synapse
instead when you want what only it offers, such as a large community, or
administration tools built for it.

## Run the server

Make a folder for the server, apart from Axis's own. Do not add the server
to Axis's Compose file: you upgrade, back up and stop it on its own.

1. In the folder, make `compose.yaml`. Change the lines marked EDIT.

   ```yaml
   name: matrix-home

   services:
     homeserver:
       # EDIT: the release you have read the notes of.
       image: ghcr.io/matrix-construct/tuwunel:v2.1.1
       restart: unless-stopped
       # An upgrade can run a database migration that must not be cut short.
       stop_grace_period: 30m
       ports:
         # The server's port on this machine. Add an address in front, such as
         # "127.0.0.1:8008:6167", to keep it from the network.
         - "8008:6167"
       volumes:
         - tuwunel-data:/var/lib/tuwunel
       healthcheck:
         test: ["CMD", "tuwunel", "--health-check"]
         interval: 30s
         timeout: 10s
         retries: 3
         # An upgrade's migration keeps the server from answering.
         start_period: 30m
       environment:
         # EDIT: the name in your account ids, such as @alex:example.com. You
         # cannot change it after you make accounts.
         TUWUNEL_SERVER_NAME: example.com
         TUWUNEL_DATABASE_PATH: /var/lib/tuwunel
         TUWUNEL_ADDRESS: 0.0.0.0
         TUWUNEL_PORT: 6167
         TUWUNEL_ALLOW_REGISTRATION: "false"
         TUWUNEL_ALLOW_FEDERATION: "false"

   volumes:
     tuwunel-data:
   ```

   The server name is a name for your accounts. It does not have to be a
   host name that resolves: `example.com` is a placeholder, and a name you own
   is better if you ever turn federation on. Registration is closed, so
   nobody can make an account but you, with the command below.

2. Start it:

   ```sh
   docker compose up -d
   ```

   With Podman, use `podman compose up -d`.

3. Check that it is healthy and answers. The status says `healthy` after
   about 30 seconds, and the second command prints the Matrix versions it
   speaks:

   ```sh
   docker compose ps
   curl http://127.0.0.1:8008/_matrix/client/versions
   ```

## Make the accounts

With registration closed, you make accounts with the server's own
administrator command. The database lets only one process open it, so stop
the server, run the command once in a container of its own, and start the
server again. The first account made is the server's administrator, so make
yours first.

1. Stop the server and make both accounts:

   ```sh
   docker compose stop
   docker compose run --rm homeserver \
     --execute "users create-user alex" \
     --execute "users create-user axis" \
     --execute "server shutdown"
   docker compose up -d
   ```

2. The command prints a password for each account, once. Keep each in your
   password manager. Do not paste either into a chat or a ticket. To choose a
   password yourself, put it after the name: `users create-user alex
   a-long-password`. It is then in your shell's history.

The account ids are `@alex:example.com` and `@axis:example.com`. Axis takes
the name `axis` alone, as [Sign in and choose a room](26-get-notices-outside-axis.md#sign-in-and-choose-a-room)
says.

## Reach it from your phone

### On the home network

1. Find the server's address on the home network, such as `192.0.2.10`.
2. Install Element X, or Element, on the phone. Choose to sign in to a
   different server, and enter `http://192.0.2.10:8008` as the homeserver.
   Sign in as `alex` with the password from the last step.

An app can refuse a server without TLS. If yours does, use a VPN, or the
next part.

### From the internet, through a reverse proxy

Follow [Run behind a reverse proxy](13-run-behind-a-reverse-proxy.md) and the
[Traefik example](../deploy/examples/traefik/README.md) for the proxy and the
certificate, with these changes:

1. Give the homeserver the host name `matrix.example.com`, and route it to
   the container's port 6167. The Matrix client path, `/_matrix`, must reach
   the homeserver, and nothing else of the homeserver has to be public. Do
   not publish port 8008 to the internet.
2. Tuwunel's documentation says that, behind a reverse proxy, you set
   `TUWUNEL_HTTP__IP_SOURCE` to the header that the proxy writes, for example
   `rightmost_x_forwarded_for`, so that the server sees the visitor's
   address. Set it only when the proxy is the one way in.
3. If the server name differs from the host name (`example.com` for accounts,
   `matrix.example.com` for the server), the phone app finds the server by
   asking `https://example.com/.well-known/matrix/client`. Tuwunel serves it
   when you set `TUWUNEL_WELL_KNOWN__CLIENT: https://matrix.example.com`, and
   the proxy sends `/.well-known/matrix` of `example.com` to it. If the server
   name and the host name are the same, you need no `.well-known`. Axis does
   not read `.well-known` at all: it takes the address that you type, so
   give it the address that the app shows as the homeserver.

Then sign in on the phone as `alex` with `https://matrix.example.com`.

### Push notifications

Element X and Element do not hold a connection open to your server all day.
Your homeserver tells the app's own push gateway about a new message, and the
gateway wakes the phone through Google's or Apple's push service, or through
UnifiedPush. Therefore:

- The homeserver needs outbound internet access to the gateway. A homeserver
  that cannot reach out sends no push, and the app shows the notice only when
  you open it.
- Push does not need the homeserver to be reachable from the internet, only
  the phone to reach it.

Tuwunel by default refuses to send to a push gateway on a private address.
That matters only if you run a gateway of your own, such as ntfy, on the home
network.

## Hand over to Axis

Go to [Add a Matrix room](26-get-notices-outside-axis.md#matrix) and give
Axis the address, as the phone shows it, `axis` and the Axis account's
password. Type the password into Axis's page yourself.

One thing to watch: Axis sends plain text, so its room must not be
encrypted. A room that the phone app makes may be encrypted by default. Let
Axis make the room ([Create a room for the notices](26-get-notices-outside-axis.md#create-a-room-for-the-notices)),
with `@alex:example.com` as the person to invite, or make an unencrypted room
in the app. Accept the invitation on the phone, and choose **Send a test**.

## Keep it

- **Back up.** The data is the volume `tuwunel-data`: the database and the
  uploaded media. Stop the server so that the copy is whole, copy the volume,
  start the server:

  ```sh
  docker compose stop
  docker run --rm -v matrix-home_tuwunel-data:/data:ro -v "$PWD":/backup:z \
    docker.io/library/alpine tar czf /backup/tuwunel-data.tar.gz -C /data .
  docker compose up -d
  ```

  Keep the file on another disk. Restoring a copy needs one more step, to
  clear one-time keys; Tuwunel's backup page says how. A server that holds
  only notices loses little when it is lost: you can make the accounts and
  the room again.
- **Upgrade.** Read the release notes at
  `https://github.com/matrix-construct/tuwunel/releases`, change the tag in
  `compose.yaml`, back up, and run `docker compose up -d`. The first start
  after an upgrade can take minutes: do not stop it. The 30 minute stop
  grace in the file is for that.
- **Stop.** `docker compose stop` stops the server and keeps its data.
  `docker compose down` removes the container and keeps the volume.
  `docker compose down -v` also removes the data: use it only to start over.

## What can go wrong

| What you see | What to do |
| --- | --- |
| Axis says it cannot reach the homeserver | Open the address Axis shows in a browser from the machine that runs Axis, with `/_matrix/client/versions` after it. From a container, `localhost` is the container: use the server's address on the network, and the port you published. Check `docker compose ps` for `healthy`. |
| Sign-in refused | Use the name alone, `axis`, and the password printed for it. A password with a typing slip is the usual cause. Reset the password: stop the server and run the command of [Make the accounts](#make-the-accounts) with `--execute "users reset-password axis"` in place of the two `create-user` lines. It prints a new password. |
| The test message does not arrive | The room is encrypted, or the Axis account is not in it. Check in the app that the room has no lock. Let Axis create the room. |
| No push on the phone | The app shows the message when you open it, but nothing wakes the phone: the homeserver cannot reach the app's push gateway, or the app's notifications are off in the phone's settings. Check the homeserver's log, and the battery settings for the app. |
| The server does not start after an upgrade | Read the log with `docker compose logs`. A migration takes minutes and logs its progress: wait. |
| The app refuses `http://` | Use a VPN, or the reverse proxy with TLS. |

## Verified

Checked on 2026-12-17 against Tuwunel 2.1.1, on one machine with rootless
Podman 6.2 and `podman compose`, with the port published on `127.0.0.1:18008`
and no part of it reachable from outside:

- The Compose file started; the container reported `healthy` with the health
  check as written; `/_matrix/client/versions` answered.
- Both accounts were made with the `--execute` command above. The first was
  given administrator rights.
- With `curl`, as Axis does: a password login for the `axis` account returned
  a token (device name "Axis notices"); `whoami` returned `@axis:example.com`;
  an unencrypted room was created with `@alex:example.com` invited; alex
  logged in and joined; an `m.room.message` sent as `axis` was read back as
  alex; the room had no `m.room.encryption` state.
- With `TUWUNEL_WELL_KNOWN__CLIENT` set, the server answered
  `/.well-known/matrix/client` with the address given.
- `users reset-password axis`, run the same way, printed a new password.
- The backup command, with another image that has `tar` in place of Alpine,
  made an archive of the stopped server's volume and the server started
  again.

Not verified: Axis itself against this server (the `curl` steps are those
Axis makes), Element X or Element on a phone, push notifications, the
reverse proxy with a certificate, reaching the server from outside, a
restore, an upgrade, and federation. The Tuwunel notes in this page on the
proxy header, push and restore are from its documentation and not run.
