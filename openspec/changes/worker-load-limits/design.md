# Design

## Where each knob lives

| Knob | Where it is set | Default |
| --- | --- | --- |
| `ffmpeg_threads` | the worker's configuration file, or `AXIS_WORKER_FFMPEG_THREADS` | unset: ffmpeg's own choice |
| `decode_on_gpu` | the worker's configuration file, or `AXIS_WORKER_DECODE_ON_GPU` | off |
| **Order of encoder families** (`convert.encoder_order`) | **Settings**, the Conversions card | empty: each profile's own order |

The daemon never encodes. Every encode runs on a worker, and workers differ: a desktop with a GPU, a small board, a container beside the daemon. How many threads a machine can spare and whether its GPU decodes are facts of that machine, like which encoder families it runs (`encoder_families`), so they are the worker's options. A server setting would give every worker one machine's numbers.

The worker applies them to the vector it is given, so they need nothing of the daemon. The worker protocol gets no new member (a new member is a new protocol version, which both sides must take at once), the database no column, and there is no migration. The daemon's plan, the vector it records with the conversion, and check 3's comparison of that vector with the plan made again stay as they are. The recorded vector is the one the daemon gave, which the worker ran with its load options added.

The order of encoder families is a server setting because the daemon chooses the family when it makes the plan, at the moment a worker takes the work, from the profile and that worker's measured encoders. An order kept by each worker would need the protocol to carry it. It is not needed per machine either: which families a machine runs is the worker's already, and with "nvenc, vaapi, software" each worker uses its GPU where it has one and its processor where it does not.

## The load options

`axis_convert_args_limit()` (`axis-convert-plan.c`, beside the builder) takes a vector the builder made and the machine's limits, and puts the load options in one place, after the global options and VA-API's device:

```
-nostdin -hide_banner -loglevel error -nostats -progress pipe:1
[-vaapi_device DEVICE]
[-filter_threads N] [-threads N] [-hwaccel cuda|vaapi]
-protocol_whitelist fd -format_whitelist LIST -fd 3 -i fd:
...
```

- `-filter_threads N` is a global option: the threads of each simple filter graph (the plan's `setparams`, a format conversion, VA-API's upload). `-threads N` before the input sets its decoders' threads. These are the options and the places the server's checks have used since `convert.check_threads`, with ffmpeg 7.1 and 8.1.
- A software encoder's threads go where the builder writes `AxisConvertOptions.threads`: x265's `pools=N` just before `log-level=error` in `-x265-params:0`, and x264's `-threads:0 N` after its parameters. Where the vector has a number already, the smaller stays. So the vector without its load options is the builder's with that many threads; a test compares the two for every family.
- Each of the three parts gets at most N, so an encode can still keep about three times N threads busy at its peak. The option caps each part, not the machine. The hard cap is the container's CPU limit (`cpus:` in Compose, `resources.limits.cpu` in Kubernetes, `--cpus` with Podman), which the remote worker example sets.
- With no limit the result is the vector itself, argument for argument.

`axis_convert_args_limited_valid()` (`axis-convert-check.c`, apart from the code that writes them) reads the load options: each at most once, in that order, numbers from 1 to 64, `-hwaccel cuda` only with an NVENC encoder, `-hwaccel vaapi` only with a VA-API encoder and its device. It checks the rest with `axis_convert_args_valid()`. The limit function checks its own result with it, as the builder checks its own. The worker still checks the daemon's vector with `axis_convert_args_valid()` alone, which knows no load options. So a daemon cannot make a worker decode on its GPU, and a vector that arrives with load options is refused before anything runs.

## Decoding on the GPU

When `decode_on_gpu` is on and the vector's encoder is a hardware one, the worker adds `-hwaccel cuda` (NVENC) or `-hwaccel vaapi` (VA-API). It adds no `-hwaccel_output_format`, so the decoded frames come back to memory, and the plan's filters work on them as on frames the processor decoded: `setparams`, then NVENC's `-pix_fmt`, or VA-API's `format` and `hwupload`. That costs a copy of each frame each way, little against a decode. Keeping the frames on the GPU would need other filters for each family, and so another plan; it is not done.

