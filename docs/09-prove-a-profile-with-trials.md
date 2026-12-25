# Prove a conversion profile with trials

This page shows you how to convert one film as a trial, read the ten checks
Axis runs on the result, play the file, and prove the profile so that Axis
may replace originals with it. Allow about an hour of your time, plus the
time an encode takes.

A trial never touches your library. The converted file is kept aside in the
disk's work area (`.axis-work/` at the top of the disk) so that you can play
it. Axis replaces an original only after the profile is proven, and only
after the new file has passed every check.

## Before you begin

You need:

- A conversion worker that is connected and can reach the disk that holds
  the film. A worker can run on the same machine as Axis. If you want one
  on a faster machine, read
  [Run conversions on a worker on another machine](11-run-conversions-on-a-worker.md)
  first. A trial queues and waits until a worker takes it.
- **Read-only storage** switched off in **Settings** (**Storage** card). The
  work area is written to disk, so the condition "Storage may be written
  (Read-only storage is off)" must hold, even for a trial.
- At least three films you can play on your household's players, so that
  the proof rests on different files. The setting **Passed trials
  needed to prove a conversion profile version** (**Conversions** card)
  sets the number. Three is the
  default.
- A read of [See what converting would save](08-see-what-converting-would-save.md).

After every start, Axis holds conversion work until you press **Resume
conversion work** on the **Conversions** or **Conversion workers** page.
This keeps a server that stopped under a conversion's load from starting
that load again by itself. Downloads, imports and scans go on.

## Steps

1. Open **Library**, then **Files**, and open a video file. An
   administrator sees a **Convert this file** card.

   ![The Convert this file card with the conversion profile Space saver (locked: trials only) and Trial: the original stays](images/09-file-convert.png)

2. In **Conversion profile**, choose a profile. A profile that is not
   proven says "locked: trials only". In **Trial or replacement**, choose
   **Trial: the original stays**. Select **Review the conversion**.
3. Read the page **Try a conversion**. **What will happen** names the file,
   its size, the conversion profile, the estimated size after, the
   **Playback verdict** (**Safe**, **Risky** or **Unknown**), the
   **Encoder** and the **New name**. The **Conditions for this conversion,
   checked now** table lists each condition with **What must hold**,
   **Now** (**Holds**, **Refuses** or **Not needed**) and **What was
   found**. The conditions include that storage may be written, that the
   disk is online and mounted read-write, that a worker can make this
   conversion and that enough free space stays on the disk.
4. If a condition refuses, the card says "This conversion cannot start now:"
   with the reason. Fix it and try again. Otherwise select **Start the
   trial**.
