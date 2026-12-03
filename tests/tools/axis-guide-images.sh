#!/bin/sh
# axis-guide-images.sh - the user guide's images, taken from the demo instance
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: tests/tools/axis-guide-images.sh [DESTDIR]
#
# Run from the top of the repository, after building the demo
# (`make guide-images` builds it and runs this).  Runs the demo of
# tests/tools/axis-demo.c three times through tests/tools/axis-demo-shots.sh
# (the scene "setup"; the scene "empty" with three made-up notices; the
# scene "full"), each with its own throwaway PostgreSQL and its own port on
# 127.0.0.1, and takes the pages it names "guide-*" at 1280x800 in the
# default theme.  Each image is the part of its page the demo's page list
# asks for (docs/SCREENSHOTS.md), reduced to 256 colours and written to
# DESTDIR (default docs/images) as NN-name.png, from the demo's name
# guide-NN-name.  The work is done in build/guide-images, which is removed
# at the end unless AXIS_GUIDE_KEEP=1.
#
# It needs what axis-demo-shots.sh needs (podman or docker, Google Chrome)
# and Python's PIL (python3-pillow) for the colours.  It writes nothing
# outside DESTDIR and build/guide-images.

set -u

dest=${1:-docs/images}
work=build/guide-images

if ! python3 -I -c 'import PIL' 2>/dev/null; then
	echo "axis-guide-images: Python's PIL is needed (python3-pillow)" >&2
	exit 1
fi
rm -rf "$work"
mkdir -p "$work" "$dest" || exit 1

status=0
for run in setup:0 empty:3 full:0; do
	scene=${run%%:*}
	notices=${run#*:}
	echo "axis-guide-images: the scene $scene"
	if ! AXIS_DEMO_ATTENTION=$notices tests/tools/axis-demo-shots.sh "$work/$scene" "$scene" --widths 1280x800 \
		--tiles 0 --only 'guide-*' >"$work/$scene.log" 2>&1; then
		echo "axis-guide-images: the scene $scene failed; see $work/$scene.log" >&2
		status=1
	fi
done

# The pages of the plugins: without the namespace, where the folders on the way
# to a plugin belong to nobody, and Axis reads no plugin from such a place.
echo "axis-guide-images: the plugins"
if ! AXIS_DEMO_NO_NAMESPACE=1 tests/tools/axis-demo-shots.sh "$work/plugins" full --widths 1280x800 \
	--tiles 0 --only 'guide-24-*,guide-25-*' >"$work/plugins.log" 2>&1; then
	echo "axis-guide-images: the plugins failed; see $work/plugins.log" >&2
	status=1
fi

python3 -I - "$work" "$dest" <<'EOF' || status=1
import glob
import os
import re
import sys

from PIL import Image

work, dest = sys.argv[1], sys.argv[2]
made = 0
for scene in ("setup", "empty", "full", "plugins"):
    for full in sorted(glob.glob(os.path.join(work, scene, "guide-*-1280x800-full.png"))):
        name = re.sub(r"^guide-|-1280x800-full\.png$", "", os.path.basename(full))
        clip = full.replace("-full.png", "-clip.png")
        source = clip if os.path.exists(clip) else full
        image = Image.open(source).convert("RGB")
        # The colours of a dark page fit in 256: a tenth of the bytes.
        image = image.quantize(colors=256, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
        target = os.path.join(dest, name + ".png")
        image.save(target, optimize=True)
        size = os.path.getsize(target)
        made += 1
        print(f"{target}: {image.size[0]}x{image.size[1]}, {size // 1024} KiB"
              + ("" if source == clip else " (the whole page: no clip was asked for)"))
print(f"axis-guide-images: {made} images in {dest}")
EOF

if [ "${AXIS_GUIDE_KEEP:-}" != 1 ]; then
	rm -rf "$work"
fi
exit $status
