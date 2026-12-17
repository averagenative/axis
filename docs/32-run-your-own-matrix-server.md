# Run your own Matrix server for notices

This page shows you how to run a small Matrix homeserver of your own, so that
Axis can send its notices to a Matrix room and you can read them in a Matrix
app on your phone. The main path runs Synapse with PostgreSQL. If you have a
small machine, or you do not want to run a database,
[A lighter alternative: Tuwunel](#a-lighter-alternative-tuwunel) is one
container. Allow about 45 minutes, and a few more for the phone.

If you use a coding agent, it can follow the skill
`.claude/skills/matrix-server-setup/SKILL.md` in a copy of this repository,
which walks through this page with you and stops for your word before it
changes anything outside the new server's own folder.

## What you get and what it costs

When you finish, you have:

- A homeserver that runs in containers beside Axis, for you and your
  household, and not for the public.
- An account for you, an account for Axis, and a room that holds Axis's
  notices.
- The notices in a Matrix app on your phone, with a push notification when one
  arrives.

It costs two small containers, Synapse and PostgreSQL, and a disk that grows
with what you say in your rooms. Synapse uses more memory than Tuwunel does.
You look after it: you back it up and you upgrade it ([Keep it](#keep-it)).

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

This page uses Synapse with PostgreSQL, and offers Tuwunel as a fallback. The
facts below were checked on 2026-12-17 in the projects' own documentation and
repositories.

- **Synapse** (`element-hq/synapse`) is the reference homeserver. Its latest
  release is 1.167.1, of 2026-12-17. It publishes the image
  `ghcr.io/element-hq/synapse`, also on Docker Hub as `matrixdotorg/synapse`,
  with a tag for each release, such as `v1.167.1`. This page pins a release
  and does not use the `latest` tag. The image runs Synapse as one process.
  Its documentation says that the SQLite database Synapse starts with is for
  testing, and that you should use PostgreSQL for anything else. So a
  household runs two containers.
- **PostgreSQL** is the database. This page uses the official image
  `docker.io/library/postgres` with the tag `17.12`. PostgreSQL 17 is
  supported until November 2029, and 18 until November 2030. Synapse follows
  PostgreSQL's own support calendar and drops a version when it reaches its
  end of life, so pick a major version that has not.
- **Tuwunel** (`matrix-construct/tuwunel`) is a Matrix homeserver written in
  Rust. Its latest release is 2.1.1, of 2026-12-15. It keeps its data in an
  embedded database in one folder, so there is nothing else to run.
- **Continuwuity** is another maintained fork of conduwuit, with the same
  shape as Tuwunel. This page does not use it.

Choose Synapse unless your machine is small or you do not want to run
PostgreSQL. In that case choose Tuwunel. You can start over later with the
other one, but the accounts and rooms do not move between them.

## Run the server

Make a folder for the server, apart from Axis's own and outside any copy of
this repository. Do not add the server to Axis's Compose file: you upgrade,
back up and stop it on its own.

1. In the folder, make the file `db.env`, which holds the database password.
   Make the password with a command, so that nobody types it and nothing
   prints it. The file is readable by you alone. Never put it into a
   repository.

   ```sh
   (umask 077; pw=$(openssl rand -base64 24 | tr -d '/+=\n'); \
     printf 'POSTGRES_PASSWORD=%s\nPGPASSWORD=%s\n' "$pw" "$pw" > db.env)
   ```

   PostgreSQL reads `POSTGRES_PASSWORD` when it makes its database. Synapse
   reads `PGPASSWORD` through the PostgreSQL client library, so the password
   is not in `homeserver.yaml`. If you run on Docker Swarm or Kubernetes, use
   their secrets instead of a file.

2. In the same folder, make `compose.yaml`. Change the lines marked EDIT.

   ```yaml
   name: matrix-home

   services:
     db:
       # EDIT: a PostgreSQL release that is still supported. See "Keep it"
       # before you change its major version.
       image: docker.io/library/postgres:17.12
       restart: unless-stopped
       env_file: db.env
       environment:
         POSTGRES_USER: synapse
         POSTGRES_DB: synapse
         # Synapse needs the C collation and UTF8 encoding. The image makes
         # its first database with these settings, when the volume is empty.
         POSTGRES_INITDB_ARGS: "--encoding=UTF8 --locale=C"
       volumes:
         - postgres-data:/var/lib/postgresql/data
       healthcheck:
         test: ["CMD-SHELL", "pg_isready -U synapse -d synapse"]
         interval: 10s
         timeout: 5s
         retries: 5

     synapse:
       # EDIT: the release you have read the notes of.
       image: ghcr.io/element-hq/synapse:v1.167.1
       restart: unless-stopped
       env_file: db.env
       depends_on:
         db:
           condition: service_healthy
       ports:
         # The server's port on this machine. Remove "127.0.0.1:" to publish
         # it on the network.
         - "127.0.0.1:8008:8008"
       volumes:
         - synapse-data:/data
       healthcheck:
         test: ["CMD", "curl", "-fSs", "http://localhost:8008/health"]
         interval: 15s
         timeout: 5s
         retries: 3
         start_period: 30s

   volumes:
     postgres-data:
     synapse-data:
   ```

   PostgreSQL's data is in the volume `postgres-data`. Synapse's
   configuration, signing key and uploaded media are in `synapse-data`. With
   PostgreSQL 18 or later, mount `postgres-data` at `/var/lib/postgresql`
   instead, as the image's documentation says.

3. Make Synapse's configuration with the image's own `generate` mode. The
   server name is the name in your account ids, such as `@alex:example.com`.
   You cannot change it after you make accounts. It does not have to be a host
   name that resolves: `example.com` is a placeholder, and a name you own is
   better if you ever turn federation on.

   ```sh
   docker compose run --rm --no-deps \
     -e SYNAPSE_SERVER_NAME=example.com -e SYNAPSE_REPORT_STATS=no \
     synapse generate
   ```

   With Podman, use `podman compose`. The command writes `homeserver.yaml`, a
   log configuration and the server's signing key into the volume
   `synapse-data`. `homeserver.yaml` holds the server's secrets, including a
   registration shared secret that [Make the accounts](#make-the-accounts)
   uses.

4. Copy `homeserver.yaml` out of the volume, edit it, and copy it back.

   ```sh
   docker compose run --rm --no-deps -T --entrypoint cat synapse \
     /data/homeserver.yaml > homeserver.yaml
   ```

   Make these changes in your editor and keep every other line:

   - In `listeners`, remove the line `- federation` under `names`. The
     listener then serves only the client API.
   - Replace the `database` section, which names SQLite, with the PostgreSQL
     one. The host is the service name `db`. The password is not here.

     ```yaml
     database:
       name: psycopg2
       args:
         user: synapse
         dbname: synapse
         host: db
         cp_min: 5
         cp_max: 10
     ```

   - Add these lines:

     ```yaml
     # The address that clients use, as the phone shows it. Behind a reverse
     # proxy, this is the proxy's address.
     public_baseurl: https://matrix.example.com/
     # Nobody can make an account but you, with the command below.
     enable_registration: false
     # An empty list denies federation with all servers. Synapse's
     # documentation calls it the recommended way to turn federation off.
     federation_domain_whitelist: []
     ```

   - Replace the `trusted_key_servers` list, which names the project's
     default key server, with `trusted_key_servers: []`. Without federation, Synapse has no use for a
     key server, and it no longer warns about that server at start.

   Copy the file back into the volume:

   ```sh
   docker compose run --rm --no-deps -T --entrypoint sh synapse \
     -c 'cat > /data/homeserver.yaml' < homeserver.yaml
   ```

   The file holds secrets. Keep your copy private, or delete it after you copy
   it back.

   Two things keep federation off. `federation_domain_whitelist: []` makes
   Synapse refuse to federate with any server. Removing `federation` from the
   listener, and publishing no port 8448, keeps other servers from reaching the
   server at all. Synapse's documentation also says to firewall the federation
   port when you use a whitelist.

5. Start it:

   ```sh
   docker compose up -d
   ```

   With Podman, use `podman compose up -d`. PostgreSQL starts first, and
   Synapse waits for it to be healthy.

6. Check that both are healthy and that Synapse answers. The status says
   `healthy` for both after about 45 seconds, and the second command prints
   the Matrix versions that Synapse speaks:

   ```sh
   docker compose ps
   curl http://127.0.0.1:8008/_matrix/client/versions
   ```

   To check the database, run this command. It prints the collation `C` and
   the encoding `UTF8`:

   ```sh
   docker compose exec db psql -U synapse -c \
     "select datcollate, pg_encoding_to_char(encoding) from pg_database where datname = 'synapse'"
   ```

## Make the accounts

With registration closed, you make accounts with Synapse's own command, which
uses the registration shared secret that `generate` put in `homeserver.yaml`.
The command prompts for a password, so you type it in your own terminal and it
is in no file and no shell history. Make your own account first, as an
administrator, then the account for Axis:

```sh
docker compose exec synapse register_new_matrix_user -c /data/homeserver.yaml -u alex -a
docker compose exec synapse register_new_matrix_user -c /data/homeserver.yaml -u axis --no-admin
```

Keep each password in your password manager. Do not paste either into a chat
or a ticket. The account ids are `@alex:example.com` and `@axis:example.com`.
Axis takes the name `axis` alone, as
[Sign in and choose a room](26-get-notices-outside-axis.md#sign-in-and-choose-a-room)
says.

When both accounts exist, remove the shared secret, so that a copy of the file
cannot make accounts. Copy `homeserver.yaml` out as in step 4 above, delete the
line that starts `registration_shared_secret:`, copy it back, and run
`docker compose restart synapse`. The command then answers that no
`registration_shared_secret` is defined.

To reset a password later, sign in as `alex` for an access token, and send
`POST /_synapse/admin/v1/reset_password/@axis:example.com` with a JSON body
that has `new_password`, with the token as a bearer token. Synapse's
administrator documentation describes the call. Make the new password with a
command and send it from a file, so that it is not printed.

## Reach it from your phone

### On the home network

1. Remove `127.0.0.1:` from the port line in `compose.yaml`, run
   `docker compose up -d`, and find the server's address on the home network,
   such as `192.0.2.10`.
2. Set `public_baseurl` in `homeserver.yaml` to `http://192.0.2.10:8008/`, and
   restart Synapse.
3. Install Element X, or Element, on the phone. Choose to sign in to a
   different server, and enter `http://192.0.2.10:8008` as the homeserver.
   Sign in as `alex` with the password you chose.

An app can refuse a server without TLS. If yours does, use a VPN, or the
next part.

### From the internet, through a reverse proxy

Follow [Run behind a reverse proxy](13-run-behind-a-reverse-proxy.md) and the
[Traefik example](../deploy/examples/traefik/README.md) for the proxy and the
certificate, with these changes:

1. Give the homeserver the host name `matrix.example.com`, and route it to
   the container's port 8008. Synapse's documentation says to forward
   `/_matrix` and `/_synapse/client` to it. Nothing else of the homeserver has
   to be public: do not route `/_synapse/admin` to the internet, and do not
   publish port 8008 itself.
2. The listener that `generate` writes sets `x_forwarded: true`, so Synapse
   reads the visitor's address from the proxy's `X-Forwarded-For` header. That
   is right only when the proxy is the one way in.
3. If the server name differs from the host name (`example.com` for accounts,
   `matrix.example.com` for the server), the phone app finds the server by
   asking `https://example.com/.well-known/matrix/client`. Synapse serves that
   answer when `public_baseurl` is set, and the proxy sends
   `/.well-known/matrix/client` of `example.com` to it. If the server name and
   the host name are the same, you need no `.well-known`. Axis does not read
   `.well-known` at all: it takes the address that you type, so give it the
   address that the app shows as the homeserver.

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
Synapse has `ip_range_blacklist` for outgoing requests, push servers included,
and `ip_range_whitelist` for exceptions: its configuration manual describes
both. Either matters only if you run a gateway of your own, such as ntfy, on
the home network.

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

- **Back up.** Three things hold the server, and you need all three.
  - The database. `pg_dump` takes a consistent copy while the server runs. The
    custom format is smaller, and the command leaves out the one-time keys
    that Synapse's documentation says not to keep:

    ```sh
    docker compose exec -T db pg_dump -U synapse -Fc \
      --exclude-table-data e2e_one_time_keys_json synapse > synapse.dump
    ```

  - The data folder: the signing key, `homeserver.yaml` and the uploaded media
    (`media_store`). The configuration holds secrets, so keep this copy
    private:

    ```sh
    docker compose run --rm --no-deps -T --entrypoint tar synapse \
      czf - -C /data . > synapse-data.tar.gz
    ```

  - `db.env` and `compose.yaml`.

  Keep the files on another disk. To restore, start only the database
  (`docker compose up -d db`) on an empty volume, so that the image makes the
  empty `synapse` database with the `C` collation. Load the dump with
  `docker compose exec -T db pg_restore -U synapse -d synapse < synapse.dump`,
  unpack the data folder into the volume `synapse-data`, and start Synapse.
  Never restore into a database that already has tables. A server that holds
  only notices loses little when it is lost: you can make the accounts and the
  room again.
- **Upgrade Synapse.** Read the release notes at
  `https://github.com/element-hq/synapse/releases` and the page "Upgrading
  Synapse" in its documentation, change the tag in `compose.yaml`, back up,
  and run `docker compose up -d`. Going back to an older release can be hard,
  because the database schema changes: restore the backup you took before.
- **Upgrade PostgreSQL.** A change inside a major version, such as `17.12` to
  `17.13`, is a new tag and `docker compose up -d`. A change of the major
  version, such as 17 to 18, needs a dump and a restore, because PostgreSQL
  keeps a separate data folder for each major version. Stop Synapse with
  `docker compose stop synapse`, take the `pg_dump` above, and run
  `docker compose down`. Remove the volume `postgres-data` so that it is new,
  change the tag (and the mount path, for 18 and later), run
  `docker compose up -d db`, load the dump with `pg_restore` as above, and run
  `docker compose up -d`.
- **Stop.** `docker compose stop` stops the server and keeps its data.
  `docker compose down` removes the containers and keeps the volumes.
  `docker compose down -v` also removes the data: use it only to start over.

## What can go wrong

| What you see | What to do |
| --- | --- |
| Axis says it cannot reach the homeserver | Open the address Axis shows in a browser from the machine that runs Axis, with `/_matrix/client/versions` after it. From a container, `localhost` is the container: use the server's address on the network, and the port you published. Check `docker compose ps` for `healthy`. |
| Sign-in refused | Use the name alone, `axis`, and the password you chose. A typing slip is the usual cause. Reset the password with the administrator call in [Make the accounts](#make-the-accounts). |
| The test message does not arrive | The room is encrypted, or the Axis account is not in it. Check in the app that the room has no lock. Let Axis create the room. |
| No push on the phone | The app shows the message when you open it, but nothing wakes the phone: the homeserver cannot reach the app's push gateway, or the app's notifications are off in the phone's settings. Check the homeserver's log, and the battery settings for the app. |
| Synapse restarts, and its log says it cannot connect to the database | Check `docker compose ps` for the database being healthy, and that `db.env` has the same value for `POSTGRES_PASSWORD` and `PGPASSWORD`. PostgreSQL reads its password only when it makes the volume. If you changed `db.env` afterwards, change the password in the database, or start over with a new volume. |
| Synapse's log says the database has the wrong collation or encoding | The database was not made with `C` and `UTF8`. Start over with an empty `postgres-data` volume and the `POSTGRES_INITDB_ARGS` line. |
| `register_new_matrix_user` says that no `registration_shared_secret` is defined | You removed it, as advised. Put the line back, restart Synapse, make the account, and remove it again. |
| The app refuses `http://` | Use a VPN, or the reverse proxy with TLS. |

## A lighter alternative: Tuwunel

Choose Tuwunel when the machine is small, or when you do not want to run
PostgreSQL. It is one container with one folder of data, and it uses about
150 MB of memory when idle. It is younger than Synapse and has fewer
administration tools. The rest of this page applies to it as well: the phone,
push notifications and [Hand over to Axis](#hand-over-to-axis) are the same.
Use only this section for the server itself, in a folder of its own, and do
not run it beside Synapse.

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

   The server name is a name for your accounts. It does not have to be a host
   name that resolves. Registration is closed, so nobody can make an account
   but you, with the command in step 3.

2. Start it, and check that it is healthy and answers. The status says
   `healthy` after about 30 seconds, and the second command prints the Matrix
   versions it speaks:

   ```sh
   docker compose up -d
   docker compose ps
   curl http://127.0.0.1:8008/_matrix/client/versions
   ```

   With Podman, use `podman compose`.

3. Make the accounts with the server's own administrator command. The
   database lets only one process open it, so stop the server, run the command
   once in a container of its own, and start the server again. The first
   account made is the server's administrator, so make yours first.

   ```sh
   docker compose stop
   docker compose run --rm homeserver \
     --execute "users create-user alex" \
     --execute "users create-user axis" \
     --execute "server shutdown"
   docker compose up -d
   ```

   The command prints a password for each account, once. Keep each in your
   password manager. Do not paste either into a chat or a ticket. To choose a
   password yourself, put it after the name: `users create-user alex
   a-long-password`. It is then in your shell's history. The account ids are
   `@alex:example.com` and `@axis:example.com`.

4. For the reverse proxy, route the host name to the container's port 6167,
   and do not publish port 8008 to the internet. Tuwunel's documentation says
   that, behind a reverse proxy, you set `TUWUNEL_HTTP__IP_SOURCE` to the
   header that the proxy writes, for example `rightmost_x_forwarded_for`, so
   that the server sees the visitor's address. Set it only when the proxy is
   the one way in. If the server name differs from the host name, Tuwunel
   serves `/.well-known/matrix/client` when you set
   `TUWUNEL_WELL_KNOWN__CLIENT: https://matrix.example.com`, and the proxy
   sends that path of `example.com` to it.

5. Keep it:
   - **Back up.** The data is the volume `tuwunel-data`: the database and the
     uploaded media. Stop the server so that the copy is whole, copy the
     volume, start the server:

     ```sh
     docker compose stop
     docker run --rm -v matrix-home_tuwunel-data:/data:ro -v "$PWD":/backup:z \
       docker.io/library/alpine tar czf /backup/tuwunel-data.tar.gz -C /data .
     docker compose up -d
     ```

     Keep the file on another disk. Restoring a copy needs one more step, to
     clear one-time keys; Tuwunel's backup page says how.
   - **Upgrade.** Read the release notes at
     `https://github.com/matrix-construct/tuwunel/releases`, change the tag
     in `compose.yaml`, back up, and run `docker compose up -d`. The first
     start after an upgrade can take minutes: do not stop it. The 30 minute
     stop grace in the file is for that.
   - **Reset a password.** Stop the server and run the command of step 3
     with `--execute "users reset-password axis"` in place of the two
     `create-user` lines. It prints a new password.
   - **Stop.** `docker compose stop` keeps the data, `docker compose down`
     keeps the volume, and `docker compose down -v` removes the data.

   If the server does not start after an upgrade, read the log with
   `docker compose logs`: a migration takes minutes and logs its progress.

## Verified

Synapse with PostgreSQL, checked on 2026-12-17 against Synapse 1.167.1 and
PostgreSQL 17.12, on one machine with rootless Podman 6.2 and `podman compose`
(the `podman-compose` provider). The port was published on `127.0.0.1:18008`
only, and nothing else was reachable from outside:

- The Compose file started. `generate` wrote the configuration, which was
  edited as the page says. Both containers reported `healthy`, with the
  health checks as written, and `/_matrix/client/versions` and `/health`
  answered. Synapse connected to PostgreSQL with the password only in
  `PGPASSWORD`. The database had the collation `C` and the encoding `UTF8`.
- Both accounts were made with `register_new_matrix_user -c
  /data/homeserver.yaml`, one with `-a` and one with `--no-admin`, run with the
  password given by `-p` from a file, because the run had no terminal for the
  prompt. The prompt itself was not run.
- With `curl`, as Axis does: a password login for the `axis` account returned
  a token (device name "Axis notices"); `whoami` returned `@axis:example.com`;
  an unencrypted room was created with `@alex:example.com` invited; alex
  logged in and joined; an `m.room.message` sent as `axis` was read back as
  alex; the room had no `m.room.encryption` state.
- The federation path on port 8448 did not answer, and the client port
  answered `M_UNRECOGNIZED` for `/_matrix/federation/v1/version`.
- After the `registration_shared_secret` line was removed and Synapse
  restarted, it was healthy and `register_new_matrix_user` refused with the
  message the page gives. The administrator call
  `POST /_synapse/admin/v1/reset_password/...` with alex's token set a new
  password for `axis`, and a login with it succeeded.
- The `pg_dump` command made a dump. The data folder command made an archive
  that held `homeserver.yaml`, the signing key and `media_store`. The dump
  loaded with `pg_restore` into a new `C`/`UTF8` database, and the message was
  in it. It also loaded into an empty database of the PostgreSQL 18.7 image,
  mounted at `/var/lib/postgresql`.

Tuwunel, checked on 2026-12-17 against Tuwunel 2.1.1, on the same machine
with the port on `127.0.0.1:18008`:

- The Compose file started; the container reported `healthy` with the health
  check as written; `/_matrix/client/versions` answered.
- Both accounts were made with the `--execute` command above. The first was
  given administrator rights.
- With `curl`, as Axis does: login as `axis`, `whoami`, an unencrypted room
  with `@alex:example.com` invited, alex joined, a message sent as `axis` and
  read back as alex, and no `m.room.encryption` state.
- With `TUWUNEL_WELL_KNOWN__CLIENT` set, the server answered
  `/.well-known/matrix/client` with the address given.
- `users reset-password axis`, run the same way, printed a new password.
- The backup command, with another image that has `tar` in place of Alpine,
  made an archive of the stopped server's volume and the server started
  again.

Not verified: Axis itself against either server (the `curl` steps are those
Axis makes), the password prompt of `register_new_matrix_user`, Element X or
Element on a phone, push notifications, the reverse proxy with a certificate,
reaching a server from outside, `.well-known` from Synapse, a restore of the
whole Synapse folder into a new server, an upgrade of Synapse, a PostgreSQL
upgrade as a whole (only the load of a dump into 18.7), and federation. The
notes on the proxy header, push and restore are from the projects'
documentation and not run.
