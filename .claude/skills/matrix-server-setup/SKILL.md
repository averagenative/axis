---
name: matrix-server-setup
description: Guided setup of a small Matrix homeserver of the person's own, so that Axis can send its notices to a Matrix room that they read on their phone. Follows the guide page step by step, checks each step, and stops for the person's word before anything outside the new server's own folder, any open port, any reverse proxy or firewall change, anything reachable from the internet, and before accounts are made. Use when someone wants their own Matrix server for Axis's notices.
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

## Step 1: Choose how the phone will reach it

Section "What you get and what it costs". Ask where the phone will be: on the
home network, through a VPN, or anywhere through the internet. Say plainly what
each means. Federation stays off. Choose "Choose the homeserver" as written.

Ask for the server name and, for the internet case, the host name. They are
made up in the page; the person gives their own.

**Check before you go on:** the person has chosen how the phone reaches it, and
you know the server name.

## Step 2: Write the Compose file

Section "Run the server". Make a new folder for it, apart from Axis's. Ask for
the person's word on the folder. Write `compose.yaml` there with the person's
server name and the version tag the page gives. Publish the port on
`127.0.0.1` until the person says to put it on the network.

Ask before you publish it on the server's network address: say which address
and port.

**Check before you go on:** `compose.yaml` is written; no secret is in it.

## Step 3: Start it

Section "Run the server", steps 2 and 3. Start it, and wait for the status.

**Check before you go on:** the container is `healthy`, and `curl` of
`/_matrix/client/versions` on the published address answers with the list of
versions.

## Step 4: The accounts

Section "Make the accounts". Ask for the person's word first. Give the person
the commands to run in their own terminal and wait: they stop the server, run
the account command, and start it again. They keep the passwords in their
password manager. You do not run the command, and you do not ask for its
output.

**Check before you go on:** the person says both accounts exist, and the server
is healthy again. To check without a password, ask the person to sign in to the
Axis account from Axis's page in Step 7, or ask them to confirm in their app.

## Step 5: Reach it from the phone

Section "Reach it from your phone".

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

Section "Keep it". Tell the person how to back up, upgrade and stop it. Offer
to set up the backup, and ask before you write anything outside the folder.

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
internet, a restore); and where the backup and upgrade steps are.
