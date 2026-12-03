/*
 * axis-plugin-compile.c - a plugin's C source made into a shared object
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "plugin/axis-plugin-compile.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <crispy.h>
#include <glib/gstdio.h>

#include "core/axis-error.h"
#include "plugin/include/axis-plugin.h"
#include "probe/axis-probe-run.h"

#define DEFAULT_CC      "/usr/bin/gcc"
#define PKG_CONFIG      "/usr/bin/pkg-config"
#define OUTPUT_CAP      65536
#define SHOWN_CAP       4000
#define OBJECT_CAP      (64 * 1024 * 1024)
#define MEMORY_CAP      (G_GUINT64_CONSTANT(4) * 1024 * 1024 * 1024)
#define COMPILE_MS      120000

/* What a source may ask for.  Every one is a library whose headers the
 * plugin image has or an administrator installed. */

/* ── The backend ────────────────────────────────────────────────── */

#define AXIS_TYPE_CC (axis_cc_get_type())
G_DECLARE_FINAL_TYPE(AxisCc, axis_cc, AXIS, CC, GObject)

struct _AxisCc
{
	GObject       parent_instance;
	gchar        *cc;
	gchar        *version;
	gchar        *base;       /* what the compile depends on, for the key */
	gchar       **arguments;  /* of this compile, beside the fixed ones */
	const gchar  *deps;       /* where the compile says what it read */
	const gchar  *dir;        /* the compile's private folder: it writes there only */
	const gchar  *include_dir; /* what it reads beside the system's files */
	guint         timeout_ms;
	GCancellable *cancellable;
};

static void axis_cc_iface_init(CrispyCompilerInterface *iface);

G_DEFINE_FINAL_TYPE_WITH_CODE(AxisCc, axis_cc, G_TYPE_OBJECT,
	G_IMPLEMENT_INTERFACE(CRISPY_TYPE_COMPILER, axis_cc_iface_init))

struct _AxisPluginCompiler
{
	GMutex               lock; /* one compile at a time */
	AxisCc              *cc;
	CrispyCacheProvider *cache;
	gchar               *include_dir;
	gchar               *cache_dir;
};

/* Runs @argv; its standard output when it exits with 0. */
static gchar *
run(
	const gchar *const  *argv,
	guint                timeout_ms,
	GCancellable        *cancellable,
	const gchar         *dir,
	const gchar         *include_dir,
	const gchar         *what,
	GError             **error
){
	g_autofree gchar *tmpdir = dir != NULL ? g_strconcat("TMPDIR=", dir, NULL) : NULL;
	const gchar *environment[2] = { tmpdir, NULL };
	const gchar *read[2] = { include_dir, NULL };
	AxisProbeRunSpec spec;
	AxisProbeRunResult result;
	g_autofree gchar *text = NULL;

	memset(&spec, 0, sizeof(spec));
	spec.argv = argv;
	spec.fd = -1;
	spec.timeout_ms = timeout_ms;
	spec.output_cap = OUTPUT_CAP;
	spec.error_cap = OUTPUT_CAP;
	spec.cancellable = cancellable;
	spec.memory_limit = MEMORY_CAP;
	/* The compiler writes its private folder, and its temporary files go
	 * there too; it reads the system's files and the plugin header, and has
	 * no network (axis-sandbox.h).  pkg-config and the version query only
	 * read. */
	spec.working_directory = dir != NULL ? dir : "/";
	spec.environment = dir != NULL ? environment : NULL;
	spec.sandbox.profile = dir != NULL ? AXIS_SANDBOX_COMPILE : AXIS_SANDBOX_PROBE;
	spec.sandbox.read = include_dir != NULL ? read : NULL;
	spec.file_size_limit = OBJECT_CAP;
	axis_probe_run(&spec, &result);
	if (result.status == AXIS_PROBE_RUN_OK) {
		text = g_strndup(result.output->len > 0 ? (const gchar *)result.output->data : "", result.output->len);
	} else {
		g_autofree gchar *raw = g_strndup(result.errors->len > 0 ? (const gchar *)result.errors->data : "", MIN(result.errors->len, SHOWN_CAP));
		g_autofree gchar *said = g_utf8_make_valid(raw, -1);

		gboolean late = result.status == AXIS_PROBE_RUN_TIMEOUT;

		g_set_error(error, late ? G_IO_ERROR : AXIS_ERROR, late ? (gint)G_IO_ERROR_TIMED_OUT : (gint)AXIS_ERROR_FAILED,
			"%s did not succeed: %s%s%s", what, result.message != NULL ? result.message : axis_probe_run_status_describe(result.status),
			*said != '\0' ? "\n" : "", said);
	}
	axis_probe_run_result_clear(&result);
	return g_steal_pointer(&text);
}

