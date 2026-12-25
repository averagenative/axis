# Run conversions on a worker on another machine

This page shows you how to attach a conversion worker with the guide in
Axis, check that it works, and decide where Axis checks the converted
files. The worker runs on another machine, such as a desktop with a GPU.
It reaches your disks through a network mount, and Axis stays on the
server. Allow about an hour for the first setup. Most of that time goes
into the mounts.

The guide is five pages on the **Conversion workers** page. You say what
the machine is, and Axis gives you the text that starts the worker there:
a `docker run` or `podman run` command, a `compose.yaml` file, or a Quadlet
`.container` file. The last page shows you when the worker has registered
and what it can do.

[The remote worker example](../deploy/examples/remote-worker/README.md)
explains the same setup line by line, for when you want to do it by hand
or understand what the text does.

## This server converts too

You don't need a worker on another machine to convert. By default, Axis
runs its own worker on the server: the same `axis-worker` program, started
and watched by Axis, on the disks the server has. The **Conversion
workers** page lists it first, as **This server**.

- It converts only what you start: a conversion, a trial, a conversion run
  or a sample measurement. After every restart, conversion work waits until
  you select **Resume conversion work**, and Axis starts its own worker only
  then. At its first start, the worker tests its encoders with a few
  one-second encodes before it takes work.
- It runs at the lowest priority, one file at a time, with ffmpeg's threads
  capped at about half the server's processors. **Threads for conversions
  on this server** in **Settings**, in the **Conversions** card, sets the
  cap.
- When a worker you attached is connected, has proved the file's disk and
  could take the file, this server leaves the file to it: it takes a file
  only when no such worker took it within 30 seconds.
- When the container was given a GPU, it uses the GPU, as a worker does.
  If you give the container a GPU later, select **Measure this worker's
  encoders again** on the **This server** card. See
  [This server's own worker](../deploy/README.md#this-servers-own-worker).
- A new disk, or a new **Threads for conversions on this server**, starts it
  again once the file it is converting is done. The card says so meanwhile.
- If its encoder crashes, it is paused until you select **Resume this
  worker** on its card. Axis restarts its own worker by itself at times, and
  those restarts do not end the pause.

To keep the server from heavy work, do one of these:

- In **Settings**, in the **Conversions** card, set **Convert on this
  server** to **Off**.
- Set `AXIS_CONVERT_ON_THIS_SERVER` to `off` in Axis's environment. The
  Settings page then shows the setting as given, and cannot change it.
- Set **Where converted files are checked** to **Only on a worker: this
  server does no heavy work**. This server then neither converts nor checks.

The **This server** card shows its state: **Connected** while it runs,
**Waiting** until conversion work is resumed after a start, **Starting**,
**Off** (the card says which setting turned it off), **Starting again** after
it stopped by itself, **Paused** after its encoder crashed, or **Cannot
start** (the card says why). The card has no **Revoke** button: turn the worker off with the
setting instead.

The rest of this page is about a worker on another machine.

## Before you begin

You need:

- Axis on the server, reachable from the worker's machine. Use a reverse
  proxy with TLS: a worker refuses to send its token over plain http to
  another machine unless you tell it that the network is trusted. See
  [Run Axis behind a reverse proxy](13-run-behind-a-reverse-proxy.md).
- The server's disks mounted into Axis's container read-write, and
  **Read-only storage** switched off. Each disk must have its marker
  file, because a worker recognizes a disk only by its marker. A disk that
  was added while it was mounted read-only gets its marker the first time
  Axis finds it mounted read-write. The guide lists such a disk and does
  not let you select it.
- On the worker's machine: Docker (with the Compose plugin if you want a
  `compose.yaml`) or Podman (Podman 5 for Quadlet), and a way to mount the
  server's disks: NFS if you can, otherwise sshfs or SMB.
- For an NVIDIA GPU: the NVIDIA driver and the NVIDIA Container Toolkit on
  that machine. For an Intel or AMD GPU: the GPU's VA-API driver. For the
  CPU only: nothing more.
- An administrator account in Axis. Only administrators see the guide.

You don't choose a version. The text names the image of the Axis version
that generates it, and a worker of another version is refused.

## Attach the worker

1. In Axis, open **Library**, then **Conversion workers**, and select
   **Attach a worker**.

