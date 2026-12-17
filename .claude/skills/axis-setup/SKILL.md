---
name: axis-setup
description: Guided first-time setup of Axis on a person's server. Asks what the person has, picks the matching install example, starts Axis read-only, checks each step before the next, and stops for the person's word before anything that writes to their files or changes another service. Use when someone asks to install Axis, set up Axis, get Axis running, or continue a setup that was started earlier.
---

# Set up Axis for the first time

You guide one person through a first installation of Axis, a step at a time.
The guide in `docs/` has every step. This skill gives the order, the questions
to ask, and what to check before you move on. It does not repeat the guide:
open the page that each step names and follow it.

Read [Set up Axis for a person](../../../docs/AGENTS-setup.md) before you do
anything else. Its rules hold for this whole skill. The ones that people get
wrong most often:

- A secret never appears in the conversation, in a command line or in a compose
  file. Write it to a file that only its user can read.
- The person chooses every password. Give them the command or the page; do not
  choose or type one for them.
- Ask before anything that lets Axis write to the media, deletes or moves a
  file, changes another service, or makes something reachable from the
  internet. Ask each time, and say what you will do.

## How to work

- Do one step, check it, tell the person in a sentence or two what happened,
  then go on. Do not print a plan of all the steps first.
- Ask only what you cannot find out. Look at the server before you ask about
  it: which container engine is installed, which disks are mounted, which
  services already run.
- When a check fails, stop at that step. Read the sentence that Axis shows,
  then follow "When something goes wrong" in the page above.
- Keep a short record as you go of what you checked and what you did not. Give
  it to the person at the end.
- Notes about the person's install that you keep for a later sitting go in
  `CLAUDE.md` at the top of the checkout, which git ignores, or outside the
  checkout; never in a tracked file, and never with a secret in them.
- A setup can take more than one sitting. When you come back to a server where
  Axis already runs, find the first step below whose check does not pass and
  continue from there.

## Step 1: Find out what the person has

Find out, by looking first and asking second:

1. **Where Axis runs.** This machine or another one, and how you reach it.
2. **The container engine.** Docker, Podman, Podman with systemd, or
   Kubernetes. If there is none, the person chooses one to install.
3. **Where the media is.** The folders for movies and for TV, and the disk
   each is on. Ask about books only if the person wants the Books module.
4. **What already manages the library.** Radarr, Sonarr, Plex, Jellyfin, a
   download client, an indexer manager. Note each one. Change none of them.
5. **How the person opens Axis.** A port on the local network, or a host name
   behind a reverse proxy that they already run.
6. **Keys they already have.** A TMDb key and a TheTVDB key, indexer keys, a
   news server sign-in. See "A file of shared keys" below when someone gave
   them a file.

Then choose the install example from the table in "Choose how to run it" in
the page above, tell the person which one and why, and go on.

## Step 2: Install and look, read-only

Follow [Install and look read-only](../../../docs/01-install-and-look-read-only.md)
with the README of the example you chose.

- Use the released image tag that the quick start in the README names.
- Mount every media folder read-only.
- The person opens the setup page with the one-time setup token and chooses
  the administrator's password. Tell them where the token is in the log and
  let them read it there. Do not copy the token into the conversation.

**Check before you go on:** the container reports healthy, the login page
answers, the log has a line that begins `schema check: the database has every
object the migrations make`, and you have explained every line marked `ERROR`
or `WARNING` to the person.

## Step 3: Give Axis the metadata keys

Axis looks up movies with TMDb and series with TheTVDB. Without the keys it
cannot recognize or add anything.

- When the person has the keys, give them to the container as secret files, as
  "Provider keys" in [the deployment guide](../../../deploy/README.md) says, or
  the person enters them in Axis under **Settings**, **Movie and TV details**.
- When the person has no keys, Axis's own setup pages say where each one is
  got, with a link, and which of TMDb's two values to copy. Send the person
  there. Both keys are free for personal use.

**Check before you go on:** **Check a key with a lookup** on the **Movie and
TV details** page finds a title with each key.

## Step 4: Add the disks and library folders

Follow [Add disks and library folders](../../../docs/02-add-disks-and-library-folders.md).
Wait for the first complete scan. On a large library that takes a while: say
so, and check again later instead of going on without it.

**Check before you go on:** each disk and each library folder is listed, and
the scan is complete with the count of files that the person expects.

## Step 5: Let Axis recognize what is on disk

Follow [Recognize movies and series on disk](../../../docs/06-identify-movies-and-series-on-disk.md).
When Axis raises a doubt about a title, the person confirms it. Do not confirm
one for them.

**Check before you go on:** the person has looked at the library in Axis and
says it is theirs.

## Step 6: Connect indexers and download clients

Follow [Connect indexers and download clients](../../../docs/03-connect-indexers-and-download-clients.md).
The person types each key or password into the page themselves. Each indexer
and each client has a test: run it and read the sentence it gives.

**Check before you go on:** every indexer and client that the person wants
reports that it works.

## Step 7: Let Axis write, when the person says so

Until now Axis could not change a byte of the library. Tell the person what
changes when it can: Axis files finished downloads into the library folders.
By default it never replaces a file that is already there.

When the person says yes:

1. Mount the disks read-write and start the container again.
2. Switch off read-only storage in Axis.
3. Try one movie from start to end with
   [Find and download a movie](../../../docs/04-find-and-download-a-movie.md)
   before anything larger.

**Check before you go on:** the one movie was found, downloaded and filed, and
the person can see its file in the library folder.

## Step 8: Offer what is optional

Read the person the list of optional parts from the table under "The order to
work in" in the page above, and ask which they want. Set up only those. Two
have a catch to say out loud first:

- **Other people asking for titles.** Set the default library folder and
  quality profile for each kind before the first other account is made.
- **Moving from Radarr and Sonarr.** Both keep running until the person asks
  you to stop them.

Always offer the database backup, and say why: it is the one thing that an
upgrade needs first.

## A file of shared keys

Someone who already runs Axis can give the person a private file of keys and
sign-ins, with lines such as `AXIS_TMDB_KEY=...`. Treat every value in it as a
secret.

- Read only the names of the lines, never the values. For example:
  `cut -d= -f1 the-file`.
- Move a value to where it belongs without printing it. For example, for a
  secret file of the Compose example:
  `grep '^AXIS_TMDB_KEY=' the-file | cut -d= -f2- > secrets/axis_tmdb_key`,
  then make the file readable by its user only.
- A value that belongs in a page of Axis or of another program, such as an
  indexer key or a news server sign-in, the person copies from the file into
  the page themselves.
- A shared account has shared limits. Say so when you use one: an indexer's
  daily searches and downloads, a news server's connections, a VPN's devices.
  For a news server, set fewer connections than the account allows, so that
  the two households do not shut each other out.
- Leave the file where it is, readable by its user only. Do not copy it into
  the installation's folder, a repository or the conversation.

## When you finish

Tell the person, in a few lines:

- what runs, where, and the address to open;
- what you checked and saw working;
- what you did not check, and which steps you followed that the guide's
  **Verified** note marks as not run on a real server;
- what is still read-only or switched off, and how to change it;
- where the database backup page is.