static const gchar *
cc_get_version(CrispyCompiler *compiler)
{
	return AXIS_CC(compiler)->version;
}

static const gchar *
cc_get_base_flags(CrispyCompiler *compiler)
{
	return AXIS_CC(compiler)->base;
}

static gboolean
cc_compile_shared(
	CrispyCompiler  *compiler,
	const gchar     *source_path,
	const gchar     *output_path,
	const gchar     *extra_flags,
	GError         **error
){
	static const gchar *const fixed[] = {
		"-std=gnu99", "-shared", "-fPIC", "-O2", "-g", "-Wall", "-fstack-protector-strong", "-fstack-clash-protection",
		"-fno-omit-frame-pointer", "-D_FORTIFY_SOURCE=2", NULL
	};
	AxisCc *self = AXIS_CC(compiler);
	g_autoptr(GPtrArray) argv = g_ptr_array_new();
	g_autofree gchar *said = NULL;
	guint i;

	g_ptr_array_add(argv, self->cc);
	for (i = 0; fixed[i] != NULL; i++)
		g_ptr_array_add(argv, (gpointer)fixed[i]);
	if (self->deps != NULL) {
		g_ptr_array_add(argv, (gpointer)"-MD");
		g_ptr_array_add(argv, (gpointer)"-MF");
		g_ptr_array_add(argv, (gpointer)self->deps);
	}
	g_ptr_array_add(argv, (gpointer)"-o");
	g_ptr_array_add(argv, (gpointer)output_path);
	g_ptr_array_add(argv, (gpointer)source_path);
	for (i = 0; self->arguments != NULL && self->arguments[i] != NULL; i++)
		g_ptr_array_add(argv, self->arguments[i]);
	/* After the libraries: a name nothing defines fails here and not at the
	 * first call of it. */
	g_ptr_array_add(argv, (gpointer)"-Wl,-z,defs,-z,relro,-z,now,-z,noexecstack");
	g_ptr_array_add(argv, NULL);
	said = run((const gchar *const *)argv->pdata, self->timeout_ms, self->cancellable, self->dir, self->include_dir,
		"The compiler", error);
	return said != NULL;
}

static gboolean
cc_compile_executable(
	CrispyCompiler  *compiler,
	const gchar     *source_path,
	const gchar     *output_path,
	const gchar     *extra_flags,
	GError         **error
){
	g_set_error_literal(error, AXIS_ERROR, AXIS_ERROR_FAILED, "A plugin is not a program.");
	return FALSE;
}

static void
axis_cc_iface_init(CrispyCompilerInterface *iface)
{
	iface->get_version = cc_get_version;
	iface->get_base_flags = cc_get_base_flags;
	iface->compile_shared = cc_compile_shared;
	iface->compile_executable = cc_compile_executable;
}

static void
axis_cc_finalize(GObject *object)
{
	AxisCc *self = AXIS_CC(object);

	g_free(self->cc);
	g_free(self->version);
	g_free(self->base);
	g_strfreev(self->arguments);
	G_OBJECT_CLASS(axis_cc_parent_class)->finalize(object);
}

static void
axis_cc_class_init(AxisCcClass *klass)
{
	G_OBJECT_CLASS(klass)->finalize = axis_cc_finalize;
}

static void
axis_cc_init(AxisCc *self)
{
	self->timeout_ms = COMPILE_MS;
}

/* ── The compiler ───────────────────────────────────────────────── */

AxisPluginCompiler *
axis_plugin_compiler_new(
	const gchar  *cc,
	const gchar  *include_dir,
	const gchar  *cache_dir,
	GError      **error
){
	AxisPluginCompiler *self;
	const gchar *argv[3];
	g_autofree gchar *version = NULL;
	gchar *end;

	if (cc == NULL)
		cc = DEFAULT_CC;
	if (!g_file_test(cc, G_FILE_TEST_IS_EXECUTABLE)) {
		g_set_error(error, AXIS_ERROR, AXIS_ERROR_CONFIG, "This image has no compiler (%s). Put a built plugin (.so) "
			"there, or use the image for plugin authors.", cc);
		return NULL;
	}
	argv[0] = cc;
	argv[1] = "--version";
	argv[2] = NULL;
	version = run(argv, 10000, NULL, NULL, NULL, "The compiler", error);
	if (version == NULL)
		return NULL;
	if ((end = strchr(version, '\n')) != NULL)
		*end = '\0';
	self = g_new0(AxisPluginCompiler, 1);
	g_mutex_init(&self->lock);
	self->cc = g_object_new(AXIS_TYPE_CC, NULL);
	self->cc->cc = g_strdup(cc);
	self->cc->version = g_steal_pointer(&version);
	self->cc->base = g_strdup("");
	self->include_dir = g_strdup(include_dir);
	self->cache_dir = g_strdup(cache_dir);
	self->cache = CRISPY_CACHE_PROVIDER(crispy_file_cache_new_with_dir(cache_dir));
	return self;
}

