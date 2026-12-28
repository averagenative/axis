# rules.mk - Common build rules for axis
# SPDX-License-Identifier: AGPL-3.0-or-later

# Objects from src/ -- mkdir -p handles every subdirectory.
$(OBJDIR)/%.o: $(SRCDIR)/%.c
	@mkdir -p $(dir $@)
	$(ECHO) "  CC      $<"
	$(Q)$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

# The core library's objects: the same sources, with GLib's include paths
# only (see config.mk).  A static pattern rule, so it wins over the one
# above for exactly these.
$(CORE_OBJECTS): $(OBJDIR)/%.o: $(SRCDIR)/%.c
	@mkdir -p $(dir $@)
	$(ECHO) "  CC      $< (core)"
	$(Q)$(CC) $(CORE_CFLAGS) -MMD -MP -c -o $@ $<

# What axis-portal shares with the daemon: the same sources, without libpq's
# include paths (see config.mk).  A static pattern rule, as for the core.
$(PORTAL_SHARED_OBJECTS): $(OBJDIR)/%.o: $(SRCDIR)/%.c
	@mkdir -p $(dir $@)
	$(ECHO) "  CC      $< (portal)"
	$(Q)$(CC) $(PORTAL_SHARED_CFLAGS) -MMD -MP -c -o $@ $<

