/*
 * axis-worker-config.h - axis-worker's configuration: a file and the
 * environment
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   [worker]
 *   url                    the daemon, http[s]://host[:port][/prefix]   (required)
 *   token_file             a file holding the worker's token            (one of these
 *   token                  the token itself (discouraged)                 three, or the
 *   token_fd               a descriptor this process inherited, read     environment's)
 *                          once to its end and closed (3 or more): how
 *                          axisd gives the worker it starts itself its
 *                          token (api/axis-worker-builtin.h)
 *   ca_file                certificates to trust instead of the system's
 *   allow_insecure_http    true: plain http to an address that is not
 *                          loopback (the token then crosses the network
 *                          in clear; warned at every start)
 *   request_timeout        seconds, 1..300 (default 30)
 *   scratch                where encoders may write (default
 *                          $TMPDIR/axis-worker-<uid>); private, made if
 *                          missing, never on a volume
 *   state                  where the capability measurement and the
 *                          health file are kept (default
 *                          $TMPDIR/axis-worker-state-<uid>); private
 *   volumes                the directories where volumes are mounted here
 *                          (';'-separated in the file)
 *   volumes_without_file_identity
 *                          those of the volume paths (written as there)
 *                          that this machine sees through a network mount
 *                          that does not keep file identities: inode
 *                          numbers and sub-second times that are not the
 *                          server's (sshfs, SMB/CIFS; NFS keeps them).  A
 *                          source there is checked by its size, its time to
 *                          the second and samples of its content, not by
 *                          its inode and nanoseconds.  Default: none, every
 *                          volume checked strictly
 *   max_jobs               1..16 (default 1)
 *   encoder_families       which encoders may be run: software, nvenc,
 *                          vaapi (default all three)
 *   encode_memory          1..256: the address space, in GiB, each ffmpeg
 *                          that encodes or samples may take (default 8).
 *                          A 4K encode with x265 on many threads can need
 *                          more than the default
 *   ffmpeg_threads         1..64: at most this many threads for each of
 *                          ffmpeg's decoder, its filters and a software
 *                          encoder, in conversions and in the checks
 *                          measured here (default 0: ffmpeg's own choice,
 *                          about one per processor each)
 *   decode_on_gpu          true: a conversion with a hardware encoder
 *                          decodes the source on that GPU too, and is run
 *                          again decoding on the processor when that fails
 *                          (default false)
 *   ffmpeg, ffprobe        the programs (absolute paths; in the file, a
 *                          ';'-separated command whose first word is the
 *                          program); default: found on PATH at start
 *   volume_check_interval  seconds between proofs of the volumes, 0.05..3600
 *                          (default 60)
 *   log_level              debug, info, warning, error
 *   sandbox                the sandbox of ffmpeg and ffprobe
 *                          (probe/axis-sandbox.h): best_effort (the
 *                          default: every layer this machine offers),
 *                          enforce (no encode without the required
 *                          layers), off
 *   built_in               true: this is the worker axisd starts itself
 *                          (api/axis-worker-builtin.h sets it), which
 *                          axisd restarts by itself: its words say that
 *                          only a Resume ends a pause after an encoder
 *                          crash (default false)
 *
 * Environment overrides, applied after the file: AXIS_WORKER_URL,
 * AXIS_WORKER_TOKEN, AXIS_WORKER_TOKEN_FILE, AXIS_WORKER_TOKEN_FD,
 * AXIS_WORKER_CA_FILE, AXIS_WORKER_ALLOW_INSECURE_HTTP,
 * AXIS_WORKER_REQUEST_TIMEOUT,
 * AXIS_WORKER_SCRATCH, AXIS_WORKER_STATE, AXIS_WORKER_VOLUMES
 * (','-separated), AXIS_WORKER_VOLUMES_WITHOUT_FILE_IDENTITY
 * (','-separated), AXIS_WORKER_MAX_JOBS, AXIS_WORKER_ENCODER_FAMILIES,
 * AXIS_WORKER_FFMPEG_THREADS, AXIS_WORKER_DECODE_ON_GPU,
 * AXIS_WORKER_FFMPEG, AXIS_WORKER_FFPROBE, AXIS_WORKER_VOLUME_CHECK_INTERVAL,
 * AXIS_WORKER_LOG_LEVEL, AXIS_WORKER_SANDBOX, AXIS_WORKER_BUILT_IN.
 *
 * The token comes from exactly one of AXIS_WORKER_TOKEN,
 * AXIS_WORKER_TOKEN_FILE, AXIS_WORKER_TOKEN_FD, token, token_file and
 * token_fd (more than one is an error, which names them).  It is never
 * read from the command line, and no message ever contains it, or anything
 * of the configuration file's text (a line the key-file reader cannot read
 * is reported by number).
 *
 * The configuration is refused, and the worker does not start, when the
 * URL is plain http to an address that is not loopback (127.0.0.0/8, ::1,
 * localhost) and allow_insecure_http is not true.
 */