2. On **Step 1 of 5: the machine**, enter the following, and then select
   **Next: the disks**:

   - **Name of the worker**: lower-case letters, digits and `-`, such as
     `desk`. The container on that machine is named after it.
   - **Container tool on that machine**: Docker, Docker Compose, Podman,
     or Podman Quadlet.
   - **Encoder**: an NVIDIA GPU, an Intel or AMD GPU, or the CPU only. The
     worker is told to use that family of encoders only.
   - **Processor**: x86-64 or ARM64. This is for your information. The
     published image has both, and the container tool takes the right one.
   - **Address the worker reaches Axis at**: Axis offers the address your
     browser uses. Change it if the worker reaches Axis another way. If the
     address is plain http to another machine, select the checkbox that
     says the network is trusted, or the worker refuses to start.

   Nothing is created yet.

3. On **Step 2 of 5: the disks**, select **The worker reaches this disk**
   for each disk the worker will reach. For each selected disk, choose
   **How it is mounted on that machine** and enter **Its path on that
   machine**. Then select **Next: mount the disks**.

   | Choice | When to use it | What the worker does |
   | --- | --- | --- |
   | **A disk of that machine (no network mount)** | The worker runs on the machine that holds the disk | Checks every file as strictly as the server |
   | **NFS** | The disk is on the server and you can export it | Checks every file as strictly as the server |
   | **sshfs** or **SMB/CIFS** | NFS is not possible | Checks a file by its size, its time to the second and samples of its content, because these mounts do not keep file identities |

   The path may hold letters, digits and `/ . _ -`. If your path has other
   characters, enter a plain one and change the text by hand afterward.

4. On **Step 3 of 5: mount the disks**, run the commands for each disk on
   the worker's machine. Replace the words in capitals first: `SERVER` is
   the address of the machine that holds the disk, `/PATH/ON/SERVER` is the
   disk's top directory there (`SHARE` for SMB), and `AXIS_USER` is the
   user Axis runs as there. Axis does not know these values and does not
   guess them.

   A disk is ready when the last command shows `.axis-volume`. The mount
   must be writable, and it must reach the server as the user Axis runs
   as, because Axis accepts only converted files that its own user owns.

5. Select **Create the worker and show its token**. Have the worker's
   machine at hand: the next page shows the token once.

   To change something first, select **Back: the disks**. Every page has a
   button that takes you back with your choices kept.

6. On **Step 4 of 5: start the worker**, do the three parts on the worker's
   machine, in order:

   1. Copy the token, and put it in a file that only your user can read.
      The page gives you the commands. Never put the token on a command
      line or in an environment variable. Axis keeps only a hash of the
      token, so it cannot show it again.
   2. Run the command, or save the file under the name the page says. The
      text names the token's file and never the token.
   3. Run the commands that start the worker and show its log.

   Select a block once to mark all of it for copying.

7. Select **Next: wait for the worker**. **Step 5 of 5** updates by itself.
   When the worker registers, the page shows:

   - Its state, its `axis-worker` version and its ffmpeg version.
   - **Encoders it measured as usable**: the worker runs a short test
     encode for each encoder when it starts.
   - **The disks you ticked**: each one **Proved** or **Not proved**, with
     what to do for a disk that is not proved.

   When the worker is connected, can encode, and has proved every disk you
   selected, the page says "The worker is attached" and links to **Measure
   samples on a worker** and **Plan a conversion run**.

   ![The Conversion workers page with the worker desk Connected, its usable encoders, and the two disks it can reach](images/11-workers.png)

8. If you did not already, select **Resume conversion work** on the
   **Conversions** page. Axis holds conversion work after every start.

9. Run a trial on one film
   ([Prove a conversion profile with trials](09-prove-a-profile-with-trials.md)).
   The conversion's page shows **Converted on** your worker, and **Checked
   on** where the measurements were made.

To add a worker for a setup the guide does not cover, such as Kubernetes or
a configuration file of your own, use **Add a worker without the guide** on
the same page. It asks for a name and shows the token once.

## What the generated text does

Every form of the text starts the same container:

- It runs read-only, without capabilities and without new privileges, with
  a limit on its processes. It writes only to `/tmp` (a tmpfs) and to the
  work area at the top of each disk. `/run/secrets`, where the token file
  is mounted, is a small tmpfs too: Podman 6 does not start a read-only
  container with a file mounted there otherwise.
- It runs as your own user, so that it can read the token file and write
  through the mounts as you do.
- It gets the GPU only when you chose one.
- It lists the disks at fixed paths inside the container (`/media/disk-1`
  and so on), and names the disks you mounted with sshfs or SMB in
  `AXIS_WORKER_VOLUMES_WITHOUT_FILE_IDENTITY`.

