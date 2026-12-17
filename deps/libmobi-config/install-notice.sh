#!/bin/sh
# install-notice.sh - libmobi's licence, notice and source, installed beside Axis
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage (from the repository's root, as `make install` runs it):
#   sh deps/libmobi-config/install-notice.sh DEST
#
# DEST is $(PREFIX)/share/doc/axis/third-party/libmobi.  It gets libmobi's
# COPYING (the LGPL-3.0), GPL-3.0.txt, Axis's NOTICE and configuration header,
# the patches, the pin, and under source/ the files of the pin's list as
# libmobi gives them, which with the patches are the sources built (books
# design, section 6e, "Install").  Not the pin's test file.

set -eu

dest=${1:?usage: $0 DEST}
install -d -m 0755 "$dest" "$dest/patches" "$dest/source"
install -m 0644 deps/libmobi/COPYING "$dest/COPYING"
install -m 0644 deps/libmobi-config/GPL-3.0.txt "$dest/GPL-3.0.txt"
install -m 0644 deps/libmobi-config/NOTICE "$dest/NOTICE"
install -m 0644 deps/libmobi-config/config.h "$dest/config.h"
install -m 0644 deps/libmobi.pin "$dest/libmobi.pin"
for patch in deps/patches/libmobi/*.patch; do
	[ -f "$patch" ] && install -m 0644 "$patch" "$dest/patches/"
done
# The pin's files up to its line "test", by their paths under deps/libmobi.
sed '/^test$/q' deps/libmobi.pin | grep -E '^[0-9a-f]{64}  deps/libmobi/' | sed 's#^[0-9a-f]*  deps/libmobi/##' |
while read -r file; do
	install -D -m 0644 "deps/libmobi/$file" "$dest/source/$file"
done