void
axis_plugin_compiler_free(AxisPluginCompiler *self)
{
	if (self == NULL)
		return;
	g_clear_object(&self->cache);
	g_clear_object(&self->cc);
	g_free(self->include_dir);
	g_free(self->cache_dir);
	g_mutex_clear(&self->lock);
	g_free(self);
}

void
axis_plugin_compiler_set_timeout(
	AxisPluginCompiler *self,
	guint               timeout_ms
){
	g_mutex_lock(&self->lock);
	self->cc->timeout_ms = timeout_ms;
	g_mutex_unlock(&self->lock);
}

guint
axis_plugin_compiler_get_timeout(AxisPluginCompiler *self)
{
	guint timeout_ms;

	g_mutex_lock(&self->lock);
	timeout_ms = self->cc->timeout_ms;
	g_mutex_unlock(&self->lock);
	return timeout_ms;
}

static gboolean
prepare(
	AxisPluginCompiler  *self,
	GBytes              *source,
	gchar              **flags,
	GError             **error
){
	gsize length = 0;
	const gchar *text = g_bytes_get_data(source, &length);
	g_auto(GStrv) packages = NULL;
	g_autoptr(GPtrArray) argv = g_ptr_array_new();
	g_autoptr(GString) line = g_string_new(NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *api = NULL;
	g_autofree gchar *header = NULL;
	g_autofree gchar *hash = NULL;
	gsize api_length = 0;
	guint i;

	/* crispy's own line is run by a shell at each compile. */
	if (g_strstr_len(text, (gssize)length, "CRISPY_PARAMS") != NULL) {
		g_set_error_literal(error, AXIS_ERROR, AXIS_ERROR_CONFIG,
			"The source has CRISPY_PARAMS, which Axis does not run. Name packages with AXIS_PLUGIN_PKGS.");
		return FALSE;
	}
	packages = axis_plugin_compile_packages(text, length, error);
	if (packages == NULL)
		return FALSE;
	g_ptr_array_add(argv, (gpointer)PKG_CONFIG);
	g_ptr_array_add(argv, (gpointer)"--cflags");
	g_ptr_array_add(argv, (gpointer)"--libs");
	for (i = 0; packages[i] != NULL; i++)
		g_ptr_array_add(argv, packages[i]);
	g_ptr_array_add(argv, NULL);
	said = run((const gchar *const *)argv->pdata, 10000, self->cc->cancellable, NULL, NULL, "pkg-config", error);
	if (said == NULL)
		return FALSE;
	g_string_append(line, said);
	for (i = 0; i < line->len; i++) {
		if (line->str[i] == '\n')
			line->str[i] = ' ';
	}
	g_clear_pointer(&self->cc->arguments, g_strfreev);
	if (!g_shell_parse_argv(line->str, NULL, &self->cc->arguments, error))
		return FALSE;
	{
		g_autoptr(GPtrArray) all = g_ptr_array_new();

		g_ptr_array_add(all, g_strconcat("-I", self->include_dir, NULL));
		for (i = 0; self->cc->arguments[i] != NULL; i++)
			g_ptr_array_add(all, self->cc->arguments[i]);
		g_ptr_array_add(all, NULL);
		g_free(self->cc->arguments);
		self->cc->arguments = (gchar **)g_ptr_array_steal(all, NULL);
	}
	/* The key: crispy's does not look into headers of the system, so what
	 * the plugin is compiled against is named by its content. */
	header = g_build_filename(self->include_dir, "axis-plugin.h", NULL);
	if (!g_file_get_contents(header, &api, &api_length, error))
		return FALSE;
	hash = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)api, api_length);
	*flags = g_strdup_printf("abi=%d api=%s glib=%u.%u %s", AXIS_PLUGIN_ABI, hash, glib_major_version,
		glib_minor_version, line->str);
	return TRUE;
}

gchar *
axis_plugin_compiler_get_key(
	AxisPluginCompiler  *self,
	GBytes              *source,
	GCancellable        *cancellable,
	GError             **error
){
	g_autofree gchar *flags = NULL;
	g_autofree gchar *key = NULL;
	gsize length = 0;
	const gchar *text = g_bytes_get_data(source, &length);

	if (length == 0) {
		g_set_error_literal(error, AXIS_ERROR, AXIS_ERROR_CONFIG, "The source is empty.");
		return NULL;
	}
	g_mutex_lock(&self->lock);
	self->cc->cancellable = cancellable;
	if (prepare(self, source, &flags, error))
		key = crispy_cache_provider_compute_hash(self->cache, text, (gssize)length, flags, self->cc->version);
	self->cc->cancellable = NULL;
	g_mutex_unlock(&self->lock);
	return g_steal_pointer(&key);
}