The Podman command for an NVIDIA GPU matches a setup that ran on real
hardware. The other forms are written from the tools' documentation and
have not run on real hardware yet. See
[What has been run for real](../deploy/examples/remote-worker/README.md#what-has-been-run-for-real).

## A small ARM board as a worker

You can attach a small ARM board, such as a Raspberry Pi 4 or 5, as a
worker. The published image has an ARM64 build, and the guide generates the
same text for it. Choose **CPU only**: Axis has no hardware encoder for
these boards.

Be realistic about what you get:

- Software encoding on such a board is slow. Expect one film to take many
  times longer than on a desktop, and longer again for 4K.
- The board runs at full load for the whole time. Give it cooling and a
  power supply that can hold that load.
- Reading and writing through a network mount on the board's network port
  adds to the time.
- The checks of a converted file decode the whole film, so they are slow on
  the board too. Leave **Where converted files are checked** on **On this
  server** unless your server is weaker than the board.

On a four-core ARM single-board computer with 8 GB of memory, software HEVC
encoding of 1080p video at 10 bits ran at about 1 frame a second with the
`fast` preset and about 0.8 with `medium`, so a two-hour film takes about two
days. The board's hardware HEVC encoder was listed by ffmpeg but did not
work.

Such a board is fine for trying the worker out on a short file. It is not
for converting a library: for that, use a machine with a GPU.

## Keep an encode from taking the whole machine

By default, ffmpeg on a worker uses about one thread per processor for the
decoder, as many for its filters, and, with the software encoders, as many
again for the encoder. Even with a GPU encoder, the source is decoded on the
processor. If the machine has other work to do, or stops responding under
full load, give the worker one or both of these options. Set them in the
worker's configuration file, or as environment variables in the text the
guide gives you:

| Option | Environment variable | What it does |
| --- | --- | --- |
| `ffmpeg_threads = 4` | `AXIS_WORKER_FFMPEG_THREADS=4` | Each of ffmpeg's decoder, its filters and a software encoder (x265's thread pool, x264's threads) uses at most this many threads, from 1 to 64. The checks this worker measures use the same number for their decoders and filters. Unset, the default, leaves ffmpeg its own choice. |
| `encode_memory = 32` | `AXIS_WORKER_ENCODE_MEMORY=32` | The memory, in GiB, each ffmpeg that encodes may reserve, from 1 to 256. The default, 8, is too little for a 4K encode with x265 on many threads, which then fails with "memory allocation failure". A worker that Axis runs on its own server takes it from the environment of `axisd`. |
| `decode_on_gpu = true` | `AXIS_WORKER_DECODE_ON_GPU=true` | A conversion with a GPU encoder (NVENC or VA-API) also decodes the source on that GPU, so that the processor has little left to do. The default is `false`. |

The worker writes both values in its log when it starts, in the line that
says `axis-worker ... starting:`.

`ffmpeg_threads` limits each part of ffmpeg, not the machine: an encode can
still keep about three times that many threads busy. To cap the whole
container, also give it a CPU limit, such as `--cpus 4` for Podman or
Docker, or `cpus:` in a `compose.yaml`.

With `decode_on_gpu`, ffmpeg still decodes a stream on the processor when
the GPU's decoder does not take its codec or profile, such as H.264 at
10 bits. If ffmpeg fails while the GPU decodes, for example because the
GPU did not reach the container, the worker converts the same file again
right away with the processor decoding, and its log says "converting again,
decoding on the processor". The conversion fails only if that second run
fails too. If ffmpeg crashes, the worker is paused as after any crash, and
the file is not converted again. Every converted file goes through the same
ten checks, whichever way it was decoded.

Neither option changes what Axis makes: the quality, the streams and the
checks are the same. With neither option set, the worker runs exactly the
command Axis sends it.

## Choose which encoders a conversion tries first

Every built-in conversion profile tries the software encoders first,
because they make the smallest files. On a worker that is allowed to run
both the software encoders and its GPU, that means the slow software
encoders. The guide avoids this by telling a GPU worker to run its GPU's
encoders only.

To keep the software encoders as a fallback and still use the GPU first,
change the order instead:

1. In **Settings**, in the **Conversions** card, set **Order of encoder
   families** to `nvenc, vaapi, software`.
2. Allow the worker to run both families, for example
   `AXIS_WORKER_ENCODER_FAMILIES=nvenc,software`, and restart it.

Of the families a profile allows and a worker runs, a conversion tries the
ones named in the setting first, in that order, and then the others in the
profile's order. A worker with a GPU then uses its GPU, and falls back to
the software encoders for a file its GPU encoder cannot make, such as an
HDR10 film on a GPU that did not pass the HDR10 test. A worker without a GPU
uses the software encoders. The setting never adds a family that a profile
does not allow.

Leave the setting empty to use each profile's own order. A conversion that
is waiting for its checks keeps the encoder it was given if you change the
order. The savings estimates do not follow this setting: they use
**Encoder the video estimates assume**.

## Choose where Axis checks converted files

Before Axis places a converted file, it runs ten checks. Several of them
decode the whole file and compare pictures, which is heavy work for a small
server. In **Settings**, in the **Conversions** card, the setting **Where
converted files are checked** has three choices:

| Choice | What happens |
| --- | --- |
| **On this server** (default) | The server makes every measurement, with the number of threads **Threads for checks run on this server** sets (2 by default), at the lowest CPU and I/O priority. |
| **On a worker when one is connected, else on this server** | A connected worker that has proved the file's disk measures. If none is connected, the server measures. |
| **Only on a worker: this server does no heavy work** | Only a worker measures. If none is connected, the conversion waits and says why. This server's own worker does not run either. |

In every mode, the server decides every check. A worker only sends
figures. Before Axis uses them, it confirms that they describe the files on
its own disk. By default, the setting **Confirm a worker's checks on the
whole file** makes the server read the whole converted file once. Choosing
a worker means you trust it with the figures it measures. A worker that
lied about a decode could get a damaged file accepted. The
[example](../deploy/examples/remote-worker/README.md#7-choose-where-axis-checks-converted-files)
explains this trust in full.

Once every check of a file has passed, Axis keeps that result. If the file
cannot be put in place at once (a scan holds the disk, or the server
restarts), Axis puts it in place later without measuring or checking it
again, as long as it is still the same file. A file that changed in the
meantime is checked from the start.

## See how the worker contains ffmpeg

A worker runs ffmpeg and ffprobe on your media in a sandbox: they open only
the system's files and the files the worker gives them, write only their
own scratch folder and the converted file, cannot change a file's mode,
owner or times, make no network connection, and cannot reach other
processes. An encode on the GPU may also open the GPU's render nodes and the
NVIDIA devices, and read the parts of `/proc` and `/sys` that the drivers
need.

On the **Conversion workers** page, each worker's card shows **Sandbox of
its ffmpeg**: the mode, the machine's Landlock version, the layers applied,
and those missing. The worker's log says the same when it starts.

The mode is the worker's own: `AXIS_WORKER_SANDBOX` (`sandbox` in its
file).

| Value | What it does |
| --- | --- |
| `best_effort` | The default. Applies every layer the worker's machine offers, and converts whatever is missing. |
| `enforce` | Converts nothing while a required layer is missing. Choose it when you would rather have a stopped worker than an unsandboxed ffmpeg. |
| `off` | No sandbox, only the limits on time, memory and files. |

What the machine needs, and what to do when a layer is missing, is in the
deployment guide, under
[The helper programs' sandbox](../deploy/README.md#the-helper-programs-sandbox).

## What can go wrong

The last page of the guide, the worker's log and the conversion's page say
what happened. The example has
[a table of messages](../deploy/examples/remote-worker/README.md#when-something-goes-wrong).
The ones you meet most:

| What you see | What to do |
| --- | --- |
| Step 5 says "The worker has not registered" | The worker did not reach Axis, or Axis refused its token. Read the worker's log. Check that the address works from the worker's machine, that the token file holds exactly the token step 4 showed, and that a reverse proxy passes `/api/v1/worker/` on without a login page. If the token is lost, revoke the worker and attach another. |
| Step 5 shows a disk as **Not proved** | The worker did not find `.axis-volume` at that disk's path in its container. Run `ls -a` on the directory you mounted the disk at: it must show `.axis-volume`. Then restart the worker. |
| Step 5 says no encoder of the family you chose is usable | The GPU did not reach the container, or its driver is missing. The page says what that GPU needs on the machine and why each encoder failed. Restart the worker afterward: it measures again when it starts. |
| Step 1 says "There is a worker of that name already" | Choose another name. A revoked worker keeps its name. |
| **Paused** badge on the worker | Its encoder crashed. It takes no more work, so that a bad GPU or driver is not given the next film. Look at the worker's machine (its log, `dmesg`, `nvidia-smi`), then select **Resume this worker**. A resume covers that one crash: if the same job crashes again on the worker, the worker is paused again. |
| **Not heard from** badge | The worker has not been heard from recently. Check the machine, the network and the proxy. |
| The worker's log says "the report was answered 503" (or `429`), "trying again until its lease runs out" | A proxy, or a busy Axis, did not take the result. The worker keeps the result and tries again, more slowly each time, until the job's lease runs out; it drops the job only when Axis's worker API itself refuses it. If it happens often, raise the proxy's limits for `/api/v1/worker/`. |
| "source changed: ..." on a conversion | The disk is mounted with sshfs or SMB and is not listed as one without file identities. List it in `AXIS_WORKER_VOLUMES_WITHOUT_FILE_IDENTITY`, restart the worker, and request the conversion again. The guide lists it for you when you choose sshfs or SMB for the disk. |
| "Waiting for a worker to check it: no connected worker has proved its volume" | You chose **Only on a worker: this server does no heavy work** and no worker is ready. Start the worker, or choose another value. |
| The **This server** card says **Cannot start**: "axis-worker is not installed beside axisd" | Axis looks for `axis-worker` in the folder that holds `axisd`. The image has both. In an installation of your own, install them side by side. |
| The **This server** card says **Cannot start**: "Axis listens on ... only" | Its own worker reaches Axis over loopback. Set `AXIS_LISTEN_HOST` to `0.0.0.0` or `127.0.0.1`. |
| The **This server** card says "Stopped by itself" and **Needs attention** says it cannot run | It stopped three times before it registered. The lines that start with "this server's worker:" in Axis's log say why, for example a data directory it cannot write. Axis keeps starting it again, at most every 5 minutes. |
| **Needs attention** says "This server's own worker has not registered 2 minutes after Axis started it" | It runs but cannot reach Axis at the address the notice names, and keeps trying. The lines that start with "this server's worker:" in Axis's log say why. |
| The **This server** card says **Waiting** | Conversion work waits after a start. Select **Resume conversion work** on the Conversions page. |
| The **This server** card is **Paused**: "killed: often for memory" | The kernel killed its ffmpeg, most often at the container's memory limit. Raise the limit, then select **Resume this worker**. |
| A conversion waits, and its page says "This server's own worker is off" | Turn **Convert on this server** on, or attach a worker. |
| A conversion fails with "the encoder was stopped: its output would have been larger than the source", and the worker's log says "Update the daemon first, then its workers" | The worker is of a newer release than Axis. It reports such a file as a failure, as workers of the earlier release did. Update Axis, and then the worker: Axis then skips such a file, saying why ([When a file would not have been smaller](10-convert-a-whole-library.md#when-a-file-would-not-have-been-smaller)). |
| Check 5 rejects a file whose copied track is damaged in the original too, and the worker's log says "the daemon does not read the second look" and "Update the daemon first, then its workers" | The worker is of a newer release than Axis. It reported the checks as workers of the earlier release did, so check 5 rejects the file as it did then. Update Axis, and then the worker. A worker of an earlier release with this version of Axis makes no second look either: update it too ([When a track is already damaged in the original](10-convert-a-whole-library.md#when-a-track-is-already-damaged-in-the-original)). |
| Check 6 passes, saying "each track's start and own length not measured (a worker of an earlier release), so this pass counts as one by version 2 of the checks' rules" | The worker that measured the checks is of an earlier release. It does not measure where each track starts and how long it lasts, so check 6 compared only the streams' lengths and the picture's packets, as it did before. A replacement is put in place as before; a trial does not count toward proving its version. Update the worker, or set **Where converted files are checked** to **On this server** ([When a track starts or ends elsewhere](10-convert-a-whole-library.md#when-a-track-starts-or-ends-elsewhere)). |
| The worker's log says "the daemon does not read each track's start and length" and "Update the daemon first, then its workers" | The worker is of a newer release than Axis: Axis answered that it does not know those figures. The worker reported the checks without them, as workers of the earlier release did, and Axis judged check 6 as it did then. Update Axis, and then the worker. |
| The worker's log says "the daemon read the checks' measurements and refused them" | Axis knows the figures the worker sent and found that they do not fit the file. The worker does not send them again without some of them. When the job's lease runs out, Axis tries the job again, and fails it after its last attempt; the original is kept. Look at the reason in the log line before it, and report it if the worker and Axis are of the same version ([Report a problem](REPORTING.md)). |
| A worker speaks another protocol | Run the worker image of the same version as Axis. The guide's text names that image. |
| **Sandbox of its ffmpeg** says a required layer is missing | The worker's kernel has no Landlock, or its container runtime refuses the Landlock calls. The card and the worker's log say which. See [The helper programs' sandbox](../deploy/README.md#the-helper-programs-sandbox). With `enforce`, the worker converts nothing until it is fixed. |
| A GPU encoder that worked is now not usable, and the reason names a file or device | The sandbox may keep the driver from something it needs. Set `AXIS_WORKER_SANDBOX=off` on that worker and restart it: if the encoder is usable again, the sandbox was the cause. Report what the driver needed, and set the worker back. |
| The worker stops after "the threads of 2 jobs ... do not end" | A mount hangs. Mount it again on the worker's machine and restart the worker. The jobs it gave up are tried again under new file names, so the files they left in the work area do not block them. Axis removes those leftovers after the time **Remove work-area leftovers after** sets. |

## Verified

- The guide's pages are tested with a worker played through the worker
  API: nothing is created before step 4, the token is on that page only,
  and the last page shows a disk as proved only after the worker reports
  it.
- The generated text is tested for every container tool, encoder and kind
  of mount: it never holds a token, it always has the hardening options,
  and it lists exactly the sshfs and SMB disks as the ones without file
  identities. Checked by hand: a Compose front end accepts a generated
  Compose file, and Quadlet's generator accepts a generated Quadlet file
  in a dry run.
- Run for real, through sshfs, on a desktop with rootless Podman and an
  NVIDIA GPU, with the example's script that the Podman text follows: the
  worker registered over https, measured `hevc_nvenc` as usable, and proved
  a disk by its marker through the mount.
- Not run for real: the generated text itself on a second machine, Docker
  and Docker Compose in any form, an Intel or AMD GPU, a CPU-only worker in
  a container, and an ARM board.
- An encode through a network mount had not succeeded before the change
  `add-remote-worker-mounts`. After it, trial conversions of real movies,
  encoded by the desktop's GPU through the sshfs mount, passed all ten
  checks.
- Checks on a worker (the two worker choices) are built and tested with
  a real `axis-worker` on generated clips. They have also run on a worker
  through the real sshfs mount, in a trial. Their cost on a small server
  has not been measured.
- The worker's stop of an encode whose output would not have been smaller
  (at the size of the file) is tested with a real `axis-worker` and a
  stand-in for ffmpeg, as is its report to a daemon of the earlier release. No real
  encode has been stopped this way.
- Check 5's second look at copied tracks on a worker is tested with a real
  `axis-worker` on a generated clip whose sound track is damaged. The
  worker's report without it, to a daemon of the earlier release, is not
  tested with such a daemon.
- Check 6's measure of each track's start and length on a worker is tested
  with the worker's measurement code on generated clips, a copied sound
  track moved by 100 ms among them, and with the figures left out, as a
  worker of an earlier release reports. A real `axis-worker` is tested
  against a stand-in that answers as a daemon of the earlier release does,
  and against one that refuses the figures as this release does. A real
  daemon of the earlier release is not tested.
- The worker survives its server or mount going away. A real crash found
  this, and a stand-in for a dead mount reproduces it in the tests.
- `ffmpeg_threads` and `decode_on_gpu` are tested with a real `axis-worker`
  and a stand-in for ffmpeg: the commands it is given, and the second run
  with the processor decoding when the first one fails. No GPU has decoded
  a file for Axis yet, with NVIDIA's decoder or with VA-API. That ffmpeg
  falls back to the processor for a codec or profile the GPU does not take
  comes from ffmpeg's documentation and code, and was not tried.
- **Order of encoder families** is tested on the plans and on the checks'
  plan made again. A conversion run with it has not run on real hardware.
- The queue records no real run with NFS or SMB. Only sshfs ran.
- The sandbox of ffmpeg and ffprobe is tested on Linux 7.2 (Landlock 10),
  outside a container, with every test that encodes in software, and with
  the NVENC and VA-API test encodes of `make check-hwenc` (an NVIDIA GPU and
  an Intel one), enforced. No worker in a container has run it.
- This server's own worker is tested with the real `axis-worker` on a
  generated clip: a trial with no other worker, the settings that turn it
  off, the hold after a start, starting again after it is killed or once its
  job ends, a pause that its restarts keep, a missing program, the
  preference for a worker you attached, and its token kept out of its
  command line, its environment, the logs and every proxy. With the real
  `axisd`: stopped during a job, and killed. It has not run in a container,
  with a GPU, or on a real library.
