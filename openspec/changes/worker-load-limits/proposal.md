# Worker load limits

## Why

An encode can take every processor of the machine that runs it. With a hardware encoder, ffmpeg still decodes the source on the processor, with about one decoder thread per processor and as many for the filters, and a software encoder takes as many again. On a weak or unstable machine that load is the problem: a server that locked up three times did so each time under such a decode on all of its cores. A worker could not be told to use fewer threads or to decode on its GPU (a known limit under "Workers"; item 12 of the 1.0 list).

Which encoder family a conversion uses was fixed by the profile. Every built-in profile tries software first, so a worker that may run software and NVENC always ran software, and the guide tells a worker with a GPU to leave the software encoders out. Changing the order meant a new version of every profile, and new trials.

## What changes

- `axis-worker` gains two options:
  - `ffmpeg_threads` (`AXIS_WORKER_FFMPEG_THREADS`): 1 to 64; by default unset, which leaves ffmpeg its own choice. Each of ffmpeg's decoder, its filters and a software encoder gets at most that many threads in the worker's conversions (`-threads N` for the input, `-filter_threads N`, x265's `pools=N`, x264's `-threads:0 N`), and so do the decoders and filters of the checks the worker measures.
  - `decode_on_gpu` (`AXIS_WORKER_DECODE_ON_GPU`): off by default. A conversion with a hardware encoder decodes the source on that GPU too: `-hwaccel cuda` for NVENC, `-hwaccel vaapi` on the plan's device for VA-API. ffmpeg decodes a stream on the processor when the GPU's decoder does not take its codec or profile. When the encoder fails while the GPU decodes, the worker runs the conversion again from the start with the processor decoding, into the same output emptied, in the same job. A crash, the size or CPU limit, a time-out or a stop is not run again.
- A setting, **Order of encoder families** (`convert.encoder_order`): the families a conversion tries first, in order, among those the profile allows and the worker runs. Empty by default, which is each profile's own order, as before. A name that is not a family, or a family named twice, is refused.
- Check 3 makes the plan again with the family of the encoder the worker was given tried first, so an order changed between the encode and the checks makes no difference.

Nothing else changes. With neither option set, a worker runs the vector the daemon sent, argument for argument. The plan (what the output must be), the checks that judge a converted file, the quality settings and the worker protocol (version 3) stay the same. There is no migration.

## Impact

- Capabilities: `conversion-arguments` (the order of families, a machine's load options), `worker-protocol` (a worker's load limits), `conversion-execution` (a plan judged by what it was made from).
- Code: `src/transcode/axis-convert.h`, `axis-convert-plan.c`, `axis-convert-check.c`, `axis-convert-encoder.c`, `axis-conversion.c`, `axis-conversion.h`, `axis-conversion-private.h`, `axis-conversion-gates.c`; `clients/worker/axis-worker-config.c` and `.h`, `axis-worker-private.h`, `axis-worker-run.c`, `axis-worker-work.c`.
- Tests: `tests/test-convert-plan.c`, `tests/test-conversion-options.c` (new), `tests/test-worker-load.c` (new), `tests/fuzz/fuzz-convert-plan.c`.
- Documents: `docs/11-run-conversions-on-a-worker.md`, `deploy/README.md`, `deploy/examples/remote-worker/README.md`, `data/axis-worker.conf.example`, `openspec/project.md`.
- Not run: no GPU decoded anything. The GPU decoding and its fallback ran with a stand-in for ffmpeg only.
