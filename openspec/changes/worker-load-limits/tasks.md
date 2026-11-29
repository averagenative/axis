# Tasks

## 1. The order of encoder families

- [x] 1.1 `AxisConvertOptions.family_order` and `n_family_order`; the builder refuses an order not of the table (`options`)
- [x] 1.2 `axis_convert_families_in_order()`: the named families of the profile in the setting's order, then the others in the profile's; `axis_convert_plan_choose()` tries them in that order, each refusal at the family's place in the profile's list
- [x] 1.3 `axis_convert_family_order_parse()`: names separated by commas or spaces, any case; a reason for a name that is not a family or a family named twice, by its place, never quoting it
- [x] 1.4 The setting `convert.encoder_order`, **Order of encoder families**, empty by default, with its check; `axis_conversion_options()` reads it
- [x] 1.5 Check 3: `axis_conversion_options_recorded()` puts the recorded encoder's family first
- [x] 1.6 Tests: no order is the profile's (and the plan of choosing without options), a profile's own order kept, hardware first honoured, one that cannot passed over, a part of an order, a family the profile does not list never tried, the parser's words and reasons, an order not of the table refused (`tests/test-convert-plan.c`, `/convert/plan/family-order`)
- [x] 1.7 Tests: the declaration accepted with its default, the check's messages naming the setting and the place, a refused value not stored; the plan made again with the recorded family whatever the order is now (`tests/test-conversion-options.c`)

## 2. A machine's load options

- [x] 2.1 `axis_convert_args_limit()`: `-filter_threads N`, `-threads N` and `-hwaccel cuda|vaapi` after the global options and VA-API's device; x265's `pools` and x264's `-threads:0` as the builder writes them, the smaller kept; the vector itself with no limit; its result checked against the grammar
- [x] 2.2 `axis_convert_args_limited_valid()`: the load options in their place, order and range, the GPU only for its own encoder, the rest by `axis_convert_args_valid()`
- [x] 2.3 Tests: nothing limited is the builder's vector for every target and family; the threads, and without the load options the builder's vector with those threads; the smaller number kept; out of range refused; the GPU for NVENC and VA-API only; the grammar's refusals; a vector with load options given none (`tests/test-convert-plan.c`, `/convert/plan/limits/*`)
- [x] 2.4 The fuzz target: a plan's vector limited stays in the grammar, is the plan's with nothing limited, has the GPU only for a hardware encoder; a changed vector the grammar accepts takes limits; the load options read as ffmpeg reads them are safe (`tests/fuzz/fuzz-convert-plan.c`)

## 3. The worker

- [x] 3.1 `ffmpeg_threads` and `decode_on_gpu` in the file and the environment, refused out of range, in the log line of the configuration
- [x] 3.2 A conversion runs its vector with the load options; the checks measured on the worker use `ffmpeg_threads`
- [x] 3.3 An encoder that exits with an error status while the GPU decodes: the same conversion again, the processor decoding, the output emptied and the source's offset at 0, with the job's whole time limit; not after a crash, a limit, a time-out or a stop
- [x] 3.4 Tests with real `axis-worker` processes, a stand-in daemon and a stand-in ffmpeg: the values refused; nothing configured runs the daemon's vector; the threads; the GPU decoding; its failure converted again on the processor with the second run's output; both failing; a crash not run again (`tests/test-worker-load.c`)

## 4. Documents

- [x] 4.1 `docs/11-run-conversions-on-a-worker.md`: the two options and the order, how to use them, what is not run
- [x] 4.2 `deploy/README.md`, `deploy/examples/remote-worker/README.md`, `data/axis-worker.conf.example`
- [x] 4.3 `openspec/project.md`: item 12 built, the roadmap, the known limits
- [x] 4.4 The spec deltas for `conversion-arguments`, `worker-protocol` and `conversion-execution`

## 5. Verification

- [x] 5.1 `test-convert-plan`, `test-conversion-options`, `test-worker-load`, `test-worker-stuck`, `test-worker-hung` and `test-conversion-runs` (against the database) under the sanitizers; the fuzz target built with clang and run for 45 seconds; `make check-made-up check-portal-review`
- [ ] 5.2 Not done here: the four gates (another process was encoding on the machine), and `test-conversion`, `test-convert-real`, `test-convert-caps` and the other tests that encode
- [ ] 5.3 Not done: a GPU decode of a real file with NVDEC or VA-API, an HDR10 source among them, and a fallback caused by a real device that is missing