# Objects from clients/portal/ (axis-portal): htmx-glib, libsoup, json-glib
# and libsodium, and no libpq.
$(PORTAL_OBJECTS): $(OBJDIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(ECHO) "  CC      $<"
	$(Q)$(CC) $(PORTAL_CFLAGS) -MMD -MP -c -o $@ $<

# Objects from clients/ (axis-worker): GLib's and libsoup's include paths
# only.
$(OBJDIR)/clients/%.o: clients/%.c
	@mkdir -p $(dir $@)
	$(ECHO) "  CC      $<"
	$(Q)$(CC) $(WORKER_CFLAGS) -MMD -MP -c -o $@ $<

# Objects from generated sources in $(OUTDIR)
$(OBJDIR)/gen/%.o: $(OUTDIR)/%.c
	@mkdir -p $(dir $@)
	$(ECHO) "  CC      $<"
	$(Q)$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

# Objects from tests/
$(OBJDIR)/tests/%.o: $(TESTDIR)/%.c
	@mkdir -p $(dir $@)
	$(ECHO) "  CC      $<"
	$(Q)$(CC) $(CFLAGS) -I$(TESTDIR) -DAXISD_PATH=\"$(abspath $(AXISD))\" \
		-DAXIS_WORKER_PATH=\"$(abspath $(AXIS_WORKER))\" \
		-DAXIS_PORTAL_PATH=\"$(abspath $(AXIS_PORTAL))\" \
		-DAXIS_SANDBOX_TRY_PATH=\"$(abspath $(OUTDIR))/tests/helpers/axis-sandbox-try\" \
		-DAXIS_BOOK_HELPERS_DIR=\"$(abspath $(OUTDIR))/helpers\" \
		-DAXIS_BOOK_HELPERS_SANITIZED_DIR=\"$(abspath $(OUTDIR))/helpers-sanitized\" \
		-DAXIS_TEST_PLUGINS=\"$(abspath $(OUTDIR))/test-plugins\" \
		-DAXIS_BUILT_PLUGINS=\"$(abspath $(OUTDIR))/plugins\" \
		-DAXIS_EXAMPLE_PLUGINS=\"$(abspath $(OUTDIR))/example-plugins\" \
		-DAXIS_SOURCE_DIR=\"$(abspath .)\" \
		-DAXIS_MIGRATION_DIR=\"$(abspath $(MIGRATION_DIR))\" \
		-MMD -MP -c -o $@ $<

$(OUTDIR):
	@mkdir -p $(OUTDIR)

# Version header.  Rewritten only when its content changes, so a new git
# revision does not rebuild the world unless something reads it.
$(OUTDIR)/axis-version.h: $(SRCDIR)/axis-version.h.in config.mk FORCE | $(OUTDIR)
	$(Q)sed \
		-e 's/@VERSION_MAJOR@/$(VERSION_MAJOR)/g' \
		-e 's/@VERSION_MINOR@/$(VERSION_MINOR)/g' \
		-e 's/@VERSION_MICRO@/$(VERSION_MICRO)/g' \
		-e 's/@VERSION@/$(VERSION)/g' \
		-e 's/@GIT_SHA@/$(GIT_SHA)/g' \
		-e 's|@SOURCE_URL@|$(SOURCE_URL)|g' \
		$< > $@.tmp
	$(Q)if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; echo "  GEN     $@"; fi

# Migration resource list, from the directory listing.  Regenerated on
# every build (so an added or removed file is noticed) but rewritten only
# when it changes.  A badly named file, or a version used twice, stops the
# build here.  A name is numbered (0001 to the last numbered migration,
# AXIS_DB_MIGRATION_MAX_NUMBERED) or timed
# (YYYYMMDDHHMMSS_name.sql, a year from 2000): the date and time are checked
# by axis_db_migration_parse_filename() and tests/tools/migration-order.py,
# and the order in which migrations reach main by `make check-migration-order`
# (migration-names-by-time).
$(MIGRATION_XML): FORCE | $(OUTDIR)
	$(Q)( \
		n=0; \
		prev=; \
		echo '<?xml version="1.0" encoding="UTF-8"?>'; \
		echo '<!-- generated from $(MIGRATION_DIR); do not edit -->'; \
		echo '<gresources>'; \
		echo '  <gresource prefix="/axis/migrations">'; \
		for f in $(MIGRATION_FILES); do \
			base=$${f##*/}; \
			n=$$((n + 1)); \
			bad=; \
			printf '%s\n' "$$base" | grep -Eqx '(0[0-9]{3}|[2-9][0-9]{13})_[a-z][a-z0-9_]{0,62}\.sql' || bad=1; \
			case $$base in \
			0*) if [ "$${base%%_*}" -lt 1 ] || [ "$${base%%_*}" -gt $(MIGRATION_MAX_NUMBERED) ]; then bad=1; fi;; \
			esac; \
			if [ -n "$$bad" ]; then \
				echo "$$f: bad migration file name: expected YYYYMMDDHHMMSS_name.sql (the UTC time it was made; make new-migration NAME=name writes one) or, for a migration from before timed names, NNNN_name.sql from 0001 to $$(printf %04d $(MIGRATION_MAX_NUMBERED)) (no new migration is numbered); name is 1 to 63 lower-case letters, digits or '_', starting with a letter" >&2; \
				exit 1; \
			fi; \
			if [ -n "$$prev" ] && [ "$${base%%_*}" = "$${prev%%_*}" ]; then \
				echo "$$f: migration $${base%%_*} is also $(MIGRATION_DIR)/$$prev: each version is used once" >&2; \
				exit 1; \
			fi; \
			prev=$$base; \
			echo "    <file>$$base</file>"; \
		done; \
		if [ $$n -eq 0 ]; then \
			echo "$(MIGRATION_DIR): no migrations found" >&2; \
			exit 1; \
		fi; \
		echo '  </gresource>'; \
		echo '</gresources>'; \
	) > $@.tmp || { rm -f $@.tmp; exit 1; }
	$(Q)if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; echo "  GEN     $@"; fi

$(MIGRATION_C): $(MIGRATION_XML) $(MIGRATION_FILES)
	$(ECHO) "  GEN     $@"
	$(Q)$(GLIB_COMPILE_RESOURCES) --sourcedir=$(MIGRATION_DIR) --generate-source \
		--c-name axis_migrations --manual-register --target=$@ $<

# The header does not depend on which files there are; replacing it only
# when it changes keeps a new migration from rebuilding everything.
$(MIGRATION_H): $(MIGRATION_XML)
	$(Q)$(GLIB_COMPILE_RESOURCES) --sourcedir=$(MIGRATION_DIR) --generate-header \
		--c-name axis_migrations --manual-register --target=$@.tmp $<
	$(Q)if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; echo "  GEN     $@"; fi

# The schema manifest's resource list: one file.  Its source and header are
# made as the migrations' are; the header does not change when the manifest
# does, so a new manifest rebuilds only its own object.
$(SCHEMA_XML): FORCE | $(OUTDIR)
	$(Q)( \
		echo '<?xml version="1.0" encoding="UTF-8"?>'; \
		echo '<!-- generated; do not edit -->'; \
		echo '<gresources>'; \
		echo '  <gresource prefix="/axis/schema">'; \
		echo '    <file>$(notdir $(SCHEMA_MANIFEST))</file>'; \
		echo '  </gresource>'; \
		echo '</gresources>'; \
	) > $@.tmp || { rm -f $@.tmp; exit 1; }
	$(Q)if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; echo "  GEN     $@"; fi

$(SCHEMA_C): $(SCHEMA_XML) $(SCHEMA_MANIFEST)
	$(ECHO) "  GEN     $@"
	$(Q)$(GLIB_COMPILE_RESOURCES) --sourcedir=$(dir $(SCHEMA_MANIFEST)) --generate-source \
		--c-name axis_schema --manual-register --target=$@ $<

$(SCHEMA_H): $(SCHEMA_XML)
	$(Q)$(GLIB_COMPILE_RESOURCES) --sourcedir=$(dir $(SCHEMA_MANIFEST)) --generate-header \
		--c-name axis_schema --manual-register --target=$@.tmp $<
	$(Q)if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; echo "  GEN     $@"; fi

# Web asset resource list, from the directory listing.  Regenerated on
# every build, rewritten only when it changes.  A file the server could not
# serve stops the build here: its extension must have a content type in
# src/web/axis-web-assets.c, and every path segment must be acceptable to
# axis_web_static_path_parse() (letters, digits, '-', '_' and '.', not
# starting with '.'; at most 6 segments and 200 characters).
$(WEB_XML): FORCE | $(OUTDIR)
	$(Q)( \
		n=0; \
		echo '<?xml version="1.0" encoding="UTF-8"?>'; \
		echo '<!-- generated from $(WEB_DIR); do not edit -->'; \
		echo '<gresources>'; \
		echo '  <gresource prefix="/axis/web">'; \
		for f in $(WEB_FILES); do \
			rel=$${f#$(WEB_DIR)/}; \
			n=$$((n + 1)); \
			if ! printf '%s\n' "$$rel" | grep -Eqx '([A-Za-z0-9_-][A-Za-z0-9_.-]*/){0,5}[A-Za-z0-9_-][A-Za-z0-9_.-]*'; then \
				echo "$$f: bad web asset name: path segments use letters, digits, '-', '_' and '.', never start with '.', and there are at most six" >&2; \
				exit 1; \
			fi; \
			if [ $${#rel} -gt 200 ]; then \
				echo "$$f: web asset path is longer than 200 characters" >&2; \
				exit 1; \
			fi; \
			case "$$rel" in \
				*.js|*.css|*.svg|*.png|*.ico|*.woff2|*.webmanifest) ;; \
				*) echo "$$f: no content type for this file type: add one to src/web/axis-web-assets.c and to this rule, or keep the file out of $(WEB_DIR)" >&2; exit 1 ;; \
			esac; \
			echo "    <file>$$rel</file>"; \
		done; \
		if [ $$n -eq 0 ]; then \
			echo "$(WEB_DIR): no web assets found" >&2; \
			exit 1; \
		fi; \
		echo '  </gresource>'; \
		echo '</gresources>'; \
	) > $@.tmp || { rm -f $@.tmp; exit 1; }
	$(Q)if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; echo "  GEN     $@"; fi

$(WEB_C): $(WEB_XML) $(WEB_FILES)
	$(ECHO) "  GEN     $@"
	$(Q)$(GLIB_COMPILE_RESOURCES) --sourcedir=$(WEB_DIR) --generate-source \
		--c-name axis_web_assets --manual-register --target=$@ $<

$(WEB_H): $(WEB_XML)
	$(Q)$(GLIB_COMPILE_RESOURCES) --sourcedir=$(WEB_DIR) --generate-header \
		--c-name axis_web_assets --manual-register --target=$@.tmp $<
	$(Q)if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; echo "  GEN     $@"; fi

# The definitions Axis ships, from the directory listing, regenerated on
# every build and rewritten only when it changes.  A file whose name is not
# axis-<letters, digits and '-'>.yml stops the build here: its id must be
# the same (a test checks that), and the "axis-" prefix is what tells a
# built-in definition from one an administrator installs.  The direct sources
# of books (data/definitions/books), whose files are of another form, are
# under a prefix of their own.
$(DEFINITION_XML): FORCE | $(OUTDIR)
	$(Q)( \
		n=0; \
		echo '<?xml version="1.0" encoding="UTF-8"?>'; \
		echo '<!-- generated from $(DEFINITION_DIR); do not edit -->'; \
		echo '<gresources>'; \
		echo '  <gresource prefix="/axis/definitions">'; \
		for f in $(DEFINITION_FILES); do \
			base=$${f##*/}; \
			n=$$((n + 1)); \
			if ! printf '%s\n' "$$base" | grep -Eqx 'axis-[a-z0-9][a-z0-9-]{0,40}\.yml'; then \
				echo "$$f: bad definition file name: expected axis-NAME.yml, NAME of lower-case letters, digits and '-'" >&2; \
				exit 1; \
			fi; \
			echo "    <file>$$base</file>"; \
		done; \
		if [ $$n -eq 0 ]; then \
			echo "$(DEFINITION_DIR): no definitions found" >&2; \
			exit 1; \
		fi; \
		echo '  </gresource>'; \
		echo '  <gresource prefix="/axis/book-sources">'; \
		for f in $(BOOK_SOURCE_FILES); do \
			base=$${f##*/}; \
			if ! printf '%s\n' "$$base" | grep -Eqx 'axis-[a-z0-9][a-z0-9-]{0,40}\.yml'; then \
				echo "$$f: bad definition file name: expected axis-NAME.yml, NAME of lower-case letters, digits and '-'" >&2; \
				exit 1; \
			fi; \
			echo "    <file alias=\"$$base\">books/$$base</file>"; \
		done; \
		echo '  </gresource>'; \
		echo '</gresources>'; \
	) > $@.tmp || { rm -f $@.tmp; exit 1; }
	$(Q)if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; echo "  GEN     $@"; fi

$(DEFINITION_C): $(DEFINITION_XML) $(DEFINITION_FILES) $(BOOK_SOURCE_FILES)
	$(ECHO) "  GEN     $@"
	$(Q)$(GLIB_COMPILE_RESOURCES) --sourcedir=$(DEFINITION_DIR) --generate-source \
		--c-name axis_definitions --manual-register --target=$@ $<

$(DEFINITION_H): $(DEFINITION_XML)
	$(Q)$(GLIB_COMPILE_RESOURCES) --sourcedir=$(DEFINITION_DIR) --generate-header \
		--c-name axis_definitions --manual-register --target=$@.tmp $<
	$(Q)if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; echo "  GEN     $@"; fi

# The asset version: the first 12 hex digits of a SHA-256 over the name and
# content hash of every bundled file, so adding, removing, renaming or
# editing any of them changes it.  Rewritten only when it changes.
$(WEB_VERSION_H): $(WEB_XML) $(WEB_FILES) FORCE | $(OUTDIR)
	$(Q)rels=$$(cd $(WEB_DIR) && for f in $(WEB_FILES); do echo "$${f#$(WEB_DIR)/}"; done); \
	version=$$(cd $(WEB_DIR) && sha256sum $$rels | sha256sum | cut -c1-12); \
	{ \
		echo '/* generated from $(WEB_DIR); do not edit */'; \
		echo "#define AXIS_WEB_ASSET_VERSION \"$$version\""; \
	} > $@.tmp
	$(Q)if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; echo "  GEN     $@"; fi

# Fuzz targets: one program per tests/fuzz/fuzz-*.c, linked with the
# parsers in FUZZ_LIB_SOURCES compiled under the same instrumentation.  Each
# parser is compiled once (FUZZ_LIB_OBJECTS) for all the targets.
$(FUZZ_LIB_OBJECTS): $(FUZZ_OBJDIR)/%.o: %.c $(FUZZ_HEADERS)
	@mkdir -p $(dir $@)
	$(ECHO) "  FUZZCC  $<"
	$(Q)$(FUZZ_CC) $(FUZZ_CFLAGS) -c -o $@ $<

$(FUZZ_OUTDIR)/%: $(TESTDIR)/fuzz/%.c $(FUZZ_LIB_OBJECTS) $(FUZZ_HEADERS)
	@mkdir -p $(dir $@)
	$(ECHO) "  FUZZLD  $@"
	$(Q)$(FUZZ_CC) $(FUZZ_CFLAGS) -o $@ $< $(FUZZ_LIB_OBJECTS) $(FUZZ_LIBS)

# The target for the writer that the reader serves links htmx-glib and the
# file that writes with it (src/modules/books/axis-books-read-page.c), which
# the other targets do not: its own rule, found before the one above.
FUZZ_SERVED      := $(FUZZ_OUTDIR)/fuzz-book-chapter-served
$(FUZZ_SERVED): $(TESTDIR)/fuzz/fuzz-book-chapter-served.c $(SRCDIR)/modules/books/axis-books-read-page.c \
                $(TESTDIR)/fuzz/fuzz-book-chapter-check.h $(FUZZ_LIB_OBJECTS) $(FUZZ_HEADERS) | $(HTMX_LIB)
	@mkdir -p $(dir $@)
	$(ECHO) "  FUZZLD  $@"
	$(Q)$(FUZZ_CC) $(FUZZ_CFLAGS) -std=gnu11 $(HTMX_CFLAGS) $(shell pkg-config --cflags libsoup-3.0) -I$(TESTDIR)/fuzz -o $@ \
		$(TESTDIR)/fuzz/fuzz-book-chapter-served.c $(SRCDIR)/modules/books/axis-books-read-page.c \
		$(FUZZ_LIB_OBJECTS) $(HTMX_LIB) $(FUZZ_LIBS) $(shell pkg-config --libs libsoup-3.0)

# The target for the rule of a second copy of a book links the module's two
# files that hold it and the matcher's reading of titles
# (src/modules/books/axis-books-said.c and axis-books-match.c), whose few
# calls into the database and the metadata layer the target stands in for:
# its own rule too.
FUZZ_COPY        := $(FUZZ_OUTDIR)/fuzz-books-copy
$(FUZZ_COPY): $(TESTDIR)/fuzz/fuzz-books-copy.c $(SRCDIR)/modules/books/axis-books-said.c \
              $(SRCDIR)/modules/books/axis-books-match.c $(FUZZ_LIB_OBJECTS) $(FUZZ_HEADERS) | $(HTMX_LIB)
	@mkdir -p $(dir $@)
	$(ECHO) "  FUZZLD  $@"
	$(Q)$(FUZZ_CC) $(FUZZ_CFLAGS) -std=gnu11 $(HTMX_CFLAGS) $(shell pkg-config --cflags libsoup-3.0) -o $@ \
		$(TESTDIR)/fuzz/fuzz-books-copy.c $(SRCDIR)/modules/books/axis-books-said.c \
		$(SRCDIR)/modules/books/axis-books-match.c $(FUZZ_LIB_OBJECTS) $(FUZZ_LIBS)

# The target of the music's tag writer links the tests' own reader of tags
# (tests/axis-test-tags.c), written apart from Axis's, to check the writer's
# output by another hand: its own rule too.
FUZZ_MUSIC_TAG   := $(FUZZ_OUTDIR)/fuzz-music-tag
$(FUZZ_MUSIC_TAG): $(TESTDIR)/fuzz/fuzz-music-tag.c $(TESTDIR)/axis-test-tags.c $(TESTDIR)/axis-test-tags.h \
                   $(FUZZ_LIB_OBJECTS) $(FUZZ_HEADERS)
	@mkdir -p $(dir $@)
	$(ECHO) "  FUZZLD  $@"
	$(Q)$(FUZZ_CC) $(FUZZ_CFLAGS) -I$(TESTDIR) -o $@ $(TESTDIR)/fuzz/fuzz-music-tag.c $(TESTDIR)/axis-test-tags.c \
		$(FUZZ_LIB_OBJECTS) $(FUZZ_LIBS)

.PHONY: FORCE
FORCE:
