# Makefile - axis
# SPDX-License-Identifier: AGPL-3.0-or-later
#
#   make                 build axisd (release)
#   make DEBUG=1         debug build
#   make check           build and run all tests under ASAN + UBSAN, check
#                        that the tree holds made-up values only, and
#                        compile the fuzz targets when clang is installed
#   make check TEST_SHARD=2/4
#                        only the test programs of shard 2 of 4, under ASAN +
#                        UBSAN (the checks on GitHub run each shard on a
#                        machine of its own)
#   make check-without-tests
#                        everything make check does except the test programs
#   make test            build and run all tests with the current flags
#   make test-build      build them, and run nothing
#   make check-made-up  only the made-up values check (python3, no network;
#                        tests/tools/check-made-up.py)
#   make check-migration-order  only the check that the migrations reach main
#                        in the order of their names (python3, no network)
#   make api-docs        the API reference under docs/api/, from the operation table
#   make new-migration NAME=name  a new migration, named by the UTC time
#   make check-book-markup  only the check that a book's pages place no raw
#                        markup (python3; tests/tools/check-book-markup.py)
#   make check-documents
#                        only the checks that read the documents and build
#                        nothing (all that the checks on GitHub run of make
#                        check for a change of documents alone)
#   make check-scale     the Library pages' queries on a generated index of
#                        two million files (minutes; not part of make check)
#   make check-jellyfin  start a real Jellyfin in a container (pinned by
#                        digest, no route out), make clients play on it, run
#                        the daemon's collection against it and assert what
#                        was recorded (minutes; needs podman or docker and
#                        ffmpeg; not part of make check)
#   make check-navidrome start a real Navidrome in a container (no route
#                        out), tell it of a new album's folder as the daemon
#                        does and assert that it lists the album (minutes;
#                        needs podman or docker and ffmpeg; not part of make
#                        check; written, not yet run: the image is not pinned)
#   make check-slskd     start a real slskd in a container that cannot reach
#                        the Soulseek network (no route out, no account), of
#                        each pinned version, and check what Axis assumes of
#                        its answers (a few minutes; needs rootless podman and
#                        curl; not part of make check)
#   make fuzz            run every fuzz target for FUZZ_SECONDS (default 20)
#   make release        hardened build in build/<cc>-release-hardened:
#                        axisd (stripped) and axisd.debug (its symbols)
#   make install         install the release build under DESTDIR and PREFIX
#                        (default /usr/local): bin/axisd, the example
#                        configuration, and the symbols in the layout gdb
#                        looks for under PREFIX/lib/debug
#   make container       build the container image (deploy/Containerfile)
#                        with podman, else docker, for this machine's
#                        architecture; CONTAINER_IMAGE names it.  Needs a
#                        container tool and git only, not the C packages;
#                        VERSION_SUFFIX=-rc1 builds a pre-release
#   make container-arm64 ARM_BUILDER=host
#                        build the arm64 image natively on an arm64 machine
#                        over SSH (docker or podman there, no sudo) and bring
#                        it back as localhost/axis:<version>-arm64
#   make container-multiarch ARM_BUILDER=host [PUSH=1 REGISTRY=...]
#                        amd64 here, arm64 there, and a manifest list of both
#                        (podman); pushed only with PUSH=1, under the image
#                        workflow's tag policy (deploy/README.md)
#   make container-plugins  the same image with a C compiler in it, as
#                        localhost/axis:plugins: for writing plugins
#   make container-debug extract the image build's axisd.debug into
#                        build/container-debug
#   make check-container build the image and start deploy/examples/compose's
#                        settings in a throwaway project (takes minutes;
#                        needs podman; not part of make check)
#   make check-convert-container  run the real-encode conversion tests
#                        inside the image, on its ffmpeg (takes minutes:
#                        builds the image's build stage; needs podman and an
#                        image, AXIS_CONVERT_IMAGE, default localhost/axis:latest;
#                        not part of make check)
#   make check-hwenc     the real-encode conversion tests with the hardware
#                        encoders (NVENC, VA-API) too, on one-second test
#                        clips; make check leaves the GPU alone
#                        (AXIS_TEST_HWENC=nvenc or =vaapi: one family only)
#   make clean           remove build/ (and the htmx-glib build with distclean)
#   make V=1 ...         show full command lines
#
# The tests run inside tests/with-postgres.sh, which starts a throwaway
# PostgreSQL container (podman, else docker) and removes it afterwards.
# Set AXIS_TEST_DATABASE_URL to use a server of your own instead, or
# AXIS_SKIP_DB_TESTS=1 to skip the tests that need one.
#
# In parallel.  Three things run side by side, each with its own number:
#
#   make -j16 check      -j is make's own: that many compilers at once.  Give
#                        it; without it the 700 objects compile one by one.
#   TEST_JOBS=N          that many test programs at once (default: the
#                        number of processors, at most 16).  Each one's
#                        output goes to build/<cc>-<type>/test-logs/<name>.log;
#                        the terminal gets a line as each ends, with its
#                        time, then the whole log of each that failed, the
#                        ten slowest, and the names of those that failed.
#                        All of them run, whatever the others did.
#                        TEST_JOBS=1 is the run of old: one after another,
#                        output on the terminal, stopping at the first
#                        failure.
#   FUZZ_JOBS=N          the same for `make fuzz` (logs in build/fuzz/logs).
#                        A fuzz target uses one processor for FUZZ_SECONDS:
#                        more of them at once than there are processors
#                        gives each less than its time.
#
#   make -j16 check && make -j16 fuzz
#
# On 16 processors the two take about ten minutes from an empty build
# directory (nine, then one and a half with FUZZ_SECONDS=20), and six when
# the fuzz targets are compiled already.  The longest test program sets
# the time of the tests: the list of the ten slowest says which.
#
# On more than one machine: TEST_SHARD=K/N (above) splits the test programs
# into N shards of about the same time, and `make check-without-tests` is
# the rest of the gate.  `make check-shards` checks that the shards
# together run every program once.

include config.mk

.DEFAULT_GOAL := all