#ifndef AXIS_WORKER_CONFIG_H
#define AXIS_WORKER_CONFIG_H

#include <glib.h>

#include "core/axis-log.h"
#include "probe/axis-sandbox.h"

G_BEGIN_DECLS

/* encode_memory (AXIS_WORKER_ENCODE_MEMORY), in GiB. */
#define AXIS_WORKER_ENCODE_MEMORY_DEFAULT 8
#define AXIS_WORKER_ENCODE_MEMORY_MAX     256

#define AXIS_WORKER_CONFIG_MAX_FILE_SIZE (64 * 1024)
#define AXIS_WORKER_CONFIG_MAX_VOLUMES   64

typedef struct
{
	gchar        *url;			/* base, no trailing slash */
	gboolean      https;
	gchar        *host;
	gboolean      loopback;
	gchar        *token;		/* secret: wiped when freed */
	gchar        *ca_file;
	gboolean      allow_insecure_http;
	guint         request_timeout_ms;
	gchar        *scratch;
	gchar        *state;
	gchar       **volumes;
	gchar       **no_identity;		/* of @volumes: seen through a mount without file identities */
	guint         max_jobs;
	guint         skip_families;	/* AXIS_CONVERT_FAMILY_BIT of the families not allowed */
	guint         ffmpeg_threads;	/* 0: ffmpeg's own choice */
	guint         encode_memory_gib;	/* RLIMIT_AS of an encode or a sample, in GiB */
	gboolean      decode_on_gpu;
	gchar       **ffmpeg;
	gchar       **ffprobe;
	guint            volume_check_ms;
	AxisLogLevel     log_level;
	AxisSandboxMode  sandbox;
	gboolean         built_in;
} AxisWorkerConfig;

void
axis_worker_config_free(AxisWorkerConfig *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisWorkerConfig, axis_worker_config_free)

/**
 * axis_worker_config_load:
 * @path: (nullable): the configuration file
 * @envp: the environment
 * @need_token: whether a token is required (not for --healthcheck)
 *
 * Reads, checks and completes the configuration (defaults, the programs
 * found on PATH, the scratch and state directories made private).
 *
 * Returns: (transfer full) (nullable): the configuration, or %NULL and an
 *   error that says what is wrong without quoting any secret
 */
AxisWorkerConfig *
axis_worker_config_load(
	const gchar  *path,
	gchar       **envp,
	gboolean      need_token,
	GError      **error
);

/* Whether @host names this machine's loopback (an IP literal of
 * 127.0.0.0/8 or ::1, or "localhost"). */
gboolean
axis_worker_host_is_loopback(const gchar *host);

/* A one-line summary for the log, without the token. */
gchar *
axis_worker_config_describe(const AxisWorkerConfig *self);

/* Whether the volume path @path is seen through a mount that keeps file
 * identities (it is not listed in volumes_without_file_identity). */
gboolean
axis_worker_config_keeps_identity(
	const AxisWorkerConfig *self,
	const gchar            *path
);

G_END_DECLS

#endif /* AXIS_WORKER_CONFIG_H */