5. Open **Library**, then **Conversions**. The conversion
   moves through **Waiting for a worker**, **Being converted on a worker**,
   **Being checked** and **Done**. While it is in flight, the **Latest
   conversions** table shows a progress bar beside its state, and the table
   follows it. Open the conversion to see the same bar on the card
   **Request, state and sizes**. The words beside the bar name the stage
   (**Waiting for a worker**, **Encoding**, **Checking**, **Replacing** or
   **Keeping the trial aside**), the percent, the speed as a multiple of
   real time, and an estimate of the time left, for example "Encoding: 50%,
   2.5 times real time, about 2 minutes left". A bar that shows no amount
   means that the worker has not reported how far it is yet. The bar
   follows the conversion without a reload. Load the page again to see
   each check as it is made. The card **The ten
   checks of the converted file** lists ten checks, each **Passed**,
   **Failed**, **Not run** or **To come**:

   | Check | What it asks |
   | --- | --- |
   | 1 | The converted file is the one asked for |
   | 2 | The original is unchanged |
   | 3 | The converted file has the planned streams |
   | 4 | The converted picture has the planned properties |
   | 5 | The converted file decodes whole |
   | 6 | The converted file is as long as the original |
   | 7 | The copied tracks are the original's |
   | 8 | The picture matches the original's |
   | 9 | The saving is worth it |
   | 10 | The conditions still hold |

   The first check that fails rejects the file, removes it and leaves the
   original as it was. The state then says **Rejected by a check**.

   Check 5 decodes the whole converted file. A track that the conversion
   copied unchanged, such as a sound track, may be damaged in the original
   already, before the file reached Axis. Axis converts such a file all the
   same. When the decode fails only in copied tracks, Axis decodes each
   copied track alone, in the converted file and in the original. Check 5
   passes when the track is a sound track, the same track of the original
   fails in the same way, the converted file has its packets bit for bit at
   the same times, and the full decode found nothing else. The check then
   says which
   track, for example "Sound track 2 (E-AC-3) has the same decode errors in
   the original; it was copied unchanged.", and the card **Request, state
   and sizes** shows **Damaged in the original**. The other nine checks are
   made as for any file. Check 5 still rejects the file when the picture,
   or a track that the conversion made anew, does not decode cleanly, when
   the original's track decodes cleanly, when the copied track is not the
   original's, or when a decode of that second look could not be finished
   and compared. See
   [When a track is already damaged in the original](10-convert-a-whole-library.md#when-a-track-is-already-damaged-in-the-original).

   Check 6 compares each stream's length with the original's and counts the
   picture's packets in both files. It also reads every packet of both
   files. Each track that the conversion keeps must start at the same place
   against the picture as in the original, and last as long by its own
   packets. A sound track moved by 100 ms, or cut short at its end, is
   rejected even when the file lasts as long as the original. The check
   says how far apart the tracks are, for example "each stream kept (3)
   starts against the picture and lasts, by its own packets, as in the
   original: at most 21 ms and 18 ms apart". See
   [When a track starts or ends elsewhere](10-convert-a-whole-library.md#when-a-track-starts-or-ends-elsewhere).
   A trial whose checks a worker of an earlier release measured passes
   check 6 by the earlier rule, without each track measured, and does not
   count toward proving the version: its page says why.

   When the output would not have been smaller than the original, the
   worker stops the encode when its output reaches the original's size, and
   check 9 rejects it with
   "Not converted: the result would not have been smaller than the file."
   Axis does not try that file again with this version of the profile. See
   [When a file would not have been smaller](10-convert-a-whole-library.md#when-a-file-would-not-have-been-smaller).

   Axis judges a trial against the plan it gave the worker. If you change a
   setting such as **Software encoders' preset**, or the worker measures its
   encoders again, while the trial waits for its checks, the trial is still
   judged against that plan. If Axis itself changed in the meantime (an
   upgrade), the conversion ends **Failed** with a message that starts with
   "Not judged". That is not a rejection: it does not count against the
   conversion profile, and you can convert the file again.

   ![The card The ten checks of the converted file, each check Passed, with what was found](images/09-conversion.png)

6. When the state is **Done**, play the trial file on your household's
   players. The conversion's page shows where it is kept, and its card
   **Play the original and the trial** plays both from Axis (see
   [Play a trial and its original](#play-a-trial-and-its-original)). By
   default the trial file stays for 14 days (the setting **Keep trial files
   for**), or until you remove it from the page.
7. Repeat steps 1 to 6 on two more films.
8. Open **Conversions**. In **Profile versions being proven**, the profile
   shows **Locked: trials only** and its **Passed trials** against **Trials
   needed**. When the passed trials reach the number needed and no check of
   the converted file rejected one, a **Review and prove this version**
   button appears. Select it.
9. Read the page **Prove a conversion profile version by hand**. Tick "I
   played these N trial files on the household's players and they played
   correctly: ... may replace files, deleting their originals", and select
   **Prove this version**. Axis records your name, the time and the trials
   it rests on.

The version now shows **Proven by hand**. A proven profile still needs a
safe playback verdict for the film's library folder (or an unknown one
that an administrator accepted), and every other condition to hold, before
Axis replaces an original. To replace one file,
open its page, choose **Replace the original** in **Trial or replacement**,
read the conditions,
tick **I understand: the original will be deleted**, and select **Replace
the original**. The old file waits in the disk's recycle folder for the
time **Keep replaced originals for** sets (the default is 0, which removes
it as soon as the new file is in place).

A file that you keep by hand is not replaced unless you say so. When
nothing else holds such a file back, the page **Replace a file with its
conversion** offers **Also convert files Axis keeps** as a box of its own,
not ticked. Tick it to convert the file: it is re-encoded in place after
every check passes, and it stays kept, so Axis still does not replace it
with another release. A file that was brought over from Radarr or Sonarr is
not kept, so it needs no tick. A trial of any file needs no tick, because a
trial replaces nothing. To convert many files kept by hand, see
[Convert files that Axis keeps](10-convert-a-whole-library.md#convert-files-that-axis-keeps).

## Play a trial and its original

You can play a trial's converted file, and the original beside it, without
looking for them on the disk.

1. Open **Library**, then **Conversions**. In **Latest conversions**, a
   trial whose file is kept says **Trial: play it**. Select **play it**.
2. The card **Play the original and the trial** has a player for
   **The original** and one for **The trial's converted file**. Play
   each, and compare them.
3. If a player stays black or shows an error, select **Make a link for a
   media player** under it. The page shows an address. Open it in VLC
   (**Media**, then **Open Network Stream**) or in mpv.

The same **Play** card is on every video or audio file's page under
**Library**, then **Files**, for administrators.

Keep in mind:

- Axis sends the file as it is on the disk. It does not convert or remux it
  to play it, so whether the file plays depends on your browser. Many
  browsers cannot play HEVC or Matroska (`.mkv`), which is what the Space
  saver profile makes. The card says so when the probe's record shows it,
  for example "Most browsers cannot play HEVC in Matroska. Use a link for a
  media player". Axis does not ask which browser you use, so the card says
  what most browsers do.
- A link for a media player works for 4 hours, for that one file, without
  logging in. Anyone who has the address can play the file until then, so
  keep it to your own devices. Restarting Axis ends every link. Making a
  link is recorded in the log with your account name.
- Axis sends at most 8 files at once. A browser's player can use two or
  three of those for one file. When all are in use, a player gets "Too many
  files playing": close a player that you no longer use, or wait a few
  seconds. A player that is paused and takes nothing for two minutes is
  cut off; the browser asks again when you play on.
- Behind a reverse proxy, set the proxy so that it does not cut a long
  answer off. See
  [Playing files through a proxy](../deploy/README.md#playing-files-through-a-proxy).

## What can go wrong

| What you see | What to do |
| --- | --- |
| A player stays black, or plays the picture without sound | Your browser cannot play that kind of file. Select **Make a link for a media player** and open the address in VLC or mpv. |
| "This link has ended" | A link works for 4 hours, and until Axis restarts. Make a new one on the file's or the conversion's page. |
| "Too many files playing" | Axis sends at most 8 files at once. Close a player that you no longer use, or wait a few seconds and try again. |
| "The file is gone" | The file is not on the disk any more. For a trial, it was removed or its time ran out; convert the film again for a new trial. |
| **Refused: a condition did not hold** | Read the conditions on the conversion's page. A common one is the playback verdict not being safe. The link under the refusal opens **Playback verdicts**, which names the devices behind it. If the verdict stays **Unknown**, an administrator can accept it there ([Accept an unknown verdict](08-see-what-converting-would-save.md#accept-an-unknown-verdict)). |
| **Rejected by a check** | Open the conversion and read the failed check and "What was found". Nothing was changed. |
| **Done**, and the conversion shows **Damaged in the original** | A track that the conversion copied was already damaged in the original. The converted file has that track as the original had it, so it is no worse, and every other check passed. Axis does not repair the track. |
| A trial was rejected by check 5 before you updated Axis, for a copied track that is damaged in its original | Earlier versions of Axis rejected such files, and that rejection still counts against the profile. Set the trial aside with that reason, or convert the file again: this version converts it. |
| "Not converted: the result would not have been smaller than the file." | The file is already small for its picture. Nothing was changed, and its job succeeded. Try the profile on another file. |
| "Kept by hand: Axis does not replace this file." | You keep the file by hand. To convert it and leave it kept, tick **Also convert files Axis keeps** on the confirmation. To stop keeping it, select **Stop keeping it by hand** or **Let Axis upgrade it again** on its page. |
| **Failed**, "Not judged: ..." | Axis changed between the encode and the checks, so it could not judge the file against the plan it gave. Nothing was changed, and the profile can still be proven. Convert the file again. |
| **Waiting for a worker** forever | No worker can reach the disk, or conversion work is paused after a restart. Open **Conversion workers**, and select **Resume conversion work**. |
| "Storage is read-only (Settings, Read-only storage): nothing is converted until ..." | Switch **Read-only storage** off. |
| **Review and prove this version** does not appear | Fewer trials passed than needed, or a trial was rejected by a check of the converted file. If that rejection was not the profile's fault (a check that was wrong and has been fixed since, for example), open the trial's page, write why in **Set this trial aside**, and select the button. The trial then counts neither for nor against the profile, its page says who set it aside and why, and a conversion run of trials that paused for it can be resumed. When a later version of Axis finds that a check was too strict, its earlier rejections stop counting by themselves, and their pages say why. When it finds that a check was too lenient, trials that passed before stop counting towards proving, so you may need more trials. |
| A leftover under **Leftover files in work areas** | A worker died and left a file. Axis removes it after the time **Remove work-area leftovers after** sets, and never removes a name that is not its own. |
| A replacement is refused on a network disk | The setting **Replace files on network filesystems** is off by default. Trials are allowed. |

## Verified

- The automated tests convert generated clips.
- On a real server, trial conversions of real movies have passed all ten
  checks. A hardware encoder on a worker on another machine encoded them
  through an sshfs mount.
- Before that, a first trial on real hardware did not finish its checks.
  Check 4 was then changed to compare what the picture means (an untagged
  range is limited range) and the check messages name what differed.
- The stop of an encode whose output would not have been smaller has run in
  the tests only, with a real `axis-worker` and a stand-in for ffmpeg.
- On a real server, files whose copied sound track was damaged before they
  reached Axis were rejected by check 5. Converting such files, with check
  5's second look, has run in the tests only: real encodes of generated
  clips with bytes damaged inside their E-AC-3 packets, on this server and
  on a real `axis-worker`.
- Check 6's measure of each track's start and length has run in the tests
  and on generated clips only: honest conversions by each profile from
  Matroska, MP4, MPEG-TS, AVI and MPEG-PS, encoded with ffmpeg 7.1 and 9,
  and conversions with a sound track moved by 45 ms, 100 ms or 3 s or cut
  short. It has not checked a real movie yet.
- Proving a version, replacing an original and the recycle folder have
  run in the tests only. No original in a real library has been replaced.
- Playing a file or a trial (ranges, HEAD, the links for a media player,
  the cap on files sent at once) has run in the automated tests only, with
  an HTTP client. No browser, VLC or mpv has played a file from Axis yet.
