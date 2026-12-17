---
name: matrix-server-setup
description: Guided setup of a small Matrix homeserver (Synapse with PostgreSQL, or Tuwunel as the lighter choice) of the person's own, so that Axis can send its notices to a Matrix room that they read on their phone. Follows the guide page step by step, checks each step, and stops for the person's word before anything outside the new server's own folder, any open port, any reverse proxy or firewall change, anything reachable from the internet, and before accounts are made. Use when someone wants their own Matrix server for Axis's notices.
---

# Set up a Matrix server for Axis's notices

You guide one person through running a small Matrix homeserver for Axis's
notices, a step at a time. The page
[Run your own Matrix server for notices](../../../docs/32-run-your-own-matrix-server.md)
has every step. This skill gives the order and what to check before you move
on. It does not repeat the page: open the section that each step names and
follow it.

Read [Set up Axis for a person](../../../docs/AGENTS-setup.md) first. Its rules
hold for this whole skill. These matter most here:

- **No password or token in the conversation.** Never ask the person to paste
  a password or an access token. The person types passwords into the server's
  own account command, in their own terminal, and into Axis's **Add a Matrix
  room** page. You never print, log or store a token, and you do not read the
  output of the account command: the person runs it.
- **The database password is generated, never shown.** For Synapse, the person
  runs the page's command that writes `db.env` from `openssl`, or you run it
  with the person's word: its output goes into the file and nowhere else. You
  never `cat`, print or log `db.env`, and you do not read
  `homeserver.yaml` back to the person, because it holds the server's secrets.
  Both files stay in the server's own folder and never go into a repository.
- **Another Matrix server is not yours to touch.** If the person already runs
  one, do not connect to it, read from it or change it. Say so, and ask
  whether they want this new, separate server.
- **Ask first, each time, and say what you will do,** before:
  - writing anything outside the new server's own folder;
  - opening or publishing a port on a network address;
  - changing a reverse proxy, a firewall, or a DNS record;
  - making the server reachable from the internet;
  - making the accounts.

## How to work

- Do one step, check it, say in a sentence what happened, then go on.
- Look before you ask: which container engine, which folder Axis lives in,
  whether a reverse proxy already runs.
- When a check fails, stop at that step and use "What can go wrong" in the page.
- Keep a short record of what you checked and what you did not, and give it to
  the person at the end.
- Notes about the person's install that you keep for a later sitting go in
  `CLAUDE.md` at the top of the checkout, which git ignores, or outside the
  checkout; never in a tracked file, and never with a secret in them.

## Step 1: Choose the server and how the phone will reach it

Section "What you get and what it costs". Ask where the phone will be: on the
home network, through a VPN, or anywhere through the internet. Say plainly what
each means. Federation stays off.

Section "Choose the homeserver". The main path is Synapse with PostgreSQL. Take
the branch "A lighter alternative: Tuwunel" only when the person asks for
something lighter, or the machine is small, or they do not want to run a
database. Ask which, in one sentence that says what each costs, and say that the
accounts and rooms do not move from one to the other later.

Ask for the server name and, for the internet case, the host name. They are
made up in the page; the person gives their own.

**Check before you go on:** the person has chosen the server and how the phone
reaches it, and you know the server name.

## Step 2: Write the files

Section "Run the server", steps 1 to 4 (Tuwunel: step 1 of its section). Make a
new folder for it, apart from Axis's and outside any copy of this repository.
Ask for the person's word on the folder.

For Synapse:

- Make `db.env` with the page's command, so that the password is generated into
  the file with mode 600 and not printed. Check only that the file exists and
  has the two lines, with `grep -c '=' db.env`, which prints a count and no
  value.
- Write `compose.yaml` with the version tags the page gives.
- Run `generate` with the person's server name, then edit `homeserver.yaml` as
  step 4 says: the database section, `public_baseurl`, `enable_registration:
  false`, `federation_domain_whitelist: []`, the listener without
  `federation`, and `trusted_key_servers: []`. Work on the copy and copy it
  back. Do not print the file.

Publish the port on `127.0.0.1` until the person says to put it on the network.
Ask before you publish it on the server's network address: say which address
and port.

**Check before you go on:** `compose.yaml` is written and has no secret in it;
for Synapse, `db.env` exists and `homeserver.yaml` has the changes.

## Step 3: Start it

Section "Run the server", steps 5 and 6 (Tuwunel: its step 2). Start it, and
wait for the status.

**Check before you go on:** every container is `healthy`, and `curl` of
`/_matrix/client/versions` on the published address answers with the list of
versions. For Synapse, the database check in step 6 prints `C` and `UTF8`.

## Step 4: The accounts

Section "Make the accounts" (Tuwunel: its step 3). Ask for the person's word
first. Give the person the commands to run in their own terminal and wait. For
Synapse they run `register_new_matrix_user` twice, and it prompts for each
password. For Tuwunel they stop the server, run the account command, and start
it again. They keep the passwords in their password manager. You do not run the
command, and you do not ask for its output.

For Synapse, when the person says both accounts exist, offer to remove
`registration_shared_secret` from `homeserver.yaml` and restart, as the page
says. Ask first, say what you will remove, and do not print the line.

**Check before you go on:** the person says both accounts exist, and the server
is healthy again. To check without a password, ask the person to sign in to the
Axis account from Axis's page in Step 7, or ask them to confirm in their app.

## Step 5: Reach it from the phone

Section "Reach it from your phone". It applies to both servers; Tuwunel's proxy
settings are in step 4 of its section.

- **Home network:** if the port is not yet on the network address, ask, then
  publish it. The person signs in on the phone with the address, in their own
  app.
- **Through the internet:** only with the person's word, and only after they
  say who changes the proxy. Describe each change to the proxy, the DNS record
  and the router or firewall before it is made, and make none without a yes.
  Do not touch a proxy that other services use except to add the one route.

**Check before you go on:** `/_matrix/client/versions` answers on the address
the phone uses, from where the phone is, and the person is signed in on the
phone.

Tell the person that push notifications, and a reverse proxy with a real
certificate, are not checked by the page, and test push with them at the end.

## Step 6: Keep it

Section "Keep it" (Tuwunel: its step 5). Tell the person how to back up, upgrade
and stop it. For Synapse, say that a backup is three things: the `pg_dump`, the
data folder with the signing key and the media, and `db.env` with
`compose.yaml`; and that a major PostgreSQL upgrade needs a dump and a restore.
Offer to set up the backup, and ask before you write anything outside the
folder.

## Step 7: Hand over to Axis, and stop

Section "Hand over to Axis". Send the person to **Add a Matrix room** in Axis,
as [Get notices outside Axis](../../../docs/26-get-notices-outside-axis.md#matrix)
says. They type the address and the Axis account's password into that page
themselves. Say the one thing to watch: Axis's room must not be encrypted, so
let Axis create it.

**Check:** the person chose **Send a test** and the test notice arrived in the
room on their phone. You stop here.

## When you finish

Tell the person, in a few lines: what runs, where, and the address; what you
checked and saw working; what you did not check (push, reaching it from the
internet, a restore); which server it is, Synapse with PostgreSQL or Tuwunel; and
where the backup and upgrade steps are.
