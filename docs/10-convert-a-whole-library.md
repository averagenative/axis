# Convert a whole library with a conversion run

This page shows you how to plan a conversion run, read its list and what it
means for each disk, set limits, start it, and watch it work through your
library. Allow about 30 minutes to set up. The run itself takes as long as
the files take.

A conversion run works through a list of files for you. By default, the
files that would save the most come first; you can choose to start with the
fullest disk instead. A series is kept together so that it finishes as a
whole. Axis converts one file at a time by default, and each file is an
ordinary conversion with its ten checks. A run you keep standing goes on
after its list is done, and converts the files that arrive later, once each
has settled. A run converts movies and series only: no book, and no music,
which Axis doesn't download yet.

## Before you begin

You need:

- A conversion worker that can reach your disks. By default, Axis runs one
  on the server itself, on the server's disks, at the lowest priority
  ([This server converts too](11-run-conversions-on-a-worker.md#this-server-converts-too)).
  For a faster machine, attach a worker
  ([Run conversions on a worker on another machine](11-run-conversions-on-a-worker.md)).
- A conversion profile you have proven by trials, if you want the run to
  replace originals
  ([Prove a conversion profile with trials](09-prove-a-profile-with-trials.md)).
  With a locked profile, a run makes trials until enough have passed. Then
  it pauses, so you can play the trial files, prove the profile, and switch
  the run to replacing originals with the same list.
- **Read-only storage** switched off.
- A backup. A replacement deletes the original once the new file has
  passed every check, or after the time **Keep replaced originals for**
  sets.

## Steps

1. Open **Library**, then **Conversion runs**, and select **Plan
   a conversion run**. To save space on one disk, you can start from that
   disk's page instead: see
   [Start from a disk that is filling up](#start-from-a-disk-that-is-filling-up).
2. In **Files and conversion profile for the run**, choose **Which files**:

   - **Every movie library folder**
   - **Every TV library folder**
   - **The library folders ticked below**
   - **One series (choose it below)**, with the series from **Series on
     disk**

3. In **Conversion profile**, choose the profile in **Convert with**.
4. In **Files Axis keeps**, decide whether to tick **Also convert files
   Axis keeps**. It is off by default. Axis keeps a file when you keep it by
   hand. A file brought over from Radarr or Sonarr is not kept, and a run
   lists it like any other file. Without the tick, the run leaves every file
   kept by hand out. With the tick, a kept file is re-encoded in place after every check passes. It
   stays kept, so Axis still does not replace it with another release. You
   can also decide later: see
   [Convert files that Axis keeps](#convert-files-that-axis-keeps).
5. In **Order of the list**, choose the order the run converts in:

   - **The largest estimated saving first**: the default.
   - **The fullest disk first**: the files on the disk with the least free
     space first, then the next fullest disk. A disk too full to hold one
     converted file beside its original cannot be started on, and its files
     wait. See
     [Free space on the fullest disk first](#free-space-on-the-fullest-disk-first).
   - **The largest first**: the largest movies and series first, by their
     size now.

   The order is fixed when the list is made.
6. In **Files that arrive later**, decide whether to tick **Keep this run
   standing: convert the files that arrive later too**. It is off by
   default. See
   [Keep a run standing for new files](#keep-a-run-standing-for-new-files).
7. Select **Make the list**. Axis shows "The run is made: its list is being
   made now (this page follows it). Nothing is converted until you start
   it." The state is **Making the list**, then **Ready to start**.
8. Read **Movies and series in this run**. Each row is a movie or a series,
   with **Rank**, **Files**, **Size now**, **After (estimated)**, **Saving
   (estimate)** and **Progress**.
   The list is in the order you chose. **After (estimated)** says where each
   estimate comes from: **from the model**, or **corrected from results**
   ([Where the estimates come from](#where-the-estimates-come-from)). Open a
   row to see its files. Select **Take out of the run** on anything you do
   not want converted.

   ![The card Movies and series in this run: twelve movies and series ranked by estimated saving, each series one row with its episodes](images/10-run-list.png)

9. Read **Space on each disk**. Each row is a disk with its **Size**,
   **Used** and **Free now**, the **Files to convert** on it, their
   **Saving (estimate)**, **Free when done (estimate)**, and **Room to
   convert**. See
   [Read the space on each disk](#read-the-space-on-each-disk).

   ![The Space on each disk table of a run that is ready to start: Disk one has room for the next file, and Disk two is too full to convert on](images/10-run-space.png)

10. Read **Files left out, and why**. Every file Axis looked at and would not
   convert is here with its reason, for example **Converted with this
   version already**, **Remembered as not worth it**, **Would not have
   been smaller with this version**, **Another
   conversion of it is in flight** or **Kept by hand: Axis does not replace this
   file**. The counts add up, so nothing disappears without a reason.
11. In **Start, pause, cancel or limit this run**, under **Limits**, set
    what you want, and select **Save the limits**:

    | Limit | What it does |
    | --- | --- |
    | **Files at once** | 1 to 8, and never more than the connected workers can take. |
    | **Stop after this many files** | A cap on files. A series is kept whole, so the list ends after the series where the cap is reached. |
    | **Only until this many GiB are saved (estimated)** | A cap on the estimated saving. |
    | **A time budget, in hours** | The run asks for nothing after this long. What is in flight finishes. |
    | **Only from (HH:MM)** and **Until (HH:MM)** | A daily window, in the server's local time, such as 22:00 to 06:00. |

    To remove a cap or the time budget later, empty its field and select
    **Save the limits**. To remove the daily window, select **Remove the
    hours**, which shows when hours are set and leaves the other limits as
    they are.

12. Choose how to start:

    - **Start with trials**: each file is converted and checked, and the
      converted file is kept aside to be played. The library is not touched.
    - **Start replacing originals**: tick the confirmation ("I understand:
      the originals will be deleted") and select it. This button is offered
      only when the profile's current version is proven.

13. Watch the run page. The card **Progress of this run** follows the run
    while it works. It shows **State**, **Files**, **Movies and series
    finished**, **Saved so far** and **Files being converted or checked
    now**, with progress bars:

    - A bar of the files that are settled (done, skipped or failed), out of
      the files within the run's caps, or out of the whole list when the
      run has no cap.
    - A bar of the space saved so far, against the saving Axis estimated
      for those files.
    - A bar for each file in flight. The words beside it name the stage
      (**Waiting for a worker**, **Encoding**, **Checking**, **Replacing**
      or **Keeping the trial aside**), the percent, the speed as a
      multiple of real time, and an estimate of the time left.

    Each bar has its words beside it, so the page reads the same without
    the bars. A bar that shows no amount means that the work goes on and
    the worker has not reported how far it is.

    Each file has a state:
    **Waiting**, **Waiting (its trial passed)**, a conversion state such as
    **Being converted on a worker**, **Trial done**, **Replaced**,
    **Skipped**, **Failed** or **Taken out**. The card **Estimates and real
    sizes** compares what the converted files came to with what Axis
    estimated. After the run starts, **Space on each disk** also shows
    **Saved so far** on each disk and what is **Still to come (estimate)**.
14. To control the run, use **Pause the run** (what is in flight finishes),
    **Resume the run** and **Cancel the run**. To switch a trial run to
    replacing, after you proved the version, select **Replace originals
    from now on**. The files converted as trials are converted again as
    replacements. The run keeps its choice about kept files when you switch
    it. The form says how many originals the run replaces from now on, and
    how many of them are files that Axis keeps, including kept files you
    added as trials. If someone adds kept files after you load the page,
    Axis refuses your tick and changes nothing, so reload the page and
    confirm again.

## Find a run again, and what it converts

While a run is not finished, the dashboard shows administrators the card
**Conversion runs**. The card shows up to three runs: the running one first,
then paused runs, runs that wait, and runs that you set up but did not
start. When there are more, **and N more** opens the list of every run. For
each run, the card shows the following:

- The run's state. For a paused or waiting run, the card says why and, when
  Axis knows it, since when.
- What the run is set to do: the files it looks at, the conversion profile and
  its version, and whether the run replaces originals or makes trials. Before
  you start a run, the card says that you choose this at the start.
- The limits that you set, such as its hours or a cap.
- How many files are settled, done, waiting, skipped and failed.
- The space saved so far, with the size before and after, and the estimated
  saving.
- The file that is being converted now, with its percent. With several files,
  the card shows how many.

To see everything that a run is set to do, select **Open run**, and then read
the card **What this run converts, and how** on the run page. To pause,
resume, cancel or start a run, use the run page: the dashboard has no buttons
for that.

The run page is also under **Library**, then **Conversion runs**. The
**Conversions** page links to each run that is not finished.

The figures are as of the time at the foot of the card. Axis reads them again
at least once a minute. When every run is finished, the dashboard has no such
card.

## Start from a disk that is filling up

To convert only the files of one disk:

1. Open **Disks and library folders**, and open the disk.
2. In **Save space on this disk**, read the runs that already look at the
   disk, if any, and what the latest **Space savings** figures say
   converting would save there.
3. Select **Plan a conversion run for this disk**. The plan opens with the
   disk's movie, TV and other library folders ticked, **The library folders
   ticked below** chosen, and a notice that says so.
4. Continue from step 3 of [Steps](#steps).

The run is an ordinary run of those library folders. It does not follow the
disk: a library folder that you add to the disk later is not in it. The card
offers no plan for a disk that is not online or is mounted read-only. See
[Add disks and library folders](02-add-disks-and-library-folders.md#act-on-a-disk-that-is-filling-up)
for the other cards on a disk's page.

## Free space on the fullest disk first

If one disk is nearly full, you can have the run convert the files on that
disk before any other:

1. Plan the run as in [Steps](#steps). In **Order of the list**, select
   **The fullest disk first**.
2. Select **Make the list**. Axis ranks the disks by the space each had
   available to a conversion at its last check, the least first. On each disk, the files that would
   save the most come first. A series counts as on the disk that holds most
   of it, and it is still converted whole. A disk whose free space Axis does
   not know comes last.
3. In **Space on each disk**, check that the full disk has the files and the
   saving you expect, and read its **Free when done (estimate)** and its
   **Room to convert**.

A disk can be too full for this order to help. Before each conversion, Axis
checks that the disk would keep enough free space: the converted file's
largest estimated size plus the space set in **Free space to keep when
converting**, which is 10 GiB or 5% of the disk, whichever is more, unless
you changed it. A disk that cannot hold one converted file beside its
original, with that space kept, cannot be started on. Its files stay first
in the list and wait, and the run converts the other disks' files meanwhile.
**Room to convert** then says "Too full to convert on", with the disk's
space available and the space the next file needs. This is the same under
every order. Axis does not lower the check, because it protects the disk.
To start on that disk, free some space by hand, or lower **Free space to
keep when converting** if you accept less.

The order is fixed when the list is made. It does not change when the run
frees space on the first disk, or when Axis restarts. To try another order
on a run that has not started, choose it under **Another order** in
**Movies and series in this run** and select **Plan the run again in this
order**. Axis makes a second run of the same files and profile in that
order. The first run stays as it is, so cancel the one you do not want. A
run that has started keeps its order.

## Read the space on each disk

The card **Space on each disk** has a row for each disk that holds files of
the run's list:

| Column | What it shows |
| --- | --- |
| **Size**, **Used** and **Free now** | The disk as its last check found it. **Free now** is the space a conversion may use, which can be less than the free space the Storage page shows: the file system keeps some back for itself. |
| **Saved so far** | What the run's replacements on that disk saved. Shown after the run starts. |
| **Originals in the recycle folder** | The originals that wait to be removed, and when the last of them goes. Shown while some wait. |
| **Files to convert** | The files the run can still convert on that disk, within its caps. |
| **Saving (estimate)** or **Still to come (estimate)** | The estimated saving of those files. |
| **Free when done (estimate)** | **Free now**, plus the originals in the recycle folder, plus the saving still to come. |
| **Room to convert** | Whether the disk can take the run's next file, or "Too full to convert on", with the space it has and the space that file needs. Shown while the run can still ask for files. |

The saving still to come counts a file already converted as a trial at its
real saving. For the other files, it is an estimate, less the share
expected to save nothing. While Axis makes the list again, for example to
add files Axis keeps, the card says that the list is being made and shows
no figures for what is to come.

If a disk is offline or Axis does not recognize it, its row says "Not known
while it is away" instead of figures. If Axis has not read a disk's space
yet, its row says "Not known yet". Axis does not guess free space.

When the space of a replaced original comes back depends on the setting
**Keep replaced originals for**:

- If it is 0, Axis deletes each original as soon as its converted file is in
  place and checked. The space comes back as each file is done.
- If it is a time, each original stays in the recycle folder at the top of
  its disk for that long. The conversions' tidy-up then removes it within 15
  minutes, while the disk is online. Until then the disk holds both files,
  so its free space first goes down by the size of the new file.
  **Free when done (estimate)** counts every original as removed.

A run of trials replaces nothing, so it frees no space until you switch it
to replacing originals. The figures show what it would free then. Each
trial file takes space in its disk's work area for the time **Keep trial
files for** sets. A file that is being converted also holds its output in
the work area until it is in place.

## Where the estimates come from

Each estimate starts from the estimator's model. For each file of the list,
Axis also records its kind: the encoder the estimate assumes (software,
NVENC or VA-API, from **Encoder the video estimates assume** in Settings),
its video codec, its picture size (standard definition, 720p, 1080p or
2160p), and whether its bitrate is low, typical or high for that size.
Results of one encoder never correct the estimates made for another,
because their figures differ.

When runs with the same profile version have converted at least five files
of a kind, a list made after that corrects the estimates for that kind from
how large those converted files really are. A file that would not have been
smaller counts too, at its own size
([When a file would not have been smaller](#when-a-file-would-not-have-been-smaller)). Each file's **After
(estimated)** says "corrected from N results", with the model's figure, or
"from the model". The order of the list follows the corrected figures. If a
corrected estimate shows that a file would save less than the profile's
minimum saving, Axis leaves the file out of the list as "Would not shrink
enough", as it does when the model says so. The correction is measured against the model's figures before the model learned
from any conversion, so the model's own learning is not counted twice.

The list keeps the estimates it was made with. **Space on each disk**
corrects what is still to come each time you open the run page, with every
result there is then, including the run's own.

Some files save nothing: a check rejects the converted file, the conversion
fails, the converted file is not smaller by the profile's minimum saving, or
it would not have been smaller than the file at all.
Axis counts each file once, by its latest outcome: a file that failed in
one run and was converted in a later one counts as converted. A trial's
result still counts after you switch the run to replacing. When at least
five files of the profile version have finished in runs,
**Space on each disk** takes the same share of the files still to come as
saving nothing, and says what share it took.

## When a file would not have been smaller

Some files do not shrink. A file that is already small for its picture, such
as a standard-definition H.264 web download at a low bitrate, can come out
as large as it went in. Axis does not count such a file as a failure.

The worker stops the encode when its output reaches the size of the file.
The conversion then says "Not converted: the result would not have been
smaller than the file." and how much of the file the encode had read. The worker removes what it wrote,
and the file stays as it was. Check 9, **The saving is worth it**, rejects
the conversion, and its job succeeds: the **Jobs** page shows no failed job
to retry, and Axis sends no notice.

Axis remembers the file for that version of the profile:

- The run skips the file with the reason **Would not have been smaller**.
  The file counts neither as a failure nor as a refusal, so it does not
  pause the run.
- A later run with the same version, and a standing run's next look, leave
  the file out as **Would not have been smaller with this version**.
- Converting the file from its page with the same version is refused, and
  the page says why.
- A new version of the profile tries the file again.

### Files like it are skipped

When files of one season of a series do not shrink, the rest of that season
usually does not either. A run skips a waiting file, without converting it,
when all of these are true:

- At least two other files of the same series and season, or of the same
  TV folder and season, would not have been smaller with the run's version,
  in this run or in an earlier one.
- Those files have the same kind of picture as the waiting file: the same
  encoder, video codec, picture size and bitrate class
  ([Where the estimates come from](#where-the-estimates-come-from)).
- The waiting file's bitrate is at most 5% higher than theirs. A file with a
  higher bitrate has more to give, so the run still converts it.

One file that does not shrink is never enough, and Axis never skips a movie
this way. Each file skipped this way says how many files it is like and
names the last of them. Axis does not remember it, so you can still convert
it anyway (see the next section). A later run with the same version skips it
again, and a new version of the profile tries it.

### See what a run skipped

On the run page, the card **Files skipped as the run went, and why** counts
the files that the run skipped by reason, with their size and what the
reason means. Select a reason to open the page of its files. Each file shows:

- Its name, which opens the file's page, and its size.
- **What was found**: why it was skipped, and a link to its conversion, whose
  page shows its checks and how much of the file the encode read. A file
  skipped because it is like files that would not have been smaller instead
  lists the conversions of those files.
- **Convert it anyway**, for a file that Axis does not remember. The button
  opens the page of a single conversion of the file, with the run's profile
  version and the run's outcome (a trial, or replacing the original). That
  page says what happens before anything starts.
- For a file that Axis remembers for this version, such as one that would
  not have been smaller, "Remembered for this version: a new version of the
  profile tries it again." There is no button, because a conversion of it
  with this version is refused.

### They correct the estimates

A file that would not have been smaller is a result of its kind, at its own
size. A list made later corrects the estimates for that kind from such files
as it does from converted ones, once there are five results of the kind. If
the corrected estimate of a file saves less than the profile's minimum
saving, the list leaves the file out as "Would not shrink enough".

## When a track is already damaged in the original

Some files have a track that was damaged before they reached Axis: bytes
inside a few of its packets are wrong, so its decoder cannot read them. A
player may skip a moment of sound there. A conversion copies such a track
unchanged, so check 5, **The converted file decodes whole**, finds the same
decode errors in the converted file.

Axis neither skips such a file nor counts it as a failure. It converts the
file, and check 5 looks again:

1. It decodes the converted file without its copied tracks. The picture and
   every track that the conversion made anew must decode cleanly.
2. It decodes each copied track alone in the converted file, to its end,
   and lists its packets: their sizes, checksums, timestamps and durations.
3. For each copied track that fails, it decodes and lists the same track of
   the original in the same way. That track must fail in the same way, with
   the same packets in the same order, at the same times, and the converted
   file must have its packets bit for bit (the same SHA-256 of their data in
   both files). A copy onto another container's clock, such as from an MP4
   into a Matroska file, may move a time by up to one tick of the coarser
   clock (a millisecond for Matroska), and no more. The last packet may
   differ in one way: a Matroska file can end on a sound packet that is
   shorter than the others, such as 13 ms where the others are 34 ms, and a
   copy writes it at the usual length. That is taken for the original's
   packet.
4. It decodes that track of the converted file alone up to its first error,
   as the full decode does. The full decode must have said the same, and
   nothing more, so that every fault it found is the original's.

When all of that holds, check 5 passes and says which track, for example
"Sound track 2 (E-AC-3) has the same decode errors in the original; it was
copied unchanged." The other nine checks are made as for any file, and a
replacement takes the original's place as any other does. The same holds
for a copied track whose timestamps go back, when the original's track has
that fault at least as often.

Check 5 still rejects the file when any of these is true:

- The picture, or a track that the conversion made anew, does not decode
  cleanly.
- The original's track decodes cleanly. The conversion damaged it.
- The copied track fails in another way than the original's, or its packets
  are not the original's: other data, fewer or more packets, or other times.
- The track that fails is not a sound track, such as a copied subtitle.
- The full decode found a fault that the copied track alone does not show.
- A decode of the second look ran past its time limit, wrote more than Axis
  reads, or could not be compared whole. Axis then cannot show that the
  converted file is no worse, so it keeps the original.

Axis does not repair the track. To see which files were converted this way:

- The conversion's page shows **Damaged in the original** on the card
  **Request, state and sizes**, with the track. Check 5 says what was
  compared.
- On the run page, the card **Converted with a track already damaged in the
  original** counts such files, with a link to their list. Each file there
  shows the track and links to its conversion. The card **Files finished
  last** shows the same words beside each file.

Such files are done, not failed. They do not count toward **Pause a
conversion run after failures in a row**, so three of them in a row do not
pause the run.

## When a track starts or ends elsewhere

A conversion can keep every packet of a sound track and still put it in the
wrong place: the whole track a few seconds after the picture, or its end
missing. Such a file decodes cleanly, and its copied track is bit for bit
the original's. Check 6, **The converted file is as long as the original**,
catches it. It reads every packet of both files and, for each track that
the conversion keeps (the picture, every sound track and every copied
subtitle), compares two figures with the original's:

- Where the track starts, counted from the file's first picture packet.
- How long the track lasts by its own packets, from its first packet's start
  to its last packet's end. A Matroska file states one length for the whole
  file, so this is what shows a track cut short.

The tolerance depends on what the conversion did to the track:

| Track | Start may differ by | Length may differ by |
| --- | --- | --- |
| Copied sound track or subtitle | Two ticks of the coarsest clock (2 ms in Matroska), and one frame of the original's picture where the picture is made anew | Two ticks (for a subtitle, from its first line to its last) |
| Sound track made anew | Two ticks, one frame and one of its own packets (the encoder's delay) | Two ticks and two of its own packets |

A frame is the original picture's, for example 41 ms at 23.976 frames a
second in Matroska. The encoder puts the converted picture's first frame on
its own grid, up to half a frame from where it was, and ffmpeg 7.1 does
that to almost every file whose sound starts before the picture. A whole
frame leaves as much room again: in the tests, honest conversions on ffmpeg
7.1 and 9 came out at most 21 ms apart where 43 ms are allowed. The other
side of it is that a copied track moved by less than that, such as 40 ms,
passes.

No sound track or subtitle may differ by more than 49 ms in its start or
its length, so a track moved or cut short by 100 ms or more is rejected.
The picture is what the other tracks are measured against: its packets must
be as many as the original's, and its length may differ by two ticks and,
when it is made anew, one frame of the original's picture. A subtitle that
the conversion made anew (**text_only**), a cover picture and other
attachments are not measured this way. Where the whole file starts is not
compared either: a conversion moves every track by the original's own
start, such as an MPEG-TS recording whose clock started at 101 s, and the
check sees that every track moved alike.

When the check fails, it names the track and both figures, for example "The
copied sound track 2 (E-AC-3) (output stream 1) starts 100 ms later against
the picture than in the original (at 79 ms from the picture's first packet;
-21 ms in the original), more than the 43 ms allowed." The original is
kept, as for any other check.

A few honest conversions cannot be told apart from a track moved by 100 ms,
and check 6 rejects them too:

- A sound track made anew from sound below about 40 kHz (AAC's delay is
  46 ms at 22.05 kHz) while the picture is made anew.
- A sound track made anew at 11 kHz or 8 kHz.
- A picture at fewer than about 10 frames a second.
- An MPEG-TS recording whose clock jumps by 10 seconds or more. ffmpeg
  removes the jump, so every track is shorter (or longer) by it. Axis
  rejected most of these files before this rule too, by the stated length.
- A raw video stream without times, such as an `.h264` file.

Such sources are rare in a film library. For the first two, choose a
profile that copies the sound. Leave the others as they are.

### After an upgrade to this rule

The rule came with version 3 of the checks' rules. Version 3 marks check 6
as too lenient before it, so after an upgrade:

- A run in progress goes on with its next file.
- A converted file whose checks passed by the earlier rules, but that is not
  in place yet, is measured and checked again from the start before Axis
  puts it in place.
- Trials that passed by the earlier rules no longer count toward proving a
  profile version. A version that is already proven stays proven.
- Files that a conversion already replaced are not checked again.
- A worker of the earlier release does not measure each track. A file it
  checks passes check 6 by the earlier rule, which its sentence says, and
  counts as passed by version 2. A replacement is still put in place, but a
  trial no longer counts toward proving a version. Update the workers with
  Axis, or check on this server, to have every file measured. See
  [Run conversions on a worker](11-run-conversions-on-a-worker.md).

## Convert files that Axis keeps

Axis keeps a file when you select **Keep it by hand** on it, and for a file
that a forced grab or a link by hand made. Kept means that Axis does not
replace the file with another release. A conversion is a different thing: it
re-encodes the file you have, and replaces it only after the ten checks
pass. So a run leaves files kept by hand out unless you choose to convert
them, and you make that choice for each run.

A file that was brought over from Radarr or Sonarr
([Migrate from Radarr and Sonarr](16-migrate-from-radarr-and-sonarr.md)) is
not kept. Axis only does not upgrade it automatically. A run lists it like
any other file, and the converted file is brought over still. To leave a
brought-over file out of runs, select **Keep it by hand** on it.

An older run, planned before Axis listed brought-over files like any file, keeps the counts it stored. It shows
its brought-over files under **Kept by hand: Axis does not replace this
file**, and its list names each one "Brought over: not kept any more, a new
run would list it". **Add these N files to the run** still adds them, and
the run lists them as ordinary files.

To convert kept files, for example the first 100, without reading further:

1. Open **Conversions**, then **Conversion runs**, then **Plan a conversion
   run**. Under **Files Axis keeps**, read how many of your files are kept.
2. Select **Also convert files Axis keeps**, choose the files and the
   profile, and select **Make the list**.
3. Under **Limits**, enter 100 in **Stop after this many files**, and select
   **Save the limits**. The run converts only the first 100 files of the
   list.
4. Start the run.

If you made the run without the choice, a notice at the top of the run says
how many kept files it leaves out. In a run that can take them, select the
button in the notice to add them. In a cancelled run, select **Plan a new
run with the same files and profile that includes kept files**.

To add those files to a run you already made:

1. Open the run. It must be **Ready to start**, **Paused** or **Finished**,
   with no file in flight. Pause a running run first, and wait for the file
   in flight to finish.
2. In **Files left out, and why**, on the row **Kept by hand: Axis does not replace
   this file**, read what the row says about this run:
   - On a run that replaces originals, the files are replaced too. The row
     says that their N originals are replaced by their converted files once
     every check passes, and shows the same warning and box as **Replace
     originals from now on**. Tick **I understand: the originals will be
     deleted**. Without the tick, Axis refuses and changes nothing. Axis
     records your confirmation for these files, with the time, and asks for
     each replacement in your name.
   - On a run of trials, the files are added as trials. Each is converted
     and checked, and the converted file is kept aside. The library is not
     touched, so there is nothing to tick.
   - On a run that is **Ready to start**, the files join the list. You
     choose trials or replacing when you start the run.
3. Select **Add these N files to the run**.
4. Wait while the state is **Making the list**. Axis decides each kept file
   as it decided the others. A file the profile would convert joins the
   list, after the files that were there. An episode joins its series. A
   file that has another reason of its own, for example **Already
   efficient**, moves to that reason. A file that is no longer in the
   library is not added, so fewer files can be added than the row said.
   Nothing the run already converted, skipped or took out changes.
5. Start or resume the run. The run never starts by itself after you add
   files. A run that had finished waits, paused, for you to select
   **Resume the run**. On a run that replaces originals, the button says
   how many originals resuming it replaces, for example **Resume the run,
   replacing up to 2 originals**. If the run has a cap, raise it under
   **Limits** to reach the added files. A finished run that cannot convert
   any of the added files, because they are beyond its caps, in a movie or
   series you took out, or past its time budget, stays finished and says
   so under **How it ended**. Make a new run with the choice instead.

A cap is worked out again when files are added, and it keeps a series
whole. So a run can convert more files in all than a new list under the
same cap would: the cap counts the files of each whole series again,
including the files it converted before.

The choice covers the files that are kept when you make it: the files of
the list when it is made, or the files you add. A file that was not kept
then, and that you keep by hand later, is not converted: the run skips it
when its turn comes, with **Kept by hand: Axis does not replace this file**. A
single conversion works the same way.

The card **What this run converts, and how** says under **Files Axis keeps**
whether kept files are included, and who chose that and when.

What the choice changes, and what it does not:

- It lifts one reason only. A kept file that is left out for any other
  reason stays out, for example **Pinned** (it has another hard link),
  **HDR uncertain** or **Already efficient**. A kept file on an offline
  disk waits for its disk, like any other file.
- A kept file goes through the same conditions and the same ten checks as
  any other file. A replacement still needs a proven profile and a safe
  playback verdict, or an unknown one that an administrator accepted.
- The file stays kept after it is converted. Upgrades, searches and the
  file's links page treat it as before.
- Only an administrator can make the choice, and Axis logs who made it.
- A trial of a kept file never needed the choice, because a trial replaces
  nothing. A run still lists kept files only with the choice.

To convert one kept file without a run, open the file, choose **Replace the
original** on the **Convert this file** card, and select **Review the
conversion**. When nothing else holds the file back, the page offers **Also
convert files Axis keeps** as a box of its own. Tick it, tick **I
understand: the original will be deleted**, and select **Replace the
original**. Without the first tick, Axis refuses with "Kept by hand: Axis does not
replace this file."

## Keep a run standing for new files

A standing run does not end when its list is done. It waits, and takes each
movie or episode that arrives later in the library folders it looks at,
whether Axis imported it or a scan found it. It looks at the library folders
that its scope reached when you planned it. A library folder that you add
later is not taken: the run page names it under **Library folders it does
not cover**, and you plan a new run for it. Each new file is decided by
the same rules as the list: a file that is already efficient, of an HDR
kind Axis skips, pinned or hard-linked, kept by hand, or that would not
save the minimum is left out with its reason.

A standing run converts files that no one looks at first, so it needs a
proven profile version, and it replaces originals once you start it. To
keep a run standing:

1. Plan the run as in [Steps](#steps). In **Files that arrive later**, tick
   **Keep this run standing: convert the files that arrive later too**.
2. Choose a proven profile in **Convert with**. With a locked profile, Axis
   refuses the run: "only a run with a proven version can stand".
3. Select **Make the list**, read the list, and select **Start replacing
   originals** with its confirmation ticked. A standing run does not offer
   **Start with trials**.

When every file of its list is done, the state is **Waiting for new files**
and the run asks the workers for nothing. Axis looks for new files every
15 minutes, and after each import. A new file is taken only once it has
settled:

- Its import is over, and so is any step by hand on it, such as a rename.
- No file that its import replaced is still in the recycle folder, where you
  could put it back.
- Axis has probed it, and, for a TV file, identified it. A run of one series
  waits only for the files in that series' folders.
- It has been in the library for the time that **Before a standing run
  takes a new file, wait** sets (two days by default) since it was linked or
  found. Until then, you still have the file exactly as it was downloaded if
  you change your mind about the import. Two days is also how long Axis
  keeps a file that an import replaced (**Keep files replaced by an upgrade
  for**). Keep the two settings the same.

Axis checks these again when the file's turn comes. If an import replaced
the file in the meantime, for example, the file waits again, its row says
why, and the run goes on with other files.

A file that is taken goes after every file of the list. An episode of a
series in the list joins that series. The run then goes on by itself,
unless another run is running: one run runs at a time, so it waits for that
one. A file is decided once: a file you take out of the list stays out, and so
does a later file of a movie you took out. A file converted with this
version, or left out, is not looked at again. The one exception is a file
left out as pinned because it had another hard link: when a scan finds that
link gone, the run looks at the file again.
Files kept by hand are left out of a standing run's new files, even when you
ticked **Also convert files Axis keeps**: that choice covers the files kept
when you made it.

The card **Progress of this run** shows, under **New files**, when the run
last looked, how many files it added, how many wait for the time a new file
is left alone and when the first can be taken, and how many wait for
something else. **Taken in later** says how many files the run added since
its list was made, and how many of them it converted. On a file's row, the
state says when it was added.

When one look finds more new files than **Hold new files for a person when
more arrive at once than** allows (100 by default), the run adds them but
converts nothing: it pauses, and **Needs attention** says "N new files were
found at once; read the list before they are converted." The run page lists
the files under **New files to read before they are converted**. Take out
any file that you do not want converted, and then select **Convert these
files, replacing their originals**. If you take every file out, the run goes
on by itself. **Resume the run** is not offered for this pause.

One standing run takes the new files of each kind of library folder:
movie, TV or other. Axis refuses a second standing run for a kind that a
standing run already takes, so two runs never take the same file. A run
that is cancelled or finished, or whose standing you switched off, takes no
kind any more.

Pausing, resuming, cancelling, the limits and **Take out of the run** work
as for any run. A paused standing run takes no new file until you resume it.
A cap on files or on the saving counts the files added later too. When a cap
is reached and every file within it is done, or the time budget is used up,
the run finishes. When conversion work is paused after a restart, the run
asks for nothing until you select **Resume conversion work**.

To stop taking new files, select **Switch standing off**. The run then takes
no new file, converts the files that wait in its list, and ends when its
list is done, as any run. You cannot switch standing on again, or
on a run planned without it: plan a new standing run instead. Its list
leaves out the files already converted with the version as **Converted with
this version already**.

If the run's profile version cannot replace files any more, for example
because you made a new version of the profile, the run pauses itself and
**Needs attention** says so. Resuming does not help. Cancel the old run, or
switch its standing off, and then make a new standing run with the current
version.

## Convert by size alone, whatever the HDR or scan type

By default a run leaves out Dolby Vision, HDR10+ and HDR whose signalling
the probe could not classify, and pictures not known to be progressive, each
with its reason in **Files left out, and why**. If you would rather convert
them and accept what is lost, switch on **Convert by size alone, whatever
the HDR or scan type** under **System**, **Settings**, in the conversion
settings. It is off unless you switch it on. With it on:

- Dolby Vision is converted to its base layer (HDR10, HLG or SDR, as the
  file's compatibility id says), and the Dolby Vision layer is lost.
- HDR10+ is converted to HDR10, and its dynamic metadata is lost.
- HDR the probe could not classify is taken by its transfer characteristics
  (PQ as HDR10, HLG as HLG, an SDR transfer as SDR).
- A picture not known to be progressive is taken as progressive.

Still left out: Dolby Vision without a compatible base layer (profile 5),
whose colours would be wrong; HDR whose kind cannot be told at all; pictures
known to be interlaced; and files with other hard links. The checks of each
converted file expect what the conversion makes, so a file that does not
come out so is rejected and its original kept. A run's list is made when it
is planned: plan a new run after you change the setting.

## Convert files Axis is not sure of

Off by default. A run leaves a file out when Axis has a doubt about it. If
you can download a file again, you might prefer to have it converted. To do
that, switch on **Convert files Axis is not sure of** under **System**,
**Settings**, in the conversion settings (`convert.unsure`, on that page
only). With it on, a file is no longer left out for one of these reasons:

- **Not known to be progressive**: the picture is taken as progressive.
- **HDR uncertain**: the picture is taken by what the file says: PQ as HDR10,
  HLG as HLG, and otherwise SDR. A 10-bit picture with no colour signalling
  is written as SDR. HDR10 metadata that is not whole, and colour values Axis
  does not know, are left out.
- **Facts missing** and **Facts do not add up**: the file is counted at its
  own size, so a run's estimated saving leaves it out. A file known to be in
  a better codec, or already efficient, is still left out.

Everything that Axis is sure of still keeps a file out: Dolby Vision, HDR10+,
interlaced pictures, HDR that the profile would have to tone-map to SDR, a
better codec, a codec without figures, already efficient, would not shrink,
streams the profile cannot carry, and other hard links. Dynamic HDR metadata
of a kind Axis does not know is left out too, as **HDR10+**. Every check after
the encode is made as before, so a converted file that does not come out as
planned, or is not smaller by the profile's saving, keeps its original.

The other two settings go further. With **Convert by size alone** on too,
Dolby Vision with a compatible base layer and HDR10+ are converted as that
setting says. With **Convert every file by size alone, with no checks before
converting** on, that setting decides alone and this one changes nothing.

A standing run looks again at the new files it left out for one of these
reasons, at its next look after you switch the setting on. The files of its
first list are not looked at again: plan a new run for those.

## Convert every file by size alone, with no checks before converting

Off by default. **Convert every file by size alone, with no checks before
converting** under **System**, **Settings**, in the conversion settings
(`convert.no_checks`, on that page only) lets every file through the checks
made before a conversion, and leaves the decision to what the conversion
makes: a converted file that is not smaller by the profile's saving (check
9) keeps its original.

- Nothing about the picture keeps a file out. HDR is taken as **Convert by
  size alone** takes it, and what that still refuses is converted too: Dolby
  Vision without a compatible base layer (profile 5) is written as its base
  layer, whose colours may then be wrong; HDR whose kind cannot be told, such
  as a 10-bit picture with no colour signalling, is written as SDR; an
  interlaced picture is converted as it is, not deinterlaced; HDR10 metadata
  that is not whole, and colour values Axis does not know, are left out.
- The estimate keeps no file out: not a codec it has no figures for, missing
  or inconsistent facts, a better codec, already efficient, or would not
  shrink. A file it cannot size is counted at its own size, so a run's
  estimated saving leaves it out.
- Still never converted: files with other hard links, what the output
  container or the profile's rules cannot carry, HDR that the profile would
  have to tone-map to SDR, and files not read yet or on a disk that is
  offline. Every check after the encode is made as before.

A standing run looks again at the new files it left out for a reason this
setting lifts, at its next look after you switch the setting on. The files of
its first list are not looked at again: plan a new run for those.

## Quick checks only: a plain transcode

Off by default. **Quick checks only (a plain transcode)** under
**System**, **Settings**, in the conversion settings
(`convert.quick_checks`, on that page only) skips the five checks that read or decode the
whole of both files: 4 (the picture's own HDR values), 5 (a complete
decode), 6 (the packets), 7 (the copied tracks bit for bit) and 8 (the
picture's similarity). Each is recorded on the conversion's page as "Not
made", not as passed, and the file is trusted as ffmpeg wrote it, as a plain script
would. The checks that take no time are still made, since they are what
keep an original from being lost: the file is there (1), the original did
not change meanwhile (2), the streams are the planned ones (3), it is
smaller by the profile's saving (9), and the request's gates hold just
before placement (10). A trial passes on those and is marked
quick-checked, but it never counts toward proving: a profile version is
proven with the full checks, so make its trials with the setting off, and
switch it on afterwards to speed up the work that follows.

## Leave out cover pictures

Off by default. A file with a cover picture (an embedded poster, often
`poster.jpg` in a Matroska release) is not converted into Matroska, because
ffmpeg would write the picture as a second video track, which players can
take for the film. **Leave out cover pictures** under **System**,
**Settings**, in the conversion settings (`convert.drop_covers`, on that
page only), converts such a file and leaves the cover picture out of the new one;
media servers show their own artwork. Fonts and other attachments are kept
either way, and an MP4 output carries its covers as before. The setting is
read when a conversion is planned, and again before it starts.

## Re-encode audio to Vorbis

A profile copies every audio track untouched unless you choose otherwise.
On a remux with many dubbed tracks, the audio can be most of the converted
file. To make it smaller, edit the profile and choose **re-encode every
track to Vorbis (quality 4)** under **Audio**. Each kept
track is then re-encoded to Vorbis at quality 4 (`-q:a 4`), with its
channels kept; a track with more than eight channels is copied. It is for
Matroska (mkv) profiles only, and no built-in profile uses it, so nothing
changes unless a profile chooses it. Combine it with **Keep audio
languages** to drop dubs as well.

Vorbis is lossy: lossless tracks such as TrueHD or DTS-HD MA are no longer
lossless, and some players cannot play Vorbis directly, so a media server
converts it for them while it plays.

## Replace originals in a folder no media server maps

A replacement needs the playback verdict of the file's library folder to be
safe, or unknown and accepted. The verdict comes from the media server
libraries mapped to the folder on **Player compatibility**. A folder that no
media server library maps has nothing behind its verdict: it is unknown, and
a run that replaces originals pauses itself at its first file there. That is
the case when you use no media server, or when your media server reads
copies of the library kept in other folders.

If your players can play what the profile makes, you may accept that unknown
verdict for the folder:

1. Open **Library**, then **Conversion profiles**, then **Assign
   conversion profiles to library folders**, and choose the profile in the
   folder's row. A card names the folder and the profile.
2. Under its playback verdict, read what accepting means, and tick the box.
3. Select **Accept the unknown verdict for this folder**.

The acceptance counts for the profile's current version only: a new version
needs it again. It counts only while no media server library maps the
folder; once one does, that library's verdict decides. It never lets a risky
verdict through. To take it back, select **Withdraw the acceptance** on the
same card. Through the API, the same are `accept_folder_verdict` and
`withdraw_folder_verdict`
([Let an agent or a script drive Axis](35-drive-axis-from-an-agent-or-script.md)).

## What the screen shows

Axis stops a run by itself in a few cases and says why on the run page:

- When a set number of files in a row fail or are rejected by a check
  (the setting **Pause a conversion run after failures in a row**), the run
  pauses. Something they share, such as the profile, a worker or a disk, is
  more likely than bad luck. Look at their conversions, and then resume.
- When a file would not have been smaller, the run skips it and goes on.
  This does not count as a failure. See
  [When a file would not have been smaller](#when-a-file-would-not-have-been-smaller).
- When a track that a conversion copied is already damaged in the original,
  the file is converted, and the run counts it as done and goes on. See
  [When a track is already damaged in the original](#when-a-track-is-already-damaged-in-the-original).
- The run looks at its files about once a minute. When a conversion ends,
  including one that fails, the run asks for its next file within about a
  minute. If the worker went away during the encode, Axis finds that the
  encode ended when it next tidies the conversions, up to 15 minutes later.
- When a worker pauses after an encoder crash, the run pauses too.
- When a disk is offline, its files wait ("an offline disk is not a
  failure") and the run goes on with the others.
- When no connected worker can reach a disk, its files wait too. A file of
  that disk that the run already asked for, and that no worker has taken
  yet, is given back: its conversion says "Given back by conversion run"
  and why, and the file waits in the list again. The run names the disk
  among those whose files wait and goes on with the other disks' files.
- When no worker is connected, the run waits and goes on by itself when one
  is. The run page also says why this server's own worker is not taking
  the files: it is off (**Convert on this server**), this server does no
  heavy work (**Where converted files are checked**), it waits until
  conversion work is resumed after a start, it is paused after its encoder
  crashed, it is starting or starting again, or it cannot start and why.
- When a conversion ends "Not judged" (Axis changed between the encode and
  the checks), the run asks for that file again. This does not count as a
  failure.

Only one run runs at a time. A standing run that waits is not running: you
can start another run. A standing run runs only when it can convert a file
now: within its hours, with a worker connected, and with a file on a disk
that can take it. Until then it waits without blocking other runs, and the
run page says why. If a standing run is running but converts nothing, a run
that you start takes its place, and the standing run waits until your run
is done or paused.

## What can go wrong

| What you see | What to do |
| --- | --- |
| "Tick at least one library folder." or "Choose a series." | Complete the form. |
| "There is no usable video conversion profile." | Open **Conversion profiles**, copy a built-in profile, and check that the profile validates. |
| The state is **The list could not be made** | Read the message on the run page. Make the run again. |
| "Nothing would be converted: see what is not in the list, below." | Look at **Files left out, and why**. The profile may skip everything, for example HEVC sources. |
| Many files are under **Kept by hand: Axis does not replace this file** | You keep those files by hand, or the run was planned before brought-over files were listed like any file. Select **Add these N files to the run** on that row. See [Convert files that Axis keeps](#convert-files-that-axis-keeps). |
| "Pause the run to add these files." or "You can add these files once nothing of the run is in flight." | Pause the run, wait for the file in flight to finish, and then select **Add these N files to the run**. |
| "This run replaces originals: adding the files Axis keeps replaces their originals too" | The run replaces originals, and you did not tick the box. Read the warning on the row, tick **I understand: the originals will be deleted**, and select **Add these N files to the run** again. |
| "The files Axis keeps were not added, and the run is as it was" | The job that adds them stopped. The run and its list did not change, and the choice is off again. Read the rest of the message, and then select **Add these N files to the run** again. |
| A file of the run says "Not converted: the result would not have been smaller than the file." | Nothing to do: the file is as it was. The run does not try it again with this version of the profile. See [When a file would not have been smaller](#when-a-file-would-not-have-been-smaller). |
| The run page shows **Converted with a track already damaged in the original** | Nothing to do. Those files were converted, and each has its damaged track as the original had it. See [When a track is already damaged in the original](#when-a-track-is-already-damaged-in-the-original). |
| A file of the run says "Skipped: 2 files of this season with the same kind of picture ..." | The run expects the file to end the same way as those files. To try it anyway, open the file and convert it from its page. |
| "Choose one of the orders offered." | Select one of the three choices in **Order of the list**, and select **Make the list** again. |
| A disk's row in **Space on each disk** says "Not known while it is away" | The disk is offline or not recognized. Look at it under **Storage**. Its files wait, and the run goes on with the other disks. |
| **Start replacing originals** is missing | The version is locked. "A run with a locked version makes trials until enough have passed, then pauses for you to prove it." |
| "Conversion work has been paused since Axis started" | Select **Resume conversion work**. |
| "Replacing originals needs the profile's current version: this run's is not, so it can only make trials." | Make a new run with the current version. |
| "only a run with a proven version can stand" | Prove the profile ([Prove a conversion profile with trials](09-prove-a-profile-with-trials.md)), or plan the run without standing. |
| "Conversion run N stands for the movie library folders already" (or TV, or other video) | One standing run takes the new files of each kind of library folder. Switch standing off on that run, or plan this one without standing. |
| "A standing run replaces originals: start it replacing originals, or switch standing off to make trials with it." | Select **Start replacing originals** with the box ticked, or switch standing off first. |
| A standing run says **Waiting for new files** and a file you added is not in the list | The file has not settled yet. **New files** says how many wait and for what. A file waits two days by default after it arrives. If the file is in a library folder that you added after you planned the run, the run does not cover it: see **Library folders it does not cover**, and plan a new run for it. |
| A standing run's state is **Waiting** with files to convert | The run page says why: another run is running, it is outside its hours, no worker is connected, or the files' disk is away or full. The run goes on by itself when that changes. |
| "No conversion worker is connected" and "This server's own worker is off" | Turn **Convert on this server** on in **Settings**, or attach a worker. If `AXIS_CONVERT_ON_THIS_SERVER` turns it off, change it where Axis is deployed. |
| "This server's own worker is paused: its encoder crashed on job N" | Look at the server (Axis's log, the GPU's driver), then select **Resume this worker** on the **This server** card under **Conversion workers**. |
| A file of a standing run says "It waits to settle" | Something happened to the file after the run added it, such as an import that replaced it. The run asks for it again later, once it has settled. |
| A standing run paused itself: "its profile version cannot replace files any more" | Resuming does not help. Cancel this run, or switch its standing off, and then make a new standing run with the profile's current version. |
| "N new files were found at once; read the list before they are converted." | Open the run, read **New files to read before they are converted**, take out what you do not want converted, and select **Convert these files, replacing their originals**. |
| "Another conversion run started at the same moment" | A standing run began converting just as you selected **Start**. Select **Start** again. |
| "This standing run has ended: the files Axis keeps are not added to it" | Plan a new run for the kept files, with **Also convert files Axis keeps** ticked. |
| "The run paused itself." with "The verdict is unknown" or "The verdict is risky" | The playback verdict of a library folder no longer lets a replacement through. Follow the link to **Playback verdicts** to see which devices. When the verdict is safe again, or you accepted the unknown verdict ([Accept an unknown verdict](08-see-what-converting-would-save.md#accept-an-unknown-verdict)), resume the run. A risky verdict cannot be accepted. |

## Verified

- Conversion runs have run on generated libraries only (up to 50,000 files
  and 1,500 series), with the tests standing in for the worker's results.
  On a real library, a run has gone only as far as its first trials. No
  run has replaced an original there.
- Everything a run asks of a conversion rests on the single-file
  conversions. Those have passed trials of real movies, and have not
  replaced an original in a real library
  ([Prove a conversion profile with trials](09-prove-a-profile-with-trials.md)).
- Converting a file whose copied track is already damaged in the original
  has run in the tests only, on generated clips with bytes damaged inside
  their E-AC-3 packets, copied into Matroska and, in the measurement's own
  tests, between Matroska and MP4. Copies onto an MPEG-TS clock and from
  other containers are not tested. Three such files in a row in a run were
  tested with the tests standing in for the worker's results. The short
  last packet is tested on a generated Matroska clip with E-AC-3 at
  44.1 kHz.
- Check 6's measure of each track's start and length is tested on generated
  clips only: honest conversions by each profile from Matroska, MP4,
  MPEG-TS, AVI and MPEG-PS, encoded with ffmpeg 7.1 and 9, and conversions
  with a sound track moved by 45 ms, 100 ms or 3 s, or cut short, measured
  on this server and by the worker's measurement code. The tolerances come
  from those clips. It has not checked a real movie yet.
- Converting kept files has run in the tests only: one kept movie file
  replaced by a real encode on a generated clip, the claim, the last check
  and the placement of a kept file with a stand-in output, and runs on
  generated libraries. No kept file in a real library has been converted.
- The dashboard's card **Conversion runs** has run in the tests only, as HTML.
  It has not been looked at in a browser.
- The progress bars have been checked in the tests as HTML. They have not
  been looked at in a browser in every theme. The speed and the time left
  are worked out from the percent the worker reports and the time the job
  has run. The worker does not report frames a second.
- The orders, **Space on each disk** and the corrected estimates have run
  in the tests only, on generated libraries, with the tests standing in for
  the worker's results. No run on a real library has used them, and the
  table has not been looked at in a browser.
- Only the files of runs whose list records the kind of each file count as
  results. A run planned before Axis recorded kinds keeps the estimates it
  was made with, and its converted files do not correct later estimates.
- Standing runs have run in the tests only, on generated libraries, with
  imports, recycled duplicates and renames by hand written as the
  database records them, and the tests standing in for the worker's
  results. No standing run has taken a real import, and the run page
  (with its list of files held for you) has not been looked at in a
  browser.
- A file that would not have been smaller, and the files like it, have run
  in the tests only: a real `axis-worker` with a stand-in for ffmpeg that
  writes past the file's size, and runs on generated libraries with the
  tests standing in for the worker's results. No real encode has been
  stopped this way. The card **Files skipped as the run went, and why** and
  the page of one reason's files have been checked in the tests as HTML,
  and have not been looked at in a browser.
- A failed encode ending its conversion at once, and a run asking for its
  next file at its next step after a failure and after a file that would
  not have been smaller, are tested with a real `axis-worker` and a
  stand-in for ffmpeg.
- Planned and not built yet: a per-disk read limit.
