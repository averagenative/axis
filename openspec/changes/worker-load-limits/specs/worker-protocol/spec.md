## ADDED Requirements

### Requirement: A worker's load limits
A worker SHALL take `ffmpeg_threads` (1 to 64; unset by default, which leaves ffmpeg its own choice) and `decode_on_gpu` (off by default) from its configuration file or its environment, SHALL refuse to start with another value, and SHALL write both in its log at start. With `ffmpeg_threads` it SHALL give its conversions' decoder, filters and software encoder, and the decoders and filters of the checks it measures, at most that many threads each. With `decode_on_gpu`, a conversion with a hardware encoder SHALL decode the source on that encoder's GPU. When the encoder exits with an error status while the GPU decodes, the worker SHALL run the same conversion again from the start with the processor decoding, into its output emptied, in the same job, and report what that run gives. It SHALL NOT run a conversion again after a crash, which pauses the worker as before, nor after the size or CPU limit, a time-out or a stop. With neither option set, the encoder SHALL be given the vector the daemon sent, argument for argument.

#### Scenario: Nothing configured
- **WHEN** a worker without either option converts a file
- **THEN** its encoder is given the daemon's vector, argument for argument

#### Scenario: The threads
- **WHEN** a worker with `ffmpeg_threads = 3` converts a file with x265
- **THEN** its encoder is given `-filter_threads 3 -threads 3` before the input and `pools=3` in x265's parameters, and nothing else of the vector changes

#### Scenario: Decoding on the GPU
- **WHEN** a worker with `decode_on_gpu` converts a file with hevc_nvenc
- **THEN** its encoder is given `-hwaccel cuda` before the input

#### Scenario: The GPU cannot decode the file
- **WHEN** the encoder exits with an error status while the GPU decodes
- **THEN** the worker says so in its log, runs the same vector without `-hwaccel` into the output emptied, and reports the output of that run

#### Scenario: The processor cannot either
- **WHEN** the run with the processor decoding fails too
- **THEN** the conversion fails with what that run said, and its output is removed

#### Scenario: A crash while the GPU decodes
- **WHEN** the encoder crashes while the GPU decodes
- **THEN** it is not run again, and the worker is paused as after any crash of its encoder

#### Scenario: Their values
- **WHEN** `ffmpeg_threads` is 65 or not a number, or `decode_on_gpu` is neither true nor false, in the file or the environment
- **THEN** the worker does not start, and says which setting is wrong