/* Whether all that was included belongs to the system or to Axis: another
 * file is not what was approved, and may change. */
static gboolean
includes_fit(
	AxisPluginCompiler  *self,
	const gchar         *dir,
	const gchar         *deps,
	GError             **error
){
	g_autofree gchar *text = NULL;
	g_autofree gchar *own = g_strconcat(dir, "/", NULL);
	g_autofree gchar *include = g_strconcat(self->include_dir, "/", NULL);
	g_auto(GStrv) words = NULL;
	gchar *colon;
	guint i;

	if (!g_file_get_contents(deps, &text, NULL, error))
		return FALSE;
	colon = strchr(text, ':');
	words = g_strsplit_set(colon != NULL ? colon + 1 : text, " \n\\", -1);
	for (i = 0; words[i] != NULL; i++) {
		g_autofree gchar *real = NULL;

		if (*words[i] == '\0' || g_str_has_prefix(words[i], own) || (g_str_has_prefix(words[i], include) &&
		    strcmp(words[i] + strlen(include), "axis-plugin.h") == 0))
			continue;
		real = realpath(words[i], NULL);
		if (real != NULL && (g_str_has_prefix(real, "/usr/include/") || g_str_has_prefix(real, "/usr/lib/") ||
		     g_str_has_prefix(real, "/usr/lib64/")))
			continue;
		{
			g_autofree gchar *shown = axis_plugin_clean(words[i], 300, FALSE);

			g_set_error(error, AXIS_ERROR, AXIS_ERROR_CONFIG, "It includes %s, which is not a part of what you approved "
				"and not a header of the system.", shown);
		}
		return FALSE;
	}
	return TRUE;
}

GBytes *
axis_plugin_compiler_build(
	AxisPluginCompiler  *self,
	const gchar         *name,
	GBytes              *source,
	guint                timeout_ms,
	GCancellable        *cancellable,
	GError             **error
){
	/* Not where others are: in a folder of its own mode, on a sticky one. */
	g_autofree gchar *dir = g_strdup("/tmp/axis-compile-XXXXXX");
	g_autofree gchar *flags = NULL;
	g_autofree gchar *copy = NULL;
	g_autofree gchar *object = NULL;
	g_autofree gchar *deps = NULL;
	g_autoptr(GBytes) done = NULL;
	guint usual;
	gsize length = 0;
	const gchar *text = g_bytes_get_data(source, &length);

	if (length == 0) {
		g_set_error_literal(error, AXIS_ERROR, AXIS_ERROR_CONFIG, "The source is empty.");
		return NULL;
	}
	if (g_mkdtemp_full(dir, 0700) == NULL) {
		g_set_error(error, AXIS_ERROR, AXIS_ERROR_CONFIG, "There is no place to compile it in: %s", g_strerror(errno));
		return NULL;
	}
	copy = g_build_filename(dir, "plugin.c", NULL);
	object = g_build_filename(dir, "plugin.so", NULL);
	deps = g_build_filename(dir, "plugin.d", NULL);
	g_mutex_lock(&self->lock);
	/* Read under the lock: another build lowers it while it runs. */
	usual = self->cc->timeout_ms;
	self->cc->cancellable = cancellable;
	if (timeout_ms != 0)
		self->cc->timeout_ms = MIN(timeout_ms, usual);
	self->cc->deps = deps;
	self->cc->dir = dir;
	self->cc->include_dir = self->include_dir;
	if (prepare(self, source, &flags, error) &&
	    g_file_set_contents_full(copy, text, (gssize)length, G_FILE_SET_CONTENTS_NONE, 0600, error) &&
	    crispy_compiler_compile_shared(CRISPY_COMPILER(self->cc), copy, object, NULL, error) &&
	    includes_fit(self, dir, deps, error)) {
		g_autofree gchar *data = NULL;
		gsize size = 0;

		if (g_file_get_contents(object, &data, &size, error))
			done = g_bytes_new_take(g_steal_pointer(&data), size);
	}
	self->cc->deps = NULL;
	self->cc->dir = NULL;
	self->cc->cancellable = NULL;
	self->cc->timeout_ms = usual;
	g_mutex_unlock(&self->lock);
	(void)g_unlink(copy);
	(void)g_unlink(object);
	(void)g_unlink(deps);
	(void)g_rmdir(dir);
	return g_steal_pointer(&done);
}
