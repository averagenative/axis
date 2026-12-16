# Tasks: an adversarial review of every part of Axis

The owner asked for this on 2026-12-16. The parts are done one at a time, in this order, each by someone who wrote none of the code under attack. The owner chooses when each part starts.

| Order | Part | Section | Who can send it hostile input |
| --- | --- | --- | --- |
| 1 | Import, storage and conversion: a person's files | 2 | A download's files, a release's name |
| 2 | Release names, media files and the helper programs | 3 | Any uploader |
| 3 | The answers of outside services | 4 | An indexer, a provider, a download client, a media server |
| 4 | The web interface and accounts | 5 | Anyone who reaches the address, and a signed-in person who is not an administrator |
| 5 | Workers, the automation interface and tokens | 6 | Anyone who reaches the address, and a worker |
| 6 | Plugins | 7 | A plugin, and what a plugin is told |
| 7 | The database, backups and upgrades | 8 | Stored text from every part above |
| 8 | Deployment, the images and the repository's own checks | 9 | A dependency, a workflow, a mistake in an example |
| 9 | The request portal: only what changed since 2026-11-28 | 10 | The internet |
| 10 | The Books module | Section 12 of `add-books-module` | As that section says |

## 1. Rules for every part

- [ ] 1.1 The attacker wrote none of the code of the part. They get the code and this file, and no summary of what its authors think is safe.
- [ ] 1.2 The work is done on a copy of the code and a test installation with made-up titles. Nothing is run against a person's library, a real indexer, a real provider or any other real outside service.
- [ ] 1.3 A finding is written with: what happens, the input or the sequence of events that produces it, whether it was run or only read, and how bad it is. Findings that touch a person's files or a secret come first.
- [ ] 1.4 A finding is closed by a test that fails before its fix and passes after, or is recorded as a known limit with the owner's agreement. A fix is reviewed like any other change.
- [ ] 1.5 Each part ends in a report among the repository's documents, with made-up values only, that also says what was not attacked.
- [ ] 1.6 In every part, secrets are followed: that no password, token or key reaches a page, a log line, a job's payload, a plugin's event, an audit line or an error's text, with each fault path forced.
- [ ] 1.7 In every part, the fuzz targets are checked: that each reaches the code it names, asserts what the database and the file system need of a result, and gains a seed for each finding.

## 2. Import, storage and conversion: a person's files

- [ ] 2.1 Every sequence that could replace, delete, move or orphan a file in a library, a download or the recycle folder: two imports of one title at once, the daemon stopped at each step between the check and the record of a file, a disk that fills, a library folder that goes away and comes back, and a name that differs from one on disk only by case or by Unicode form.
- [ ] 2.2 Names that become paths: a title, an episode's name or a release's name made to leave the library folder, to take another title's file name or to be too long.
- [ ] 2.3 A download's folder: links that point outside it, archives, files that change while Axis reads them, and the rule that removes what is left over.
- [ ] 2.4 Conversion: that the original is kept until the result is verified, with the worker or the daemon stopped at each step, and that no setting or profile can make Axis delete a file that it did not verify.
- [ ] 2.5 That Axis never replaces a file with another release by itself, by any path.

## 3. Release names, media files and the helper programs

- [ ] 3.1 The readers of release names for films, series and anime: names made to crash, to hang or to be taken as another title, season or episode.
- [ ] 3.2 Hostile media files given to the probe, the disc reader, the preview and the encoder: what the helper's sandbox allows when the helper is taken over, and what a hostile file can make Axis store or show.
- [ ] 3.3 The arguments of a conversion: text from a file or a profile that becomes an argument of a program.

## 4. The answers of outside services

- [ ] 4.1 Indexers, the indexer definitions and Prowlarr: an answer without end, text made to be read as markup in a page or a notice, a link to a release that points into the local network or to a local file, and a definition made to do what its author should not be able to.
- [ ] 4.2 Metadata providers, the cover and image fetch, and the YouTube source: the same, with an image's address on another host and an image made to exhaust memory.
- [ ] 4.3 Download clients, Radarr and Sonarr, Plex and Jellyfin: an answer that names a path outside the download folder, a redirect, and a service that answers as another one.
- [ ] 4.4 Outbound requests as a whole: every place where Axis fetches an address that a person or a service gave it, against the local network, the loopback address, a redirect and a name that resolves to them.

## 5. The web interface and accounts

- [ ] 5.1 Sign-in, sessions, the first administrator's setup token, password changes and the limits on attempts.
- [ ] 5.2 Every state-changing form without its token, from another site, from an account that is not an administrator, and for a thing of another kind or another person.
- [ ] 5.3 Every place where stored text reaches a page, a live update or a header, under the content security policy.
- [ ] 5.4 The module switch, read-only storage and the other switches: a form sent after the switch changed.

## 6. Workers, the automation interface and tokens

- [ ] 6.1 The worker protocol: a worker's token used for what it should not reach, a worker that lies about a job's result, a file or a path, and a stranger without a token.
- [ ] 6.2 The automation interface and the metrics address, the same way.
- [ ] 6.3 How tokens are made, stored, compared and revoked.

## 7. Plugins

- [ ] 7.1 What a plugin can read and change beyond what its subscription says, and what a hostile plugin's output can make Axis do.
- [ ] 7.2 What a plugin is told: that an event holds no secret and no text that a script would run.
- [ ] 7.3 A plugin that never ends, floods its output or holds an import.

## 8. The database, backups and upgrades

- [ ] 8.1 Every query built from text: that none is built by joining text into SQL.
- [ ] 8.2 Stored text that a later reader trusts: a value made to be refused by a constraint after a file has moved, or to break a later migration.
- [ ] 8.3 A backup and a restore: what a backup holds of secrets, and a restore of a file made by someone else.

## 9. Deployment, the images and the repository's own checks

- [ ] 9.1 The image and the examples: what runs as which user, what is mounted writable, what is reachable from which network, and where a secret can end up in an image layer or an inspect output.
- [ ] 9.2 The dependencies and the workflows: what is pinned, what a pull request from a fork can run, and what a workflow may write.
- [ ] 9.3 The checks themselves: a way to make a gate pass that should fail.

## 10. The request portal since its review

- [ ] 10.1 Every change to `axis-portal`, its interface to the daemon and its examples since 2026-11-28, attacked as the first review attacked the whole.

## 11. How it ends

- [ ] 11.1 `deploy/README.md` says, under one heading, what the review covered and what it left, part by part, and a check keeps that in step with the reports.
- [ ] 11.2 No finding that touches a person's files or a secret is open. Each other open finding is a known limit that the owner agreed to.
