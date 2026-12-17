#!/bin/sh
# check-book-convert.sh - libmobi and the helpers of the MOBI converter, as built
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage (make check-book-convert): CC=... LIBMOBI_FLAGS=... \
#         tests/check-book-convert.sh OUTDIR OBJECT...
#
# OBJECT... are the names of libmobi.so.0's objects (the Makefile's list
# and no-drm.o).  Checks (add-books-module, design.md section 6e, "No code
# for DRM, and how the build proves it"; tests /book-convert/helper/no-drm-code
# and /book-convert/not-in-daemon):
#
#  - the objects linked into OUTDIR/helpers/libmobi.so.0 are exactly those,
#    as the link's own list of its inputs (ld --trace, kept beside the
#    library) names them, besides the system's own start and end files;
#  - the library defines neither mobi_drm_decrypt nor mobi_drm_encrypt;
#  - the converter's objects name no symbol that begins with mobi_drm_;
#  - deps/libmobi-config/no-drm.c stops a compile with -DUSE_ENCRYPTION;
#  - axisd, axis-worker and axis-portal link neither libmobi, nor anything
#    of the converter's run, the normaliser or the mending mode's entry;
#    the normaliser does not link libmobi: the converter is the only
#    program that does;
#  - the plain helpers carry no sanitizer's runtime.

set -u

out=${1:?usage: $0 OUTDIR OBJECT...}
shift
helpers=$out/helpers
failed=0

pass() {
	echo "  ok      $1"
}

fail() {
	echo "  FAIL    $1" >&2
	failed=1
}

for tool in nm readelf; do
	command -v $tool >/dev/null 2>&1 || { echo "check-book-convert: $tool is not installed" >&2; exit 1; }
done
for f in "$helpers/libmobi.so.0" "$helpers/libmobi.so.0.inputs" "$helpers/axis-book-convert" \
	"$helpers/axis-book-normalise" "$out/axisd" "$out/axis-worker" "$out/axis-portal"; do
	[ -f "$f" ] || { echo "check-book-convert: $f is missing: build it first" >&2; exit 1; }
done

# The link's inputs: the system's files (under /usr or /lib) and the list's
# objects, nothing else.
expected=$(printf '%s\n' "$@" | sort)
linked=$(grep -v -E '^(/usr/|/lib)' "$helpers/libmobi.so.0.inputs" | sed 's#.*/##' | sort)
if [ "$linked" = "$expected" ]; then
	pass "libmobi.so.0 is linked from the list's objects and no-drm.o alone"
else
	fail "libmobi.so.0 is linked from other objects than the list's: $(echo $linked)"
fi

if nm -D --defined-only "$helpers/libmobi.so.0" | grep -Eq ' (mobi_drm_decrypt|mobi_drm_encrypt)$'; then
	fail "libmobi.so.0 defines a function that decrypts or encrypts"
else
	pass "libmobi.so.0 defines neither mobi_drm_decrypt nor mobi_drm_encrypt"
fi

drm_named=$(nm -u "$out"/helpers-obj/clients/book-convert/*.o 2>/dev/null | grep -E ' mobi_drm_' || true)
if [ -z "$drm_named" ] && ls "$out"/helpers-obj/clients/book-convert/*.o >/dev/null 2>&1; then
	pass "the converter names no function of libmobi's for DRM"
else
	fail "the converter names a function of libmobi's for DRM (or its objects are missing): $drm_named"
fi

scratch=$(mktemp -d) || exit 1
trap 'rm -rf "$scratch"' EXIT
# shellcheck disable=SC2086
if ${CC:-cc} ${LIBMOBI_FLAGS:-} -DUSE_ENCRYPTION -c -o "$scratch/no-drm.o" deps/libmobi-config/no-drm.c \
	> "$scratch/said" 2>&1; then
	fail "a build with USE_ENCRYPTION did not stop at no-drm.c"
elif grep -q 'without its code for DRM' "$scratch/said"; then
	pass "a build with USE_ENCRYPTION stops at no-drm.c"
else
	fail "a build with USE_ENCRYPTION failed, but not at no-drm.c: $(head -n 3 "$scratch/said")"
fi

# What no program of the daemon's may hold.  nm -a lists every symbol of an
# unstripped program, defined or not; libmobi's are the ones its library
# exports.
nm -D --defined-only "$helpers/libmobi.so.0" | awk '$2 ~ /^[TDBR]$/ { print $3 }' | sort -u > "$scratch/libmobi"
for program in "$out/axisd" "$out/axis-worker" "$out/axis-portal" "$helpers/axis-book-normalise"; do
	name=${program##*/}
	nm -a "$program" 2>/dev/null | awk 'NF >= 2 { print $NF }' | sort -u > "$scratch/symbols"
	shared=$(comm -12 "$scratch/libmobi" "$scratch/symbols" | head -n 3)
	if readelf -dW "$program" | grep -q 'libmobi'; then
		fail "$name links libmobi"
	elif [ -n "$shared" ]; then
		fail "$name holds functions of libmobi's: $(echo $shared)"
	else
		pass "$name does not link libmobi"
	fi
done
for program in "$out/axisd" "$out/axis-worker" "$out/axis-portal"; do
	name=${program##*/}
	held=$(nm -a "$program" 2>/dev/null | grep -E ' (axis_book_convert_|axis_book_normalise_|axis_xml_mend_)' | head -n 3)
	if [ -n "$held" ]; then
		fail "$name holds the converter's run, the normaliser or the mending mode: $(echo $held)"
	else
		pass "$name holds neither the converter's run, nor the normaliser, nor the mending mode"
	fi
done
if readelf -dW "$helpers/axis-book-convert" | grep -q 'NEEDED.*\[libmobi\.so\.0\]'; then
	pass "axis-book-convert links libmobi.so.0"
else
	fail "axis-book-convert does not link libmobi.so.0"
fi

for program in "$helpers/axis-book-convert" "$helpers/axis-book-normalise" "$helpers/libmobi.so.0"; do
	name=${program##*/}
	if readelf -dW "$program" | grep -Eq 'NEEDED.*lib(asan|ubsan|tsan|lsan)' ||
	   nm -a "$program" 2>/dev/null | grep -q '__asan_\|__ubsan_'; then
		fail "the plain $name carries a sanitizer's runtime"
	else
		pass "the plain $name carries no sanitizer's runtime"
	fi
done

if [ "$failed" = 0 ]; then
	echo "The checks of libmobi and the helpers passed."
fi
exit "$failed"