# Migrations, compiled into the binary as a GResource.  The resource list
# is generated from the directory listing on every build, and generating
# it is where the naming rules are enforced: YYYYMMDDHHMMSS_name.sql (the
# UTC time it was made), or NNNN_name.sql for the migrations made before
# timed names, each version once.  axis_db_migration_parse_filename()
# applies the same rules at run time.  MIGRATION_ORDER lists them in the
# order they reached main (`make check-migration-order`); `make
# new-migration NAME=...` writes a new one and adds it there.
MIGRATION_DIR    := data/migrations
MIGRATION_ORDER  := data/migration-order.txt
# The last numbered migration: its one place is the header, which the build's
# name rule and tests/tools/migration-order.py read (migration-names-by-time).
MIGRATION_MAX_NUMBERED := $(shell sed -n 's/^\#define AXIS_DB_MIGRATION_MAX_NUMBERED \([0-9][0-9]*\)$$/\1/p' src/db/axis-db-migrate.h)
ifeq ($(MIGRATION_MAX_NUMBERED),)
$(error src/db/axis-db-migrate.h has no AXIS_DB_MIGRATION_MAX_NUMBERED)
endif
MIGRATION_FILES  := $(sort $(wildcard $(MIGRATION_DIR)/*))
MIGRATION_XML    := $(OUTDIR)/axis-migrations.gresource.xml
MIGRATION_C      := $(OUTDIR)/axis-migrations-resource.c
MIGRATION_H      := $(OUTDIR)/axis-migrations-resource.h
MIGRATION_OBJECT := $(OBJDIR)/gen/axis-migrations-resource.o

# Web assets, compiled into the binary as a second GResource.  Every file
# under data/web is bundled except documentation (README.md, LICENSE*) and
# the icon generator script (icons/generate.sh).
# The resource list is generated here; generating it is where the file
# rules are enforced, as for migrations.  WEB_VERSION_H holds a hash over
# every bundled path and content: it is the version segment of the asset
# URLs, so any change to any asset changes every asset URL.
WEB_DIR       := data/web
WEB_FILES     := $(shell find $(WEB_DIR) -type f ! -name README.md ! -name 'LICENSE*' ! -name generate.sh | sort)
WEB_XML       := $(OUTDIR)/axis-web.gresource.xml
WEB_C         := $(OUTDIR)/axis-web-resource.c
WEB_H         := $(OUTDIR)/axis-web-resource.h
WEB_VERSION_H := $(OUTDIR)/axis-web-assets-version.h
WEB_OBJECT    := $(OBJDIR)/gen/axis-web-resource.o

# The site definitions Axis ships (add-builtin-torrent-indexers), compiled
# into the binary as a third GResource: data/definitions/axis-*.yml, each a
# definition in the format the engine runs (src/indexer/def/).  Generating
# the list is where their names are checked.  With them, the definitions of
# the direct sources of books that Axis ships (add-books-module, stage 6):
# data/definitions/books/axis-*.yml.
DEFINITION_DIR    := data/definitions
DEFINITION_FILES  := $(sort $(wildcard $(DEFINITION_DIR)/*.yml))
BOOK_SOURCE_FILES := $(sort $(wildcard $(DEFINITION_DIR)/books/*.yml))
DEFINITION_XML    := $(OUTDIR)/axis-definitions.gresource.xml
DEFINITION_C      := $(OUTDIR)/axis-definitions-resource.c
DEFINITION_H      := $(OUTDIR)/axis-definitions-resource.h
DEFINITION_OBJECT := $(OBJDIR)/gen/axis-definitions-resource.o

# The schema manifest (schema-check-and-key-indexes), compiled into the
# binary as a fourth GResource: what the migrations make, as the schema
# check at start reads it (src/db/axis-db-schema.h).  It is generated, never
# written by hand: `make schema-manifest` applies data/migrations to an empty
# database and writes it, and tests/test-db-schema.c fails when it is stale.
SCHEMA_MANIFEST := data/schema-manifest.txt
SCHEMA_XML      := $(OUTDIR)/axis-schema.gresource.xml
SCHEMA_C        := $(OUTDIR)/axis-schema-resource.c
SCHEMA_H        := $(OUTDIR)/axis-schema-resource.h
SCHEMA_OBJECT   := $(OBJDIR)/gen/axis-schema-resource.o

# libaxis-core.a is what axisd and axis-worker share: code that is pure,
# works through descriptors or runs ffmpeg, and has nothing of the
# database, the job queue or the web in it.  It is compiled with GLib's
# include paths only (CORE_CFLAGS), and axis-worker links nothing else of
# Axis, without libpq: a core file that reached for the database would not
# link into the worker.  A file joins it here, by name.
CORE_SOURCES := \
	$(SRCDIR)/api/axis-worker-proto.c \
	$(SRCDIR)/core/axis-crash.c \
	$(SRCDIR)/core/axis-log.c \
	$(SRCDIR)/core/axis-log-files.c \
	$(SRCDIR)/disc/axis-disc.c \
	$(SRCDIR)/disc/axis-disc-assemble.c \
	$(SRCDIR)/disc/axis-disc-ifo.c \
	$(SRCDIR)/disc/axis-disc-lang.c \
	$(SRCDIR)/library/axis-library-name.c \
	$(SRCDIR)/probe/axis-probe-describe.c \
	$(SRCDIR)/probe/axis-probe-hdr.c \
	$(SRCDIR)/probe/axis-probe-json.c \
	$(SRCDIR)/probe/axis-probe-map.c \
	$(SRCDIR)/probe/axis-probe-model.c \
	$(SRCDIR)/probe/axis-probe-run.c \
	$(SRCDIR)/probe/axis-probe-sniff.c \
	$(SRCDIR)/probe/axis-sandbox.c \
	$(SRCDIR)/storage/axis-file-check.c \
	$(SRCDIR)/storage/axis-storage-fs.c \
	$(SRCDIR)/storage/axis-storage-open.c \
	$(SRCDIR)/storage/axis-storage-path.c \
	$(SRCDIR)/storage/axis-storage-probe.c \
	$(SRCDIR)/storage/axis-volume-marker-parse.c \
	$(SRCDIR)/storage/axis-volume-marker.c \
	$(SRCDIR)/storage/axis-volume-proof.c \
	$(SRCDIR)/transcode/axis-convert-caps.c \
	$(SRCDIR)/transcode/axis-convert-check.c \
	$(SRCDIR)/transcode/axis-convert-encoder.c \
	$(SRCDIR)/transcode/axis-convert-picture.c \
	$(SRCDIR)/transcode/axis-convert-plan.c \
	$(SRCDIR)/transcode/axis-convert-progress.c \
	$(SRCDIR)/transcode/axis-estimate-target.c \
	$(SRCDIR)/transcode/axis-profile-builtin.c \
	$(SRCDIR)/transcode/axis-profile-definition.c \
	$(SRCDIR)/transcode/axis-profile-lock.c \
	$(SRCDIR)/transcode/axis-sample-args.c \
	$(SRCDIR)/transcode/axis-verify-judge.c \
	$(SRCDIR)/transcode/axis-verify-measure.c
CORE_OBJECTS := $(patsubst $(SRCDIR)/%.c,$(OBJDIR)/%.o,$(CORE_SOURCES))
CORE_STATIC  := $(OUTDIR)/libaxis-core.a

# libaxis.a holds the daemon's own code, everything else except each
# program's main.c, so the tests link exactly the objects the daemon does.
LIB_SOURCES  := $(filter-out $(SRCDIR)/axisd/% $(CORE_SOURCES),$(shell find $(SRCDIR) -name '*.c' | sort))
LIB_OBJECTS  := $(patsubst $(SRCDIR)/%.c,$(OBJDIR)/%.o,$(LIB_SOURCES))
LIB_STATIC   := $(OUTDIR)/libaxis.a

AXISD_SOURCES := $(shell find $(SRCDIR)/axisd -name '*.c' | sort)
AXISD_OBJECTS := $(patsubst $(SRCDIR)/%.c,$(OBJDIR)/%.o,$(AXISD_SOURCES))
AXISD         := $(OUTDIR)/axisd

# axis-worker: clients/worker/, compiled with GLib's and libsoup's include
# paths only (WORKER_CFLAGS) and linked with libaxis-core.a alone.
WORKER_DIR     := clients/worker
WORKER_SOURCES := $(sort $(wildcard $(WORKER_DIR)/*.c))
WORKER_OBJECTS := $(patsubst %.c,$(OBJDIR)/%.o,$(WORKER_SOURCES))
AXIS_WORKER    := $(OUTDIR)/axis-worker

# axis-portal, the request portal (add-request-portal): clients/portal/, and
# the few files of src/ it shares with the daemon.  Those are objects of
# libaxis.a too (the daemon uses them), but they are compiled without
# libpq's include paths (PORTAL_SHARED_CFLAGS), and axis-portal is linked
# with them by name and with nothing else of the daemon, without libpq: a
# file here that reached for the database would not link into the portal.
# A file joins the list here, by name.  Everything of clients/portal/ but
# main.c is libaxis-portal.a, so that the tests run the portal's own code.
PORTAL_SHARED_SOURCES := \
	$(SRCDIR)/core/axis-accept-language.c \
	$(SRCDIR)/core/axis-proxy.c \
	$(SRCDIR)/core/axis-proxy-resolver.c \
	$(SRCDIR)/core/axis-setting-units.c \
	$(SRCDIR)/web/axis-access-log.c \
	$(SRCDIR)/web/axis-login-throttle.c \
	$(SRCDIR)/web/axis-secret.c \
	$(SRCDIR)/web/axis-web-auth-input.c \
	$(SRCDIR)/web/axis-web-headers.c \
	$(SRCDIR)/web/axis-web-limits.c
PORTAL_SHARED_OBJECTS := $(patsubst $(SRCDIR)/%.c,$(OBJDIR)/%.o,$(PORTAL_SHARED_SOURCES))
PORTAL_DIR         := clients/portal
PORTAL_SOURCES     := $(sort $(wildcard $(PORTAL_DIR)/*.c))
PORTAL_OBJECTS     := $(patsubst %.c,$(OBJDIR)/%.o,$(PORTAL_SOURCES))
PORTAL_MAIN_OBJECT := $(OBJDIR)/$(PORTAL_DIR)/main.o
PORTAL_LIB_OBJECTS := $(filter-out $(PORTAL_MAIN_OBJECT),$(PORTAL_OBJECTS))
PORTAL_STATIC      := $(OUTDIR)/libaxis-portal.a
AXIS_PORTAL        := $(OUTDIR)/axis-portal

# tests/test-*.c are programs; any other tests/*.c is support code linked
# into every one of them.
TEST_SOURCES         := $(sort $(wildcard $(TESTDIR)/test-*.c))
TEST_OBJECTS         := $(patsubst $(TESTDIR)/%.c,$(OBJDIR)/tests/%.o,$(TEST_SOURCES))
TEST_BINS            := $(patsubst $(TESTDIR)/%.c,$(OUTDIR)/tests/%,$(TEST_SOURCES))
TEST_SUPPORT_SOURCES := $(filter-out $(TEST_SOURCES),$(sort $(wildcard $(TESTDIR)/*.c)))
TEST_SUPPORT_OBJECTS := $(patsubst $(TESTDIR)/%.c,$(OBJDIR)/tests/%.o,$(TEST_SUPPORT_SOURCES))

# tests/scale/test-*.c are programs too, but not part of `make test` or
# `make check`: they build a large generated index and take minutes
# (`make check-scale`).
SCALE_SOURCES        := $(sort $(wildcard $(TESTDIR)/scale/test-*.c))
SCALE_BINS           := $(patsubst $(TESTDIR)/%.c,$(OUTDIR)/tests/%,$(SCALE_SOURCES))

# tests/jellyfin/test-*.c are programs that need a real Jellyfin server
# (`make check-jellyfin`); they are not part of `make test`.
LIVE_SOURCES         := $(sort $(wildcard $(TESTDIR)/jellyfin/test-*.c))
LIVE_BINS            := $(patsubst $(TESTDIR)/%.c,$(OUTDIR)/tests/%,$(LIVE_SOURCES))

# tests/navidrome/test-*.c need a real Navidrome (`make check-navidrome`),
# and are not part of `make test` either.
NAVIDROME_LIVE_SOURCES := $(sort $(wildcard $(TESTDIR)/navidrome/test-*.c))
NAVIDROME_LIVE_BINS  := $(patsubst $(TESTDIR)/%.c,$(OUTDIR)/tests/%,$(NAVIDROME_LIVE_SOURCES))

# tests/slskd/test-*.c need a real slskd (`make check-slskd`), and are not part
# of `make test` either.
SLSKD_LIVE_SOURCES   := $(sort $(wildcard $(TESTDIR)/slskd/test-*.c))
SLSKD_LIVE_BINS      := $(patsubst $(TESTDIR)/%.c,$(OUTDIR)/tests/%,$(SLSKD_LIVE_SOURCES))

# Fuzz targets, and the parsers of outside input they are built with.
FUZZ_SOURCES     := $(sort $(wildcard $(TESTDIR)/fuzz/fuzz-*.c))
FUZZ_BINS        := $(patsubst $(TESTDIR)/fuzz/%.c,$(FUZZ_OUTDIR)/%,$(FUZZ_SOURCES))
FUZZ_LIB_SOURCES := $(SRCDIR)/db/axis-db-migrate-parse.c $(SRCDIR)/web/axis-web-path.c \
                    $(SRCDIR)/web/axis-web-preview-parse.c \
                    $(SRCDIR)/core/axis-proxy.c $(SRCDIR)/core/axis-accept-language.c $(SRCDIR)/web/axis-web-auth-input.c \
                    $(SRCDIR)/core/axis-outbound-parse.c $(SRCDIR)/core/axis-outbound.c \
                    $(SRCDIR)/web/axis-web-hub-topic.c $(SRCDIR)/core/axis-setting-units.c \
                    $(SRCDIR)/storage/axis-volume-marker-parse.c $(SRCDIR)/storage/axis-storage-path.c \
                    $(SRCDIR)/library/axis-library-name.c $(SRCDIR)/library/axis-library-kind.c \
                    $(SRCDIR)/library/axis-library-filter.c $(SRCDIR)/library/axis-analysis-name.c \
                    $(SRCDIR)/library/axis-analysis-rules.c $(SRCDIR)/library/axis-analysis-rank.c \
                    $(SRCDIR)/core/axis-size.c \
                    $(SRCDIR)/disc/axis-disc.c $(SRCDIR)/disc/axis-disc-ifo.c $(SRCDIR)/disc/axis-disc-lang.c \
                    $(SRCDIR)/disc/axis-disc-assemble.c $(SRCDIR)/transcode/axis-verify-measure.c \
                    $(SRCDIR)/probe/axis-probe-json.c $(SRCDIR)/probe/axis-probe-map.c \
                    $(SRCDIR)/probe/axis-probe-hdr.c $(SRCDIR)/probe/axis-probe-model.c \
                    $(SRCDIR)/probe/axis-probe-sniff.c \
                    $(SRCDIR)/transcode/axis-estimate-target.c $(SRCDIR)/transcode/axis-estimate-eligibility.c \
                    $(SRCDIR)/transcode/axis-estimate-model.c $(SRCDIR)/transcode/axis-estimate-total.c \
                    $(SRCDIR)/transcode/axis-profile-definition.c $(SRCDIR)/transcode/axis-profile-lock.c \
                    $(SRCDIR)/transcode/axis-profile-builtin.c \
                    $(SRCDIR)/transcode/axis-convert-encoder.c $(SRCDIR)/transcode/axis-convert-plan.c \
                    $(SRCDIR)/transcode/axis-convert-picture.c \
                    $(SRCDIR)/transcode/axis-convert-check.c $(SRCDIR)/transcode/axis-convert-progress.c \
                    $(SRCDIR)/compat/axis-compat-model.c $(SRCDIR)/compat/axis-compat-plex.c \
                    $(SRCDIR)/compat/axis-compat-jellyfin.c $(SRCDIR)/compat/axis-compat-reasons.c \
                    $(SRCDIR)/compat/axis-compat-evidence.c $(SRCDIR)/compat/axis-compat-verdict.c \
                    $(SRCDIR)/compat/axis-compat-path.c $(SRCDIR)/core/axis-http-origin.c \
                    $(SRCDIR)/core/axis-http-blank.c \
                    $(SRCDIR)/api/axis-worker-proto.c $(SRCDIR)/api/axis-portal-proto.c \
                    $(SRCDIR)/api/axis-api-read.c \
                    $(SRCDIR)/storage/axis-storage-open.c \
                    $(SRCDIR)/storage/axis-storage-fs.c $(SRCDIR)/transcode/axis-sample-args.c \
                    $(SRCDIR)/transcode/axis-verify-judge.c $(SRCDIR)/probe/axis-probe-run.c \
                    $(SRCDIR)/probe/axis-sandbox.c \
                    $(SRCDIR)/meta/axis-meta-model.c $(SRCDIR)/meta/axis-meta-image.c \
                    $(SRCDIR)/meta/axis-meta-book.c $(SRCDIR)/meta/axis-meta-openlibrary-parse.c \
                    $(SRCDIR)/meta/axis-meta-music.c $(SRCDIR)/meta/axis-meta-musicbrainz-parse.c \
                    $(SRCDIR)/meta/axis-meta-hardcover-parse.c $(SRCDIR)/meta/axis-meta-oauth-parse.c \
                    $(SRCDIR)/meta/axis-meta-tmdb-parse.c $(TESTDIR)/axis-test-meta-fixture-parse.c \
                    $(SRCDIR)/meta/axis-meta-json.c $(SRCDIR)/meta/axis-meta-tvdb-parse.c \
                    $(SRCDIR)/download/axis-download-bencode.c $(SRCDIR)/download/axis-download-model.c \
                    $(SRCDIR)/download/axis-download-path.c $(SRCDIR)/core/axis-http-cookie.c \
                    $(SRCDIR)/download/axis-download-sabnzbd-parse.c $(SRCDIR)/download/axis-download-words.c \
                    $(SRCDIR)/download/axis-download-deluge-parse.c \
                    $(SRCDIR)/download/axis-download-qbittorrent-parse.c \
                    $(SRCDIR)/download/axis-download-slskd-parse.c \
                    $(SRCDIR)/indexer/axis-indexer-model.c $(SRCDIR)/indexer/axis-indexer-prowlarr-parse.c \
                    $(SRCDIR)/indexer/axis-indexer-xml.c $(SRCDIR)/indexer/axis-indexer-newznab-parse.c \
                    $(SRCDIR)/indexer/axis-indexer-sites-parse.c $(SRCDIR)/indexer/axis-indexer-jackett-parse.c \
                    $(SRCDIR)/indexer/def/axis-def.c $(SRCDIR)/indexer/def/axis-def-engine.c \
                    $(SRCDIR)/indexer/def/axis-def-filter.c $(SRCDIR)/indexer/def/axis-def-html.c \
                    $(SRCDIR)/indexer/def/axis-def-regex.c $(SRCDIR)/indexer/def/axis-def-select.c \
                    $(SRCDIR)/indexer/def/axis-def-template.c $(SRCDIR)/indexer/def/axis-def-yaml.c \
                    $(SRCDIR)/indexer/def/axis-def-trace.c $(SRCDIR)/indexer/def/axis-def-source.c \
                    $(SRCDIR)/release/axis-release.c $(SRCDIR)/release/axis-release-tables.c \
                    $(SRCDIR)/release/axis-release-parse.c $(SRCDIR)/release/axis-release-match.c \
                    $(SRCDIR)/release/axis-release-episodes.c $(SRCDIR)/release/axis-release-after.c \
                    $(SRCDIR)/release/axis-release-book.c $(SRCDIR)/release/axis-release-music.c \
                    $(SRCDIR)/modules/music/axis-music-format.c $(SRCDIR)/modules/music/axis-music-tag.c \
                    $(SRCDIR)/modules/music/axis-music-judge.c $(SRCDIR)/modules/music/axis-music-words.c \
                    $(SRCDIR)/modules/music/axis-music-assign.c $(SRCDIR)/modules/music/axis-music-soulseek-folder.c \
                    $(SRCDIR)/modules/music/axis-music-tag-read.c $(SRCDIR)/modules/music/axis-music-tag-write.c \
                    $(SRCDIR)/quality/axis-quality-ladder.c $(SRCDIR)/quality/axis-quality-rule.c \
                    $(SRCDIR)/quality/axis-quality-profile.c $(SRCDIR)/quality/axis-quality-builtin.c \
                    $(SRCDIR)/quality/axis-quality-decide.c $(SRCDIR)/quality/axis-quality-wait.c \
                    $(SRCDIR)/import/axis-import-name.c $(SRCDIR)/import/axis-book-file.c \
                    $(SRCDIR)/import/axis-book-epub.c $(SRCDIR)/import/axis-book-zip.c $(SRCDIR)/import/axis-book-chapter.c \
                    $(SRCDIR)/import/axis-book-image.c $(SRCDIR)/import/axis-book-zip-write.c \
                    $(SRCDIR)/import/axis-book-normalise.c $(SRCDIR)/import/axis-book-shown-whole.c \
                    $(SRCDIR)/indexer/axis-indexer-xml-mend.c \
                    $(SRCDIR)/identify/axis-identify-ids.c $(SRCDIR)/identify/axis-identify-rules.c \
                    $(SRCDIR)/arr/axis-arr-parse.c \
                    $(SRCDIR)/youtube/axis-youtube-address.c $(SRCDIR)/youtube/axis-youtube-output.c \
                    $(PORTAL_DIR)/axis-portal-wire.c $(PORTAL_DIR)/axis-portal-form.c \
                    $(PORTAL_DIR)/axis-portal-view.c $(SRCDIR)/plugin/axis-plugin-text.c \
                    $(SRCDIR)/plugin/axis-plugin-loadsum.c $(SRCDIR)/web/axis-matrix-parse.c \
                    $(SRCDIR)/irc/axis-irc-line.c $(SRCDIR)/modules/books/axis-books-irc-list.c \
                    $(SRCDIR)/irc/axis-irc-text.c $(SRCDIR)/modules/books/axis-books-irc-words.c \
                    $(SRCDIR)/modules/books/axis-books-source-take.c \
                    $(SRCDIR)/mail/axis-mail-reply.c $(SRCDIR)/mail/axis-mail-address.c \
                    $(SRCDIR)/mail/axis-mail-message.c
FUZZ_HEADERS     = $(shell find $(SRCDIR) -name '*.h' | sort) $(TESTDIR)/axis-test-meta-fixture-parse.h \
                   $(sort $(wildcard $(PORTAL_DIR)/*.h)) $(sort $(wildcard $(PLUGIN_DIR)/*.c)) \
                   $(TESTDIR)/fuzz/fuzz-plugin-host.h
# Each of those parsers is compiled once, under build/fuzz/obj, and the same
# object is linked into every target.  (Compiled into each target instead,
# every parser was compiled once per target: 11 to 28 minutes on a GitHub
# runner, a third of `make check` there and most of `make fuzz`.)
FUZZ_OBJDIR      := $(FUZZ_OUTDIR)/obj
FUZZ_LIB_OBJECTS := $(patsubst %.c,$(FUZZ_OBJDIR)/%.o,$(FUZZ_LIB_SOURCES))

# Developer tools: tests/tools/*.c, one program each, built with the tests
# (so they always compile) but neither run by them nor installed.
#   build/<cc>-<type>/tests/tools/axis-release-audit FILE
TOOL_SOURCES     := $(sort $(wildcard $(TESTDIR)/tools/*.c))
TOOL_BINS        := $(patsubst $(TESTDIR)/%.c,$(OUTDIR)/tests/%,$(TOOL_SOURCES))

CRISPY_H       := $(OUTDIR)/crispy/crispy-version.h
CRISPY_OBJECTS := $(addprefix $(OBJDIR)/crispy/,interfaces/crispy-compiler.o interfaces/crispy-cache-provider.o \
	core/crispy-file-cache.o core/crispy-header-tracker-private.o)

GENERATED    := $(CRISPY_H) $(OUTDIR)/axis-version.h $(MIGRATION_H) $(WEB_H) $(WEB_VERSION_H) $(DEFINITION_H) $(SCHEMA_H)

include rules.mk

.PHONY: all
all: $(AXISD) $(AXIS_WORKER) $(AXIS_PORTAL) $(PLUGIN_BINS) $(BOOK_HELPERS)

# Plugins: Axis's own (plugins/*.c), the examples, and those the tests load.
# Each is one file that links nothing of Axis.
PLUGIN_DIR      := plugins
PLUGIN_BINS     := $(patsubst $(PLUGIN_DIR)/%.c,$(OUTDIR)/plugins/%.so,$(sort $(wildcard $(PLUGIN_DIR)/*.c)))
EXAMPLE_PLUGINS := $(patsubst examples/plugins/%.c,$(OUTDIR)/example-plugins/%.so,$(sort $(wildcard examples/plugins/*.c)))
PLUGIN_CFLAGS    = -std=gnu99 $(WARNINGS) $(CFLAGS_OPT) -g -fPIC -fno-omit-frame-pointer -fstack-protector-strong -I$(SRCDIR)/plugin/include \
	$(shell pkg-config --cflags gmodule-no-export-2.0)
PLUGIN_LDFLAGS   = -shared -Wl,-z,defs,-z,relro,-z,now,-z,noexecstack $(shell pkg-config --libs gmodule-no-export-2.0)
# The shapes of tests/plugins/test-all.c: name=number.
TEST_PLUGIN_SHAPES := plain=0 second=0 ctor-crash=1 ctor-hang=2 abi=3 size=4 nulls=5 no-symbol=6 twice=7 bad-event=8 \
	bad-default=9 depends=10 conflicts=11 wild=12 handlers=13 bad-hook=14 utf8=15 many=16 undefined=17 cycle=18 provides=0 markup=19 ctor-exit=20 dtor-hang=21 longer=22
TEST_PLUGINS := $(foreach s,$(TEST_PLUGIN_SHAPES),$(OUTDIR)/test-plugins/test-$(word 1,$(subst =, ,$(s))).so)

$(OUTDIR)/plugins/%.so: $(PLUGIN_DIR)/%.c $(SRCDIR)/plugin/include/axis-plugin.h
	@mkdir -p $(dir $@)
	$(ECHO) "  PLUGIN  $@"
	$(Q)$(CC) $(PLUGIN_CFLAGS) -o $@ $< $(PLUGIN_LDFLAGS)

$(OUTDIR)/example-plugins/%.so: examples/plugins/%.c $(SRCDIR)/plugin/include/axis-plugin.h
	@mkdir -p $(dir $@)
	$(ECHO) "  PLUGIN  $@"
	$(Q)$(CC) $(PLUGIN_CFLAGS) -o $@ $< $(PLUGIN_LDFLAGS)

# Not with -z defs: one of them has a name that nothing defines.
define TEST_PLUGIN_RULE
$(OUTDIR)/test-plugins/test-$(1).so: $(TESTDIR)/plugins/test-all.c $(SRCDIR)/plugin/include/axis-plugin.h
	@mkdir -p $$(dir $$@)
	$$(ECHO) "  PLUGIN  $$@"
	$$(Q)$$(CC) $$(PLUGIN_CFLAGS) -w -O0 -DID='"test-$(1)"' -DSHAPE=$(2) $(if $(filter provides,$(1)),-DPROVIDES) -o $$@ $$< \
		-shared $$(shell pkg-config --libs gmodule-no-export-2.0)
endef
$(foreach s,$(TEST_PLUGIN_SHAPES),$(eval $(call TEST_PLUGIN_RULE,$(word 1,$(subst =, ,$(s))),$(word 2,$(subst =, ,$(s))))))

# One that names a folder of its own to find libraries in.
TEST_PLUGINS += $(OUTDIR)/test-plugins/test-rpath.so
$(OUTDIR)/test-plugins/test-rpath.so: $(TESTDIR)/plugins/test-all.c $(SRCDIR)/plugin/include/axis-plugin.h
	@mkdir -p $(dir $@)
	$(ECHO) "  PLUGIN  $@"
	$(Q)$(CC) $(PLUGIN_CFLAGS) -w -O0 -DID='"test-rpath"' -DSHAPE=0 -o $@ $< -shared -Wl,-rpath,/opt/nowhere \
		$(shell pkg-config --libs gmodule-no-export-2.0)

# Ones that name a library to be loaded in their place or beside them.
TEST_PLUGINS += $(OUTDIR)/test-plugins/test-auxiliary.so $(OUTDIR)/test-plugins/test-filter.so
$(OUTDIR)/test-plugins/test-auxiliary.so: $(TESTDIR)/plugins/test-all.c $(SRCDIR)/plugin/include/axis-plugin.h
	@mkdir -p $(dir $@)
	$(ECHO) "  PLUGIN  $@"
	$(Q)$(CC) $(PLUGIN_CFLAGS) -w -O0 -DID='"test-auxiliary"' -DSHAPE=0 -o $@ $< -shared \
		-Wl,--auxiliary=/opt/nowhere/libaxis-extra.so $(shell pkg-config --libs gmodule-no-export-2.0)
$(OUTDIR)/test-plugins/test-filter.so: $(TESTDIR)/plugins/test-all.c $(SRCDIR)/plugin/include/axis-plugin.h
	@mkdir -p $(dir $@)
	$(ECHO) "  PLUGIN  $@"
	$(Q)$(CC) $(PLUGIN_CFLAGS) -w -O0 -DID='"test-filter"' -DSHAPE=0 -o $@ $< -shared \
		-Wl,--filter=libaxis-extra.so $(shell pkg-config --libs gmodule-no-export-2.0)

# Faults as a plugin makes them, built as Axis compiles a plugin's source
# (axis-plugin-compile.c): the fault guard's tests in the daemon's layout.
TEST_PLUGINS += $(OUTDIR)/test-plugins/test-faults.so
$(OUTDIR)/test-plugins/test-faults.so: $(TESTDIR)/plugins/test-faults.c
	@mkdir -p $(dir $@)
	$(ECHO) "  PLUGIN  $@"
	$(Q)$(CC) -std=gnu99 -shared -fPIC -O2 -g -fstack-protector-strong -fstack-clash-protection -fno-omit-frame-pointer \
		-D_FORTIFY_SOURCE=2 $(shell pkg-config --cflags glib-2.0) -o $@ $< $(shell pkg-config --libs glib-2.0) -lm

# Run scripts with a few seconds for an hour.
TEST_PLUGINS += $(OUTDIR)/test-plugins/short/run-scripts.so
$(OUTDIR)/test-plugins/short/run-scripts.so: $(PLUGIN_DIR)/run-scripts.c $(SRCDIR)/plugin/include/axis-plugin.h
	@mkdir -p $(dir $@)
	$(ECHO) "  PLUGIN  $@"
	$(Q)$(CC) $(PLUGIN_CFLAGS) -DRULES_S=4 -o $@ $< $(PLUGIN_LDFLAGS)

.PHONY: plugins
plugins: $(PLUGIN_BINS) $(EXAMPLE_PLUGINS)

# htmx-glib: recursive make, static library only.  The submodule must be
# checked out; say so plainly instead of failing inside it.
$(HTMX_LIB):
	@test -f $(HTMX_DIR)/Makefile || { \
		echo "deps/htmx-glib is empty: run 'git submodule update --init'"; exit 1; }
	$(ECHO) "  MAKE    $(HTMX_DIR)"
	$(Q)$(MAKE) --no-print-directory -C $(HTMX_DIR) DEBUG=0 ASAN=0 UBSAN=0 static

$(LIB_OBJECTS) $(AXISD_OBJECTS) $(MIGRATION_OBJECT) $(WEB_OBJECT) $(DEFINITION_OBJECT) $(SCHEMA_OBJECT): $(GENERATED) | $(HTMX_LIB)
$(CORE_OBJECTS) $(WORKER_OBJECTS): $(GENERATED)
$(PORTAL_OBJECTS): $(GENERATED) | $(HTMX_LIB)

# crispy: the compile and cache interfaces alone, and its version header, which
# its own build would write into the submodule.
$(CRISPY_H): $(CRISPY_DIR)/src/crispy-version.h.in
	@mkdir -p $(dir $@)
	$(ECHO) "  GEN     $@"
	$(Q)sed -e 's/@CRISPY_VERSION_MAJOR@/0/g' -e 's/@CRISPY_VERSION_MINOR@/2/g' -e 's/@CRISPY_VERSION_MICRO@/1/g' \
		-e 's/@CRISPY_VERSION@/0.2.1/g' $< > $@

$(CRISPY_OBJECTS): $(OBJDIR)/crispy/%.o: $(CRISPY_DIR)/src/%.c $(CRISPY_H)
	@mkdir -p $(dir $@)
	$(ECHO) "  CC      $<"
	$(Q)$(CC) $(CFLAGS) -DCRISPY_COMPILATION -c -o $@ $<

$(CRISPY_DIR)/src/crispy-version.h.in:
	@echo "deps/crispy is empty: run 'git submodule update --init'"; exit 1

$(LIB_STATIC): $(CRISPY_OBJECTS) $(LIB_OBJECTS) $(MIGRATION_OBJECT) $(WEB_OBJECT) $(DEFINITION_OBJECT) $(SCHEMA_OBJECT)
	$(ECHO) "  AR      $@"
	$(Q)rm -f $@
	$(Q)$(AR) rcs $@ $(CRISPY_OBJECTS) $(LIB_OBJECTS) $(MIGRATION_OBJECT) $(WEB_OBJECT) $(DEFINITION_OBJECT) $(SCHEMA_OBJECT)

$(CORE_STATIC): $(CORE_OBJECTS)
	$(ECHO) "  AR      $@"
	$(Q)rm -f $@
	$(Q)$(AR) rcs $@ $(CORE_OBJECTS)

# The SHA-256 of each of Axis's own plugins as this build makes them: axisd
# approves again, in its own file, one that an administrator approved in an
# earlier version (an update of the image changes their bytes).
# The sum is of what the loader loads (axis-plugin-loadsum.c): a package that
# strips the objects keeps it.
OWN_PLUGINS_SOURCE := $(OBJDIR)/gen/axis-own-plugins.c
OWN_PLUGINS_OBJECT := $(OBJDIR)/gen/axis-own-plugins.o
OWN_PLUGINS_TOOL   := $(OBJDIR)/gen/own-plugins
$(OWN_PLUGINS_TOOL): plugins/tools/own-plugins.c $(SRCDIR)/plugin/axis-plugin-loadsum.c $(SRCDIR)/plugin/axis-plugin-loadsum.h
	@mkdir -p $(dir $@)
	$(ECHO) "  TOOL    $@"
	$(Q)$(CC) -std=gnu99 -O1 -I$(SRCDIR) $(shell pkg-config --cflags glib-2.0) -o $@ plugins/tools/own-plugins.c \
		$(SRCDIR)/plugin/axis-plugin-loadsum.c $(shell pkg-config --libs glib-2.0)
$(OWN_PLUGINS_SOURCE): $(PLUGIN_BINS) $(OWN_PLUGINS_TOOL)
	@mkdir -p $(dir $@)
	$(ECHO) "  GEN     $@"
	$(Q)$(OWN_PLUGINS_TOOL) $(PLUGIN_BINS) > $@
$(OWN_PLUGINS_OBJECT): $(OWN_PLUGINS_SOURCE)
	$(Q)$(CC) $(CFLAGS) -c -o $@ $<

$(AXISD): $(AXISD_OBJECTS) $(OWN_PLUGINS_OBJECT) $(LIB_STATIC) $(CORE_STATIC) $(HTMX_LIB)
	$(ECHO) "  LD      $@"
	$(Q)$(CC) -o $@ $(AXISD_OBJECTS) $(OWN_PLUGINS_OBJECT) $(LIB_STATIC) $(CORE_STATIC) $(HTMX_LIB) $(LDFLAGS)

$(AXIS_WORKER): $(WORKER_OBJECTS) $(CORE_STATIC)
	$(ECHO) "  LD      $@"
	$(Q)$(CC) -o $@ $(WORKER_OBJECTS) $(CORE_STATIC) $(WORKER_LDFLAGS)

$(PORTAL_STATIC): $(PORTAL_LIB_OBJECTS)
	$(ECHO) "  AR      $@"
	$(Q)rm -f $@
	$(Q)$(AR) rcs $@ $(PORTAL_LIB_OBJECTS)

$(AXIS_PORTAL): $(PORTAL_MAIN_OBJECT) $(PORTAL_STATIC) $(PORTAL_SHARED_OBJECTS) $(CORE_STATIC) $(HTMX_LIB)
	$(ECHO) "  LD      $@"
	$(Q)$(CC) -o $@ $(PORTAL_MAIN_OBJECT) $(PORTAL_STATIC) $(PORTAL_SHARED_OBJECTS) $(CORE_STATIC) $(HTMX_LIB) \
		$(PORTAL_LDFLAGS)

# Release: the hardened build, with its symbols split off.  Each program
# stays the unstripped link output (the tests run it); <program>-stripped
# is what gets installed, with a link to <program>.debug so that gdb and
# crash tools find the symbols.
AXISD_DEBUG          := $(OUTDIR)/axisd.debug
AXISD_STRIPPED       := $(OUTDIR)/axisd-stripped
AXIS_WORKER_DEBUG    := $(OUTDIR)/axis-worker.debug
AXIS_WORKER_STRIPPED := $(OUTDIR)/axis-worker-stripped
AXIS_PORTAL_DEBUG    := $(OUTDIR)/axis-portal.debug
AXIS_PORTAL_STRIPPED := $(OUTDIR)/axis-portal-stripped

$(OUTDIR)/%.debug: $(OUTDIR)/%
	$(ECHO) "  DEBUG   $@"
	$(Q)$(OBJCOPY) --only-keep-debug $< $@
	$(Q)chmod 0644 $@

$(OUTDIR)/%-stripped: $(OUTDIR)/% $(OUTDIR)/%.debug
	$(ECHO) "  STRIP   $@"
	$(Q)cd $(OUTDIR) && $(OBJCOPY) --strip-all --add-gnu-debuglink=$*.debug $* $*-stripped

.PHONY: release release-files
release:
	$(Q)$(MAKE) --no-print-directory RELEASE=1 release-files

release-files: $(PLUGIN_BINS) $(AXISD_STRIPPED) $(AXISD_DEBUG) $(AXIS_WORKER_STRIPPED) $(AXIS_WORKER_DEBUG) \
	$(AXIS_PORTAL_STRIPPED) $(AXIS_PORTAL_DEBUG) $(BOOK_HELPERS)

.PHONY: install install-files
install:
	$(Q)$(MAKE) --no-print-directory RELEASE=1 install-files

install-files: release-files
	install -D -m 0755 $(AXISD_STRIPPED) $(DESTDIR)$(PREFIX)/bin/axisd
	install -D -m 0644 $(AXISD_DEBUG) $(DESTDIR)$(PREFIX)/lib/debug$(PREFIX)/bin/axisd.debug
	install -D -m 0755 $(AXIS_WORKER_STRIPPED) $(DESTDIR)$(PREFIX)/bin/axis-worker
	install -D -m 0644 $(AXIS_WORKER_DEBUG) $(DESTDIR)$(PREFIX)/lib/debug$(PREFIX)/bin/axis-worker.debug
	install -D -m 0644 data/axis.conf.example $(DESTDIR)$(PREFIX)/share/axis/axis.conf.example
	install -D -m 0755 $(AXIS_PORTAL_STRIPPED) $(DESTDIR)$(PREFIX)/bin/axis-portal
	install -D -m 0644 $(AXIS_PORTAL_DEBUG) $(DESTDIR)$(PREFIX)/lib/debug$(PREFIX)/bin/axis-portal.debug
	install -D -m 0644 data/axis-worker.conf.example $(DESTDIR)$(PREFIX)/share/axis/axis-worker.conf.example
	install -D -m 0644 data/axis-portal.conf.example $(DESTDIR)$(PREFIX)/share/axis/axis-portal.conf.example
	install -d -m 0755 $(DESTDIR)$(PREFIX)/lib/axis/plugins $(DESTDIR)$(PREFIX)/include/axis
	install -m 0644 $(PLUGIN_BINS) $(DESTDIR)$(PREFIX)/lib/axis/plugins/
	install -m 0644 $(SRCDIR)/plugin/include/axis-plugin.h $(DESTDIR)$(PREFIX)/include/axis/axis-plugin.h
	install -d -m 0755 $(DESTDIR)$(PREFIX)/lib/axis/helpers
	install -m 0755 $(OUTDIR)/helpers/axis-book-convert $(OUTDIR)/helpers/axis-book-normalise \
		$(DESTDIR)$(PREFIX)/lib/axis/helpers/
	install -m 0644 $(OUTDIR)/helpers/libmobi.so.0 $(DESTDIR)$(PREFIX)/lib/axis/helpers/
	$(Q)sh $(LIBMOBI_CONFIG)/install-notice.sh $(DESTDIR)$(PREFIX)/share/doc/axis/third-party/libmobi

# The container image.  The build context is this directory minus
# .containerignore, so the submodule must be checked out; the commit is
# passed in because .git is not part of the context.
# yt-dlp is the newest release of the day of the build: today's date as a
# build argument makes the stage that fetches it run again on a new day,
# whatever layers the builder kept (deploy/Containerfile, the ytdlp stage).
YTDLP_REFRESH ?= $(shell date -u +%F)
# One yt-dlp release for every image built (a tag, such as 2025.01.15);
# empty: the newest on the day of each build.
YTDLP_VERSION ?=
CONTAINER_PLUGINS ?= localhost/axis:plugins
export YTDLP_VERSION

.PHONY: container container-plugins container-debug check-container check-convert-container
container:
	@test -n "$(CONTAINER_RUNTIME)" || { \
		echo "make container: neither podman nor docker is installed"; exit 1; }
	@test -f $(HTMX_DIR)/Makefile || { \
		echo "deps/htmx-glib is empty: run 'git submodule update --init'"; exit 1; }
	@test -f deps/libmobi/src/mobi.h || { \
		echo "deps/libmobi is empty: run 'git submodule update --init'"; exit 1; }
	$(CONTAINER_RUNTIME) build -f deploy/Containerfile \
		--build-arg GIT_SHA=$(GIT_SHA) --build-arg AXIS_VERSION=$(VERSION) \
		--build-arg SOURCE_URL=$(SOURCE_URL) \
		--build-arg YTDLP_REFRESH=$(YTDLP_REFRESH) \
		$(if $(YTDLP_VERSION),--build-arg YTDLP_VERSION=$(YTDLP_VERSION)) \
		-t $(CONTAINER_IMAGE) -t $(CONTAINER_LATEST) .

# The image with a compiler, for writing plugins (docs/28-write-a-plugin.md).
container-plugins: container
	$(CONTAINER_RUNTIME) build -f deploy/Containerfile --target runtime-plugins \
		--build-arg GIT_SHA=$(GIT_SHA) --build-arg AXIS_VERSION=$(VERSION) \
		--build-arg SOURCE_URL=$(SOURCE_URL) \
		--build-arg YTDLP_REFRESH=$(YTDLP_REFRESH) \
		$(if $(YTDLP_VERSION),--build-arg YTDLP_VERSION=$(YTDLP_VERSION)) \
		-t $(CONTAINER_PLUGINS) .

container-debug:
	@test -n "$(CONTAINER_RUNTIME)" || { \
		echo "make container-debug: neither podman nor docker is installed"; exit 1; }
	$(CONTAINER_RUNTIME) build -f deploy/Containerfile --target debug \
		--build-arg GIT_SHA=$(GIT_SHA) --build-arg AXIS_VERSION=$(VERSION) \
		--output type=local,dest=$(BUILDDIR)/container-debug .

# Other architectures, with no CI: deploy/images.sh sends the build context
# above to the arm64 builder, builds there, and copies the image back; the
# manifest list joins it with this machine's.  ARM_BUILDER_DIR,
# ARM_BUILDER_IMAGE, ARM_BUILDER_KEEP and ARM_EMULATE are read from the
# environment (the script's header says what each does).
IMAGES_ENV = AXIS_CONTAINER_RUNTIME="$(CONTAINER_RUNTIME)" AXIS_VERSION="$(VERSION)" \
	AXIS_SOURCE_URL="$(SOURCE_URL)" \
	AXIS_IMAGE="$(CONTAINER_NAME)" ARM_BUILDER="$(ARM_BUILDER)" PUSH="$(PUSH)" REGISTRY="$(REGISTRY)"

.PHONY: container-arm64 container-multiarch
container-arm64:
	$(Q)$(IMAGES_ENV) bash deploy/images.sh arm64

container-multiarch:
	$(Q)$(IMAGES_ENV) bash deploy/images.sh multiarch

check-container:
	$(Q)AXIS_CONTAINER_RUNTIME="$(CONTAINER_RUNTIME)" AXIS_CONTAINER_IMAGE="$(CONTAINER_IMAGE)" \
		MAKE="$(MAKE)" $(TESTDIR)/check-container.sh

check-convert-container:
	$(Q)AXIS_CONTAINER_RUNTIME="$(CONTAINER_RUNTIME)" bash $(TESTDIR)/check-convert-container.sh

# The deployment examples, run for real (Compose, the full stack, Traefik,
# Quadlet).  Not part of check or check-container: it pulls public images and
# needs a Compose front end and a user systemd; each part says why it skips.
.PHONY: check-examples
check-examples:
	$(Q)AXIS_XTEST_IMAGE="$(CONTAINER_LATEST)" bash $(TESTDIR)/check-examples.sh

# Whether a release binary has the protections config.mk asks for.
.PHONY: check-release
check-release: release
	$(Q)$(TESTDIR)/check-release.sh $(BUILDDIR)/$(CC_NAME)-release-hardened

# Every object of tests/ needs the generated headers and htmx-glib's own
# (htmx-version.h is made by its build).  Named targets, not a pattern: a
# pattern rule without a recipe adds nothing to the one in rules.mk, and a
# parallel build then compiled them before htmx-glib was built.
TEST_ALL_OBJECTS := $(TEST_OBJECTS) $(TEST_SUPPORT_OBJECTS) \
	$(patsubst $(TESTDIR)/%.c,$(OBJDIR)/tests/%.o,$(SCALE_SOURCES) $(LIVE_SOURCES) $(NAVIDROME_LIVE_SOURCES) \
	$(SLSKD_LIVE_SOURCES) $(TOOL_SOURCES))
$(TEST_ALL_OBJECTS): $(GENERATED) | $(HTMX_LIB)

# (libaxis-portal.a: the portal's own code, for the tests of it; a test that
# names nothing of it links nothing of it.)
$(OUTDIR)/tests/%: $(OBJDIR)/tests/%.o $(TEST_SUPPORT_OBJECTS) $(PORTAL_STATIC) $(LIB_STATIC) $(CORE_STATIC) $(HTMX_LIB)
	@mkdir -p $(dir $@)
	$(ECHO) "  LD      $@"
	$(Q)$(CC) -o $@ $< $(TEST_SUPPORT_OBJECTS) $(PORTAL_STATIC) $(LIB_STATIC) $(CORE_STATIC) $(HTMX_LIB) $(LDFLAGS)

.PRECIOUS: $(OBJDIR)/tests/%.o

# The program tests/test-sandbox.c runs inside the helper programs' sandbox,
# to try what a helper must not do.  Built without the sanitizers (their
# runtimes read /proc and trace the threads they stop, which the sandbox
# refuses) and without GLib, so that what it is refused is the sandbox's
# doing alone.
SANDBOX_TRY := $(OUTDIR)/tests/helpers/axis-sandbox-try
$(SANDBOX_TRY): $(TESTDIR)/helpers/axis-sandbox-try.c
	@mkdir -p $(dir $@)
	$(ECHO) "  CC      $< (plain)"
	$(Q)$(CC) $(CSTD) $(WARNINGS) -O1 -g -o $@ $<

$(OUTDIR)/tests/test-sandbox: | $(SANDBOX_TRY)

# ── libmobi and the two helpers of the MOBI converter ───────────────────
# (add-books-module, design.md section 6e, "libmobi in the build and the
# image").  libmobi is compiled by these rules from a fixed list of its
# sources, never by its own autotools, from a copy of its pinned files in
# the build's own folder ($(OUTDIR)/libmobi/src), which
# deps/libmobi-config/prepare.sh checks against deps/libmobi.pin, copies and
# patches (deps/patches/libmobi) first.  Left out: encryption.c,
# randombytes.c and sha1.c (DRM; Axis never removes DRM), miniz.c (the
# system's zlib) and libmobi's tools.  libmobi is C99: its flags are its own,
# never $(CSTD) or $(WARNINGS), and -std=gnu99 comes last.  Only
# axis-book-convert links it; axisd, axis-worker and axis-portal never do
# (make check-book-convert).
#
# Three builds from the one list:
#   $(OUTDIR)/helpers/            both helpers and libmobi.so.0, plain: never
#                                 with a sanitizer (a sanitized helper cannot
#                                 start under a run's address-space limit),
#                                 hardened in a release build; from
#                                 $(OUTDIR)/helpers-obj/.  What the tests run.
#   $(OUTDIR)/helpers-sanitized/  the same with the build's sanitizers, only
#                                 when ASAN=1 or UBSAN=1, for
#                                 make check-book-convert-sanitizers alone.
#   the fuzz build                libmobi's objects for the fuzz target
#                                 (LIBMOBI_FUZZ_CFLAGS), in $(FUZZ_OBJDIR).
# The helpers find libmobi.so.0 beside them through their RUNPATH, $ORIGIN.
LIBMOBI_COMMA    := ,
LIBMOBI_DIR      := deps/libmobi
LIBMOBI_CONFIG   := deps/libmobi-config
LIBMOBI_PIN      := deps/libmobi.pin
LIBMOBI_PATCHES  := $(sort $(wildcard deps/patches/libmobi/*.patch))
LIBMOBI_SOURCES  := buffer.c compression.c debug.c index.c memory.c meta.c opf.c parse_rawml.c read.c \
                    structure.c util.c write.c xmlwriter.c
LIBMOBI_HEADERS  := buffer.h compression.h config.h debug.h index.h memory.h meta.h mobi.h opf.h \
                    parse_rawml.h read.h structure.h util.h write.h xmlwriter.h
# What the prepared copy is made from.  The submodule's files through
# $(wildcard): when it is empty, prepare.sh says so plainly.
LIBMOBI_INPUTS   := $(LIBMOBI_PIN) $(LIBMOBI_PATCHES) $(LIBMOBI_CONFIG)/prepare.sh \
                    $(wildcard $(addprefix $(LIBMOBI_DIR)/src/,$(LIBMOBI_SOURCES) $(LIBMOBI_HEADERS)))
LIBMOBI_OBJECT_NAMES := $(LIBMOBI_SOURCES:.c=.o) no-drm.o
LIBMOBI_FLAGS    := -fPIC -fvisibility=hidden -include $(LIBMOBI_CONFIG)/config.h
LIBMOBI_LINK     := -shared -Wl,-soname,libmobi.so.0 -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack -Wl,-z,defs
LIBMOBI_COMMIT   := $(shell sed -n 's/^commit \([0-9a-f]*\)$$/\1/p' $(LIBMOBI_PIN))
LIBMOBI_EMPTY    :=
LIBMOBI_PATCH_NAMES := $(subst $(LIBMOBI_EMPTY) $(LIBMOBI_EMPTY),$(LIBMOBI_COMMA),$(strip $(notdir $(LIBMOBI_PATCHES))))
LIBMOBI_FUZZ_CFLAGS = -O1 -g -fno-omit-frame-pointer -fsanitize=fuzzer-no-link,address,undefined \
                      -fno-sanitize-recover=undefined -include $(LIBMOBI_CONFIG)/config.h \
                      -I$(FUZZ_OUTDIR)/libmobi/src -std=gnu99
# The helpers: Axis's own C, with GLib and GIO alone.  -fPIE comes from the
# release build's hardening; libmobi takes -fPIC in its place.
HELPER_PKG       := glib-2.0 gio-2.0
HELPER_HARDEN     = $(filter-out -fPIE,$(CFLAGS_HARDEN))
HELPER_RUNPATH   := -Wl,-rpath,'$$ORIGIN' -Wl,--enable-new-dtags
CONVERT_DIR      := clients/book-convert
CONVERT_SOURCES   = $(sort $(wildcard $(CONVERT_DIR)/*.c)) $(SRCDIR)/import/axis-book-zip-write.c
NORMALISE_DIR    := clients/book-normalise
# The normaliser's Axis sources, compiled again for the helper (the
# readers of section 6d, unchanged, and the mending mode's entry).
NORMALISE_SOURCES = $(sort $(wildcard $(NORMALISE_DIR)/*.c)) $(SRCDIR)/import/axis-book-normalise.c \
                    $(SRCDIR)/import/axis-book-epub.c $(SRCDIR)/import/axis-book-zip.c $(SRCDIR)/import/axis-book-chapter.c \
                    $(SRCDIR)/import/axis-book-image.c $(SRCDIR)/import/axis-book-file.c \
                    $(SRCDIR)/indexer/axis-indexer-xml.c $(SRCDIR)/indexer/axis-indexer-xml-mend.c \
                    $(SRCDIR)/import/axis-book-zip-write.c $(SRCDIR)/import/axis-book-shown-whole.c
BOOK_HELPER_NAMES := axis-book-convert axis-book-normalise libmobi.so.0
BOOK_HELPERS      := $(addprefix $(OUTDIR)/helpers/,$(BOOK_HELPER_NAMES))
BOOK_HELPERS_SANITIZED := $(addprefix $(OUTDIR)/helpers-sanitized/,$(BOOK_HELPER_NAMES))

$(OUTDIR)/libmobi/prepared: $(LIBMOBI_INPUTS)
	$(ECHO) "  PIN     libmobi ($(LIBMOBI_PIN))"
	$(Q)sh $(LIBMOBI_CONFIG)/prepare.sh $(OUTDIR)/libmobi $(LIBMOBI_SOURCES)

$(FUZZ_OUTDIR)/libmobi/prepared: $(LIBMOBI_INPUTS)
	$(ECHO) "  PIN     libmobi ($(LIBMOBI_PIN), fuzz build)"
	$(Q)sh $(LIBMOBI_CONFIG)/prepare.sh $(FUZZ_OUTDIR)/libmobi $(LIBMOBI_SOURCES)

# $(call BOOK_HELPER_RULES,FOLDER,OBJECT FOLDER,COMPILE FLAGS,LINK FLAGS,WHICH)
define BOOK_HELPER_RULES
$(2)/libmobi/%.o: $(OUTDIR)/libmobi/prepared $(LIBMOBI_CONFIG)/config.h
	@mkdir -p $$(@D)
	$$(ECHO) "  CC      libmobi/src/$$*.c ($(5))"
	$$(Q)$$(CC) $$(CFLAGS_OPT) $$(HELPER_HARDEN) $(3) $$(LIBMOBI_FLAGS) -I$(OUTDIR)/libmobi/src -std=gnu99 \
		-c -o $$@ $(OUTDIR)/libmobi/src/$$*.c

$(2)/libmobi/no-drm.o: $(LIBMOBI_CONFIG)/no-drm.c $(OUTDIR)/libmobi/prepared $(LIBMOBI_CONFIG)/config.h
	@mkdir -p $$(@D)
	$$(ECHO) "  CC      $$< ($(5))"
	$$(Q)$$(CC) $$(CFLAGS_OPT) $$(HELPER_HARDEN) $(3) $$(LIBMOBI_FLAGS) -I$(OUTDIR)/libmobi/src -std=gnu99 \
		-c -o $$@ $$<

# The link's own list of its input files (ld --trace) is kept beside the
# library, for make check-book-convert.
$(1)/libmobi.so.0: $(addprefix $(2)/libmobi/,$(LIBMOBI_OBJECT_NAMES))
	@mkdir -p $$(@D)
	$$(ECHO) "  LD      $$@"
	$$(Q)$$(CC) $(4) $$(LIBMOBI_LINK) -o $$@ $$^ -lz -Wl,--trace > $$@.inputs

$(2)/%.o: %.c $(OUTDIR)/libmobi/prepared $(OUTDIR)/axis-version.h
	@mkdir -p $$(@D)
	$$(ECHO) "  CC      $$< ($(5))"
	$$(Q)$$(CC) $$(CSTD) $$(WARNINGS) $$(CFLAGS_OPT) $$(CFLAGS_HARDEN) $(3) \
		$$(shell pkg-config --cflags $$(HELPER_PKG)) -DG_LOG_DOMAIN=\"axis-helper\" \
		-DAXIS_LIBMOBI_COMMIT=\"$$(LIBMOBI_COMMIT)\" -DAXIS_LIBMOBI_PATCHES=\"$$(LIBMOBI_PATCH_NAMES)\" \
		-I$$(SRCDIR) -I$$(OUTDIR) -I$(OUTDIR)/libmobi/src -MMD -MP -c -o $$@ $$<

$(1)/axis-book-convert: $$(patsubst %.c,$(2)/%.o,$$(CONVERT_SOURCES)) $(1)/libmobi.so.0
	@mkdir -p $$(@D)
	$$(ECHO) "  LD      $$@"
	$$(Q)$$(CC) $(4) $$(LDFLAGS_HARDEN) -o $$@ $$(filter %.o,$$^) $(1)/libmobi.so.0 $$(HELPER_RUNPATH) \
		$$(shell pkg-config --libs $$(HELPER_PKG))

$(1)/axis-book-normalise: $$(patsubst %.c,$(2)/%.o,$$(NORMALISE_SOURCES))
	@mkdir -p $$(@D)
	$$(ECHO) "  LD      $$@"
	$$(Q)$$(CC) $(4) $$(LDFLAGS_HARDEN) -o $$@ $$^ $$(HELPER_RUNPATH) $$(shell pkg-config --libs $$(HELPER_PKG)) -lm
endef

$(eval $(call BOOK_HELPER_RULES,$(OUTDIR)/helpers,$(OUTDIR)/helpers-obj,,,plain))
ifneq ($(strip $(CFLAGS_SAN)),)
$(eval $(call BOOK_HELPER_RULES,$(OUTDIR)/helpers-sanitized,$(OUTDIR)/helpers-sanitized-obj,$(CFLAGS_SAN),$(LDFLAGS_SAN),sanitized))
endif
-include $(wildcard $(OUTDIR)/helpers-obj/*/*/*.d $(OUTDIR)/helpers-sanitized-obj/*/*/*.d)

.PHONY: book-helpers
book-helpers: $(BOOK_HELPERS)

# The converter's run, in the tests that call it with its test hook (the
# test program links the plain libmobi.so.0 of $(OUTDIR)/helpers): compiled
# with the tests' flags and libmobi's header.
$(OBJDIR)/$(CONVERT_DIR)/axis-book-convert-run.o: $(CONVERT_DIR)/axis-book-convert-run.c $(OUTDIR)/libmobi/prepared $(GENERATED)
	@mkdir -p $(dir $@)
	$(ECHO) "  CC      $<"
	$(Q)$(CC) $(CORE_CFLAGS) -I$(OUTDIR)/libmobi/src -MMD -MP -c -o $@ $<
-include $(OBJDIR)/$(CONVERT_DIR)/axis-book-convert-run.d

$(OUTDIR)/tests/test-book-convert: $(OBJDIR)/tests/test-book-convert.o $(OBJDIR)/$(CONVERT_DIR)/axis-book-convert-run.o \
		$(OUTDIR)/helpers/libmobi.so.0 $(TEST_SUPPORT_OBJECTS) \
		$(PORTAL_STATIC) $(LIB_STATIC) $(CORE_STATIC) $(HTMX_LIB) | $(BOOK_HELPERS)
	@mkdir -p $(dir $@)
	$(ECHO) "  LD      $@"
	$(Q)$(CC) -o $@ $< $(OBJDIR)/$(CONVERT_DIR)/axis-book-convert-run.o $(TEST_SUPPORT_OBJECTS) $(PORTAL_STATIC) \
		$(LIB_STATIC) $(CORE_STATIC) $(HTMX_LIB) $(OUTDIR)/helpers/libmobi.so.0 \
		-Wl,-rpath,$(abspath $(OUTDIR)/helpers) $(LDFLAGS)
$(OUTDIR)/tests/test-book-normalise: | $(BOOK_HELPERS)
# The EPUB copies' tests run the helpers as the daemon does.
$(OUTDIR)/tests/test-books-convert: | $(BOOK_HELPERS)
$(OUTDIR)/tests/test-web-books-read: | $(BOOK_HELPERS)

# The fuzz target of the converter: libmobi's objects of the fuzz build,
# linked statically, and the converter's run.
FUZZ_LIBMOBI_OBJECTS := $(addprefix $(FUZZ_OBJDIR)/libmobi/,$(LIBMOBI_SOURCES:.c=.o))
$(FUZZ_LIBMOBI_OBJECTS): $(FUZZ_OBJDIR)/libmobi/%.o: $(FUZZ_OUTDIR)/libmobi/prepared $(LIBMOBI_CONFIG)/config.h
	@mkdir -p $(dir $@)
	$(ECHO) "  FUZZCC  libmobi/src/$*.c"
	$(Q)$(FUZZ_CC) $(LIBMOBI_FUZZ_CFLAGS) -c -o $@ $(FUZZ_OUTDIR)/libmobi/src/$*.c
$(FUZZ_OBJDIR)/$(CONVERT_DIR)/axis-book-convert-run.o: $(CONVERT_DIR)/axis-book-convert-run.c \
		$(FUZZ_OUTDIR)/libmobi/prepared $(FUZZ_HEADERS)
	@mkdir -p $(dir $@)
	$(ECHO) "  FUZZCC  $<"
	$(Q)$(FUZZ_CC) $(FUZZ_CFLAGS) -I$(FUZZ_OUTDIR)/libmobi/src -c -o $@ $<
$(FUZZ_OUTDIR)/fuzz-book-convert: $(TESTDIR)/fuzz/fuzz-book-convert.c $(FUZZ_OBJDIR)/$(CONVERT_DIR)/axis-book-convert-run.o \
		$(FUZZ_LIBMOBI_OBJECTS) $(FUZZ_LIB_OBJECTS) $(FUZZ_HEADERS)
	@mkdir -p $(dir $@)
	$(ECHO) "  FUZZLD  $@"
	$(Q)$(FUZZ_CC) $(FUZZ_CFLAGS) -I$(FUZZ_OUTDIR)/libmobi/src -o $@ $< \
		$(FUZZ_OBJDIR)/$(CONVERT_DIR)/axis-book-convert-run.o $(FUZZ_LIBMOBI_OBJECTS) $(FUZZ_LIB_OBJECTS) $(FUZZ_LIBS) -lz
ifneq ($(FUZZ_AFTER),)
$(FUZZ_LIBMOBI_OBJECTS) $(FUZZ_OBJDIR)/$(CONVERT_DIR)/axis-book-convert-run.o: | $(FUZZ_AFTER)
endif

# The library's objects are the list's, no function of libmobi's for DRM is
# in the library or named by the converter, a build with encryption stops,
# and libmobi, the normaliser and the mending mode are in no program of the
# daemon's (tests/check-book-convert.sh).
.PHONY: check-book-convert
check-book-convert: $(BOOK_HELPERS) $(AXISD) $(AXIS_WORKER) $(AXIS_PORTAL)
	$(ECHO) "  CHECK   libmobi and the helpers of the converter"
	$(Q)CC="$(CC)" LIBMOBI_FLAGS="$(LIBMOBI_FLAGS) -I$(OUTDIR)/libmobi/src -std=gnu99" \
		sh $(TESTDIR)/check-book-convert.sh $(OUTDIR) $(LIBMOBI_OBJECT_NAMES)

# The pin's check on copies of the pinned files: a changed or missing file
# (the test file too), no .git, an empty submodule, and a patch that does
# not apply each stop the build (tests/check-libmobi-pin.sh).  No build
# needed.
.PHONY: check-libmobi-pin
check-libmobi-pin:
	$(ECHO) "  CHECK   libmobi's pin"
	$(Q)sh $(TESTDIR)/check-libmobi-pin.sh $(LIBMOBI_SOURCES)

# Both helpers under AddressSanitizer and UndefinedBehaviorSanitizer, under
# the sandbox, over their self-tests and every seed of their fuzz targets
# (tests/sanitized/test-book-convert-sanitizers.c).  Run by make check and
# make check-without-tests, never by make test; only with ASAN=1 or UBSAN=1.
SANITIZED_TEST := $(OUTDIR)/tests/sanitized/test-book-convert-sanitizers
$(OBJDIR)/tests/sanitized/test-book-convert-sanitizers.o: $(GENERATED) | $(HTMX_LIB)
$(SANITIZED_TEST): $(OBJDIR)/tests/sanitized/test-book-convert-sanitizers.o $(TEST_SUPPORT_OBJECTS) \
		$(PORTAL_STATIC) $(LIB_STATIC) $(CORE_STATIC) $(HTMX_LIB)
	@mkdir -p $(dir $@)
	$(ECHO) "  LD      $@"
	$(Q)$(CC) -o $@ $< $(TEST_SUPPORT_OBJECTS) $(PORTAL_STATIC) $(LIB_STATIC) $(CORE_STATIC) $(HTMX_LIB) $(LDFLAGS)
-include $(OBJDIR)/tests/sanitized/test-book-convert-sanitizers.d

.PHONY: check-book-convert-sanitizers
ifeq ($(strip $(CFLAGS_SAN)),)
check-book-convert-sanitizers:
	@echo "make check-book-convert-sanitizers: needs ASAN=1 or UBSAN=1 (make check gives both)"; exit 1
else
check-book-convert-sanitizers: $(SANITIZED_TEST) $(BOOK_HELPERS) $(BOOK_HELPERS_SANITIZED)
	$(ECHO) "  TEST    $(SANITIZED_TEST)"
	$(Q)$(SANITIZED_TEST)
endif

# That the jobs on GitHub reach check-book-convert and
# check-book-convert-image (tests/check-book-convert-wired.sh).  No build
# needed.
.PHONY: check-book-convert-wired
check-book-convert-wired:
	$(ECHO) "  CHECK   the converter's checks run on GitHub"
	$(Q)sh $(TESTDIR)/check-book-convert-wired.sh

# The helpers in a built image (CONTAINER_IMAGE): their files, RUNPATH,
# --version and --self-test under production's limits, the release check,
# and the third-party folder (tests/check-book-convert-image.sh).
.PHONY: check-book-convert-image
check-book-convert-image:
	$(Q)AXIS_CONTAINER_RUNTIME="$(CONTAINER_RUNTIME)" AXIS_CONTAINER_IMAGE="$(CONTAINER_IMAGE)" \
		sh $(TESTDIR)/check-book-convert-image.sh

# Everything `make test` runs, built and not run.  $(call TEST_BUILT,PROGRAMS)
# is the same with those test programs only.
TEST_BUILT = $(AXISD) $(AXIS_WORKER) $(AXIS_PORTAL) $(PLUGIN_BINS) $(EXAMPLE_PLUGINS) $(TEST_PLUGINS) $(1) $(TOOL_BINS) $(SANDBOX_TRY) \
	$(BOOK_HELPERS)
.PHONY: test-build
test-build: $(call TEST_BUILT,$(TEST_BINS))

# The test programs in shards, for the checks on GitHub, where each shard
# runs on a machine of its own: TEST_SHARD=K/N builds the test programs of
# shard K of N alone (with the rest of what they all need), and runs them,
# the longest first.  tests/shard.sh makes the split from
# how long each program took there (tests/test-times.txt), so that the
# shards take about the same time.  Every program is in exactly one shard,
# and a new program joins one by itself; `make check-shards` checks both.
# Without TEST_SHARD, every program is built and run, in the order of their
# names.
#   make check TEST_SHARD=2/4
TEST_TIMES := $(TESTDIR)/test-times.txt
TEST_SHARD ?=
ifeq ($(TEST_SHARD),)
    TEST_RUN_BINS := $(TEST_BINS)
else
    ifneq ($(findstring ',$(TEST_SHARD)),)
        $(error TEST_SHARD must be K/N, two whole numbers with 1 <= K <= N, such as 2/4)
    endif
    TEST_RUN_BINS := $(shell sh $(TESTDIR)/shard.sh '$(TEST_SHARD)' $(TEST_TIMES) $(TEST_BINS) || echo TEST_SHARD-is-wrong)
    ifneq ($(filter TEST_SHARD-is-wrong,$(TEST_RUN_BINS)),)
        $(error TEST_SHARD must be K/N, two whole numbers with 1 <= K <= N, such as 2/4)
    endif
endif

# Test programs that run alone, one at a time, after all the others: a
# program belongs here only when it cannot be made to hold on a machine
# busy with the others.  One per line, by name (test-...), with the reason.
TEST_SERIAL :=
TEST_SERIAL_BINS := $(filter $(addprefix $(OUTDIR)/tests/,$(TEST_SERIAL)),$(TEST_RUN_BINS))
TEST_LOGDIR      := $(OUTDIR)/test-logs

# Run every test binary against one throwaway PostgreSQL, TEST_JOBS at a
# time (tests/run-parallel.sh: a log per program in $(TEST_LOGDIR), all of
# them run, every failure reported at the end).  Each test makes and drops
# its own database in it, its own scratch directories, and listens on ports
# it finds free.  TEST_JOBS=1: one after another on the terminal, stopping
# at the first failure.  Each program has a time limit (tests/time-limit.sh:
# the larger of ten minutes and twice its time in $(TEST_TIMES)); one that
# runs past it is stopped with what it started, and fails by its name with
# the end of its log, instead of holding the run up (AXIS_TEST_TIME_LIMIT=N
# gives every program N seconds; 0, none).  The
# hardware encoders are never run here, whatever the environment says (the
# GPU may be shared with other work): `make check-hwenc` runs them, and
# every axis-worker a test starts is told to use software encoders only.
# First, that axis-worker links nothing of the database, the job queue or
# the web (tests/check-worker-link.sh), and axis-portal nothing of the
# database or of the daemon's own code (tests/check-portal-link.sh).
# With TEST_SHARD=K/N, the programs of that shard only (see above).
.PHONY: test
ifeq ($(TEST_SHARD),)
test: test-build
else
test: $(call TEST_BUILT,$(TEST_RUN_BINS))
endif
test:
	$(Q)sh $(TESTDIR)/check-worker-link.sh $(AXIS_WORKER)
	$(Q)sh $(TESTDIR)/check-portal-link.sh $(AXIS_PORTAL)
ifeq ($(TEST_JOBS),1)
	$(Q)AXIS_TEST_HWENC= $(TESTDIR)/with-postgres.sh sh -c \
		'for t in "$$@"; do echo "  TEST    $$t"; sh $(TESTDIR)/time-limit.sh $(TEST_TIMES) "$$t" || exit 1; done' \
		axis-tests $(TEST_RUN_BINS)
else
	$(Q)AXIS_TEST_HWENC= $(TESTDIR)/with-postgres.sh sh $(TESTDIR)/run-parallel.sh \
		$(TEST_JOBS) $(TEST_LOGDIR) TEST --limit $(TEST_TIMES) \
		$(filter-out $(TEST_SERIAL_BINS),$(TEST_RUN_BINS)) --serial $(TEST_SERIAL_BINS)
endif
	@echo "$(if $(TEST_SHARD),All tests of shard $(TEST_SHARD) passed ($(words $(TEST_RUN_BINS)) of the $(words $(TEST_BINS)) programs).,All tests passed.)"

# The scale tests: the Library pages' queries on a generated index of
# millions of rows (AXIS_SCALE_ROWS, default 2000000), with their plans and
# timings printed.  Run under the same sanitizers as `make check`, where
# only the client is slower; the database does the same work either way.
# Its data stays on disk (AXIS_TEST_PG_ON_DISK): millions of rows are too
# many to keep in memory, and what is measured is a database on a disk.
#   make check-scale
#   AXIS_SCALE_ROWS=300000 make check-scale
.PHONY: check-scale
check-scale:
	$(Q)$(MAKE) --no-print-directory DEBUG=1 ASAN=1 UBSAN=1 run-scale

.PHONY: run-scale
run-scale: $(AXISD) $(SCALE_BINS)
	$(Q)AXIS_TEST_PG_ON_DISK=1 $(TESTDIR)/with-postgres.sh sh -c \
		'for t in "$$@"; do echo "  SCALE   $$t"; "$$t" || exit 1; done' \
		axis-scale-tests $(SCALE_BINS)

# The real-encode tests with the hardware encoders too: NVENC and VA-API
# run for real on one-second test clips (in a private scratch directory),
# one encode at a time, wherever the capability check finds them.  The
# NVIDIA GPU's free memory is read first (tests/check-hwenc.sh): with less
# than AXIS_HWENC_MIN_FREE_MIB (500) free, NVENC is left out.  Not part of
# `make check`, which leaves the GPU alone.
#   make check-hwenc                        both families
#   AXIS_TEST_HWENC=vaapi make check-hwenc  one family (nvenc or vaapi)
.PHONY: check-hwenc
check-hwenc:
	$(Q)$(MAKE) --no-print-directory DEBUG=1 ASAN=1 UBSAN=1 run-hwenc

.PHONY: run-hwenc
run-hwenc: $(AXISD) $(OUTDIR)/tests/test-convert-real
	$(Q)sh $(TESTDIR)/check-hwenc.sh $(OUTDIR)/tests/test-convert-real
	@echo "The hardware encoder check passed."

# The daemon's collection against a real Jellyfin: the container (tests/jellyfin)
# comes up with a generated media tree, clients play on it, the program
# reads it as the daemon does and asserts what was recorded, and everything
# is removed again, whatever happens.
.PHONY: check-jellyfin
check-jellyfin:
	$(Q)$(MAKE) --no-print-directory DEBUG=1 ASAN=1 UBSAN=1 run-jellyfin

.PHONY: run-jellyfin
run-jellyfin: $(AXISD) $(LIVE_BINS)
	$(Q)$(TESTDIR)/with-postgres.sh sh $(TESTDIR)/jellyfin/with-jellyfin.sh sh $(TESTDIR)/jellyfin/check.sh \
		$(LIVE_BINS)
	@echo "The Jellyfin check passed."

# The daemon's notification against a real Navidrome (tests/navidrome): the
# container (pinned by tag and digest in up.sh) comes up with a generated music
# tree and its watcher off; the program tells the server of an album's folder
# as the daemon does, through a forwarder that keeps every request, and asserts
# that the server scanned that folder alone, that every request with a
# credential was a POST, and what a MusicBrainz id does to an album's id.
.PHONY: check-navidrome
check-navidrome:
	$(Q)$(MAKE) --no-print-directory DEBUG=1 ASAN=1 UBSAN=1 run-navidrome

.PHONY: run-navidrome
run-navidrome: $(AXISD) $(NAVIDROME_LIVE_BINS)
	$(Q)$(TESTDIR)/with-postgres.sh sh $(TESTDIR)/navidrome/with-navidrome.sh sh $(TESTDIR)/navidrome/check.sh \
		$(NAVIDROME_LIVE_BINS)
	@echo "The Navidrome check passed."

# The download client against a real slskd (tests/slskd): each pinned version in
# a container with no Soulseek account on a network that is shown to have no
# route out before slskd starts (up.sh); never the Soulseek network.
.PHONY: check-slskd
check-slskd:
	$(Q)$(MAKE) --no-print-directory DEBUG=1 ASAN=1 UBSAN=1 run-slskd

.PHONY: run-slskd
run-slskd: $(SLSKD_LIVE_BINS)
	$(Q)$(TESTDIR)/with-postgres.sh sh $(TESTDIR)/slskd/check.sh $(SLSKD_LIVE_BINS)
	@echo "The slskd check passed."

# The API reference under docs/api/ (openapi.json, README.md and a page for
# each operation), written from the operation table (src/api/axis-api-ops.c);
# tests/test-api-docs.c fails in make check when it is old.
.PHONY: api-docs
api-docs: $(OUTDIR)/tests/test-api-docs
	$(Q)AXIS_API_DOCS_WRITE=1 $(OUTDIR)/tests/test-api-docs -q
	@echo "  GEN     docs/api/"

# The schema manifest written again from the migrations: the schema check's
# test program, run against a throwaway PostgreSQL, applies them to an empty
# database and writes what it reads of its catalog.  Run it after adding a
# migration (or renaming one), and commit the file with the migration;
.PHONY: schema-manifest
schema-manifest: $(OUTDIR)/tests/test-db-schema
	$(Q)AXIS_SCHEMA_MANIFEST_WRITE=$(abspath $(SCHEMA_MANIFEST)) $(TESTDIR)/with-postgres.sh \
		$(OUTDIR)/tests/test-db-schema -p /db/schema/manifest
	@echo "  GEN     $(SCHEMA_MANIFEST)"

# The user guide's images (docs/SCREENSHOTS.md): the demo instance of
# tests/tools/axis-demo.c in three scenes, each with a throwaway PostgreSQL,
# taken by headless Chrome.  Needs podman or docker, Google Chrome and
# python3-pillow; writes docs/images/ and nothing else outside build/.
.PHONY: guide-images
guide-images: $(OUTDIR)/tests/tools/axis-demo
	$(Q)AXIS_DEMO=$(OUTDIR)/tests/tools/axis-demo $(TESTDIR)/tools/axis-guide-images.sh docs/images

# The repository is public, so its files hold made-up titles, identifiers,
# hosts and addresses only: every tracked file is read for values that are
# not (tests/tools/made_up.py says what is).  No network, no build needed.
.PHONY: check-made-up
check-made-up:
	$(ECHO) "  CHECK   made-up values"
	$(Q)python3 -I $(TESTDIR)/tools/check-made-up.py --self-test
	$(Q)python3 -I $(TESTDIR)/tools/scrub-fixture.py --self-test
	$(Q)python3 -I $(TESTDIR)/tools/make-tvdb-recordings.py --check
	$(Q)python3 -I $(TESTDIR)/tools/make-hardcover-fixtures.py --check
	$(Q)python3 -I $(TESTDIR)/tools/make-mobi-seeds.py --check
	$(Q)python3 -I $(TESTDIR)/tools/make-raw-epub-seeds.py --check
	$(Q)python3 -I $(TESTDIR)/tools/make-irc-seeds.py --check
	$(Q)python3 -I $(TESTDIR)/tools/check-made-up.py

# The documents and the program agree on whether the request portal has been
# reviewed for the internet, and the deployment guide says what the review
# covered and left (tests/tools/check-portal-review.py says where and how).  No network, no build needed.
.PHONY: check-portal-review
check-portal-review:
	$(ECHO) "  CHECK   the request portal's review statement"
	$(Q)python3 -I $(TESTDIR)/tools/check-portal-review.py --self-test
	$(Q)python3 -I $(TESTDIR)/tools/check-portal-review.py

# A new installation applies the migrations in the order of their names, an
# upgraded one in the order they reached main: data/migration-order.txt
# lists that order, and this refuses a list that is not complete, not in
# name order, or (where git says what main holds: AXIS_MIGRATION_BASE, or
# the merge base with origin/main) does not keep main's migrations first
# (tests/tools/migration-order.py; migration-names-by-time).  No network, no
# build needed.
.PHONY: check-migration-order
check-migration-order:
	$(ECHO) "  CHECK   the order of the migrations"
	$(Q)python3 -I $(TESTDIR)/tools/migration-order.py --self-test
	$(Q)python3 -I $(TESTDIR)/tools/migration-order.py check

# A new migration, named by the current UTC time, added to the end of
# data/migration-order.txt:  make new-migration NAME=made_up_names
.PHONY: new-migration
new-migration:
	$(Q)python3 -I $(TESTDIR)/tools/migration-order.py new '$(NAME)'

# tests/check-examples.sh removes what carries its prefix; that it refuses a
# prefix that could be a real installation's, before it calls any tool
# (tests/check-examples-prefix.sh; no container tool is run, no build needed).
.PHONY: check-examples-prefix
check-examples-prefix:
	$(ECHO) "  CHECK   the examples check's prefix"
	$(Q)bash $(TESTDIR)/check-examples-prefix.sh

# That the shards of `make test TEST_SHARD=K/N` together run every test
# program exactly once, for every N from 1 to 8 (tests/shard.sh).  No build
# needed.
.PHONY: check-shards
check-shards:
	$(ECHO) "  CHECK   the test shards"
	$(Q)for n in 1 2 3 4 5 6 7 8; do \
		sh $(TESTDIR)/shard.sh --check $$n $(TEST_TIMES) $(TEST_BINS) || exit 1; \
	done

# The time limit of each test program (tests/time-limit.sh, through
# tests/run-parallel.sh --limit), on made-up programs that sleep
# (tests/check-time-limit.sh).  No build needed; about ten seconds.
.PHONY: check-time-limit
check-time-limit:
	$(ECHO) "  CHECK   the test programs' time limit"
	$(Q)sh $(TESTDIR)/check-time-limit.sh

# What tests/fix-tags-on-disk.sh says of a disk, on made-up test programs
# (tests/check-fix-tags-on-disk.sh).  No build needed.
.PHONY: check-fix-tags-on-disk
check-fix-tags-on-disk:
	$(ECHO) "  CHECK   the check of a disk for Fix tags"
	$(Q)sh $(TESTDIR)/check-fix-tags-on-disk.sh

# The two scripts that let a change of documents alone skip the heavy checks
# on GitHub (tests/documents-only.sh, which paths are documents, and
# tests/gate.sh, whether a gate passed), on made-up input; and that no page a
# test program reads counts as a document (tests/check-documents-only.sh).
# No build needed.
.PHONY: check-documents-only
check-documents-only:
	$(ECHO) "  CHECK   which changes count as documents only"
	$(Q)sh $(TESTDIR)/check-documents-only.sh

# No raw markup call in the files that build a book's pages (the rebuild of
# a chapter and the reader's views): a book's text is placed only as text
# (tests/tools/check-book-markup.py; design.md of add-books-module, section
# 6d).  The checker's own test first.  No build needed.
.PHONY: check-book-markup
check-book-markup:
	$(ECHO) "  CHECK   no raw markup in a book's pages"
	$(Q)python3 -I $(TESTDIR)/tools/check-book-markup.py --self-test
	$(Q)python3 -I $(TESTDIR)/tools/check-book-markup.py

# The checks that read the documents and build nothing: all that the checks
# on GitHub run, of `make check`, for a change of documents alone.  No link or
# style checker reads them (no part of `make check` has one), and openspec
# validate runs on a developer's machine only.
# Every media module has a row in the guide's modules table
# (tests/check-docs-modules.sh).  No build needed.
.PHONY: check-docs-modules
check-docs-modules:
	$(ECHO) "  CHECK   every module is in the guide's modules table"
	$(Q)sh $(TESTDIR)/check-docs-modules.sh

CHECK_DOCUMENTS := check-made-up check-portal-review check-documents-only check-docs-modules
.PHONY: check-documents
check-documents: $(CHECK_DOCUMENTS)

# What `make check` runs before the test programs.  The order of the
# migrations is not a check of the documents: a change of documents alone
# cannot touch data/, src/ or tests/ (tests/documents-only.sh).
CHECK_FIRST := $(CHECK_DOCUMENTS) check-migration-order check-examples-prefix check-shards check-time-limit \
	check-fix-tags-on-disk check-book-markup check-libmobi-pin check-book-convert-wired

# The gate: everything, under both sanitizers.  The fuzz targets are only
# compiled here; `make fuzz` runs them.
# With TEST_SHARD=K/N, the test programs of that shard and nothing else; the
# rest is `make check-without-tests`.  The checks on GitHub run each shard
# and the rest on a machine of its own, and together they are `make check`.
.PHONY: check
check: $(if $(TEST_SHARD),,$(CHECK_FIRST))
	$(Q)AXIS_REQUIRE_COMPILER=1 $(MAKE) --no-print-directory DEBUG=1 ASAN=1 UBSAN=1 test
ifeq ($(TEST_SHARD),)
	$(Q)$(MAKE) --no-print-directory DEBUG=1 ASAN=1 UBSAN=1 check-book-convert check-book-convert-sanitizers
	$(Q)if command -v $(FUZZ_CC) >/dev/null 2>&1; then \
		$(MAKE) --no-print-directory fuzz-build; \
	else \
		echo "  SKIP    fuzz targets: $(FUZZ_CC) is not installed"; \
	fi
endif

# Everything `make check` does except building and running the test
# programs: the checks that need no build, and the fuzz targets' compile.
.PHONY: check-without-tests
check-without-tests: $(CHECK_FIRST)
	$(Q)$(MAKE) --no-print-directory DEBUG=1 ASAN=1 UBSAN=1 check-book-convert check-book-convert-sanitizers
	$(Q)if command -v $(FUZZ_CC) >/dev/null 2>&1; then \
		$(MAKE) --no-print-directory fuzz-build; \
	else \
		echo "  SKIP    fuzz targets: $(FUZZ_CC) is not installed"; \
	fi

.PHONY: fuzz-build
fuzz-build: $(FUZZ_BINS)

# `make -jN check fuzz` in one command: check compiles the fuzz targets
# itself, in a make of its own, so the two would write the same files at
# once.  The fuzz targets, and the objects they are linked with, wait for
# check then (or for check-without-tests, which compiles them the same way).
FUZZ_AFTER := $(filter check check-without-tests,$(MAKECMDGOALS))
ifneq ($(FUZZ_AFTER),)
$(FUZZ_BINS) $(FUZZ_LIB_OBJECTS): | $(FUZZ_AFTER)
endif

# Each target runs for FUZZ_SECONDS, FUZZ_JOBS of them at a time
# (tests/fuzz/run-target.sh runs one, tests/run-parallel.sh all of them: a
# log per target in build/fuzz/logs).  New inputs go to build/fuzz/corpus,
# never into the seed corpus under tests/fuzz/corpus; a crash is saved
# under build/fuzz/artifacts and fails the run, which names the target.
# FUZZ_JOBS=1: one after another on the terminal, stopping at the first
# crash.
.PHONY: fuzz
fuzz: fuzz-build
ifeq ($(FUZZ_JOBS),1)
	$(Q)for bin in $(FUZZ_BINS); do \
		echo "  FUZZ    $${bin##*/} ($(FUZZ_SECONDS) s)"; \
		FUZZ_SECONDS=$(FUZZ_SECONDS) FUZZ_OUTDIR=$(FUZZ_OUTDIR) \
			sh $(TESTDIR)/fuzz/run-target.sh $$bin || exit 1; \
	done
else
	$(Q)FUZZ_SECONDS=$(FUZZ_SECONDS) FUZZ_OUTDIR=$(FUZZ_OUTDIR) sh $(TESTDIR)/run-parallel.sh \
		$(FUZZ_JOBS) $(FUZZ_OUTDIR)/logs FUZZ --with $(TESTDIR)/fuzz/run-target.sh $(FUZZ_BINS)
endif
	@echo "Fuzzing found nothing."

.PHONY: clean
clean:
	rm -rf $(BUILDDIR)

.PHONY: distclean
distclean: clean
	-$(MAKE) --no-print-directory -C $(HTMX_DIR) clean

-include $(LIB_OBJECTS:.o=.d) $(AXISD_OBJECTS:.o=.d) $(MIGRATION_OBJECT:.o=.d) $(WEB_OBJECT:.o=.d)
-include $(DEFINITION_OBJECT:.o=.d)
-include $(CORE_OBJECTS:.o=.d) $(WORKER_OBJECTS:.o=.d) $(PORTAL_OBJECTS:.o=.d)
-include $(TEST_OBJECTS:.o=.d) $(TEST_SUPPORT_OBJECTS:.o=.d)
-include $(patsubst $(TESTDIR)/%.c,$(OBJDIR)/tests/%.d,$(TOOL_SOURCES))