For VA-API, ffmpeg decodes on the device the plan already names (`-vaapi_device`): with one VA-API device, `-hwaccel vaapi` takes it. A software encoder's vector is not given GPU decoding, because which GPU to use would be a guess.

Which sources the GPU decodes is ffmpeg's decision, file by file, and Axis keeps no list of its own. Believed, from ffmpeg's code and documentation, and not run here: libavcodec offers a hardware format only for a codec and profile its hardware decoder handles (H.264 only at 8 bits, for example), and the hardware decoder's setup asks the device whether it takes the stream's profile, size and depth. When either says no, the stream is decoded on the processor and the encode goes on. The plan already refuses what most often troubles a hardware decoder: interlaced or possibly interlaced pictures, chroma other than 4:2:0, and more than 12 bits.

What remains is a decode that fails: no device in the container, a driver or an ffmpeg build without CUDA, an error midway. ffmpeg then exits with an error status, and the worker:

1. logs what ffmpeg said ("the encoder failed while decoding on the GPU: ...; converting again, decoding on the processor") and says so in the job's progress;
2. makes the same vector with the same threads and without `-hwaccel`;
3. empties the output (`ftruncate`, offset 0) and sets the source's offset back to 0, because ffmpeg reads and writes descriptors it shares with the worker;
4. runs the encoder again, with the job's whole time limit, and goes on with what that run gives: a success is reported, and a failure fails the conversion as any encoder failure does.

Only an exit with an error status is run again. A crash (a signal nobody sent) pauses the worker, as before: a decoder or a driver that crashes is a reason for a person to look, not to run more work. The size limit (an output larger than the source), the CPU time limit, a time-out and a stop are not the decoder's doing, and are not run again either.

A GPU decode that succeeds with a wrong picture is the checks' to find. They judge the output against the plan as they judge every output: its streams; its picture's size, depth, colour and HDR10 values in the bitstream; a decode of the whole; its length; the copied tracks; and a picture comparison with the original. None of them changes. For an HDR10 source, the static values are read by the decoder's own code, the same with or without the GPU, and copied with each frame when it comes back to memory (believed, not run). Check 4 compares them exactly, as it does for every NVENC or VA-API encode, whose values are only passed on.

## The order of encoder families

The setting is text: family names separated by commas or spaces, in any case. `axis_convert_family_order_parse()` reads it. The setting's check refuses a name that is not a family, and a family named twice, with a reason that gives the place of the name and never the name itself, because a setting's message holds no value. Empty is no order.

`AxisConvertOptions` carries the order (`family_order`, `n_family_order`), and `axis_convert_plan_choose()` tries the profile's families in the order of `axis_convert_families_in_order()`: those the setting names, in its order, then the others in the profile's. A family the setting names and the profile does not list is never tried. The profile decides which families may be used (its revision was proven with them), the worker which it runs, and the setting only which is tried first. With no order the choice is the same as before, for every profile, built-in or not. The refusal of each family tried stays at the family's place in the profile's list.

The estimates do not follow the setting. They assume the encoder of **Encoder the video estimates assume** (`estimate.encoder`), as before, and the setting's help says so.

## Check 3

Check 3 must make again the plan the worker was given (`A plan judged by what it was made from`). The order is read when a worker takes the work, and can change before the checks. The order is not recorded, but the encoder the worker was given is (`conversion.encoder`). `axis_conversion_options_recorded()` puts that encoder's family first, so the plan made again from the recorded capabilities, preset and threads is the same plan: the builder is pure, and that family made it. A conversion whose encoder is not recorded, or is not one Axis knows, gets the profile's order, as before. No column and no migration.

## What was left out

- The Workers page does not show a worker's load limits, because the daemon is not told them; telling it would be a new member of the protocol. The worker writes them in its log at start, with the rest of its configuration.
- The attach guide does not offer them. They are added by hand to the text it gives, as an environment variable.
- GPU decoding for a software encoder, and frames kept on the GPU between the decoder and the encoder.
- A hard cap on the machine (CPU affinity): the container's CPU limit does that.
- The sample measurement keeps its own four encoder threads, and the capability measurement its two.
