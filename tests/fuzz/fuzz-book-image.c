/*
 * fuzz-book-image.c - libFuzzer target for the reader of an image's header
 * inside a book (import/axis-book-image.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is an image's bytes.  Whatever they are, the reader returns
 * without crashing, reading past them or taking long, and:
 *
 *  - an image it passes has the type its first bytes show (JPEG FF D8 FF,
 *    PNG's signature, GIF87a or GIF89a, RIFF....WEBP), the content type of
 *    that type, a width and a height from 1 to 10,000 with at most 40
 *    million pixels, 1 to 1,000 frames, and width times height times frames
 *    at most 400 million;
 *  - no frame of an image it passes lies outside the width and height
 *    counted, its offset included (the edges the reader reports, and for a
 *    GIF an independent walk of its descriptors);
 *  - an image it refuses says why;
 *  - read from its first AXIS_BOOK_IMAGE_HEAD_BYTES only (as a page's budget
 *    reads it), an image it passed whole has the same type and dimensions.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "import/axis-book-image.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* Every image descriptor of a GIF that was passed, by a walk of its own:
 * whether none extends past the logical screen. */
static int
gif_frames_inside(const uint8_t *b, size_t length)
{
	size_t p = 13;

	if (length < 13)
		return 1;
	if (b[10] & 0x80)
		p += (size_t)3 << ((b[10] & 0x07) + 1);
	while (p < length && b[p] != 0x3b) {
		size_t q;

		if (b[p] == 0x21)
			q = p + 2;
		else if (b[p] == 0x2c) {
			unsigned left, top, w, h;

			if (p + 10 > length)
				return 1;
			left = b[p + 1] | (b[p + 2] << 8);
			top = b[p + 3] | (b[p + 4] << 8);
			w = b[p + 5] | (b[p + 6] << 8);
			h = b[p + 7] | (b[p + 8] << 8);
			if (left + w > (unsigned)(b[6] | (b[7] << 8)) || top + h > (unsigned)(b[8] | (b[9] << 8)))
				return 0;
			q = p + 10;
			if (b[p + 9] & 0x80)
				q += (size_t)3 << ((b[p + 9] & 0x07) + 1);
			q += 1;
		} else
			return 1;
		while (q < length && b[q] != 0)
			q += 1 + (size_t)b[q];
		p = q + 1;
	}
	return 1;
}

#define FAIL(why) do { fprintf(stderr, "fuzz-book-image: %s\n", why); abort(); } while (0)

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	AxisBookImageInfo info;
	AxisBookImageInfo head;
	const gchar *problem = NULL;
	const gchar *head_problem = NULL;
	gboolean ok;
	gboolean head_ok;
	guint64 pixels;

	if (size > AXIS_BOOK_IMAGE_MAX_BYTES)
		return 0;
	ok = axis_book_image_read(data, size, TRUE, &info, &problem);
	if (!ok) {
		if (problem == NULL)
			FAIL("a refusal without a reason");
		return 0;
	}
	if (info.type != axis_book_image_type(data, size) || info.type == AXIS_BOOK_IMAGE_NONE ||
	    axis_book_image_content_type(info.type) == NULL)
		FAIL("a type other than its first bytes show");
	if ((info.type == AXIS_BOOK_IMAGE_JPEG) != (size >= 3 && data[0] == 0xff && data[1] == 0xd8 && data[2] == 0xff))
		FAIL("a JPEG without JPEG's first bytes");
	pixels = (guint64)info.width * info.height;
	if (info.width < 1 || info.height < 1 || info.width > AXIS_BOOK_IMAGE_MAX_SIDE ||
	    info.height > AXIS_BOOK_IMAGE_MAX_SIDE || pixels > AXIS_BOOK_IMAGE_MAX_PIXELS)
		FAIL("dimensions out of their bounds");
	if (info.frames < 1 || info.frames > AXIS_BOOK_IMAGE_MAX_FRAMES || pixels * info.frames >
	    AXIS_BOOK_IMAGE_MAX_FRAME_PIXELS)
		FAIL("frames out of their bounds");
	if (info.frame_right > info.width || info.frame_bottom > info.height)
		FAIL("a frame outside the size counted");
	if (info.type == AXIS_BOOK_IMAGE_GIF && !gif_frames_inside(data, size))
		FAIL("a GIF frame outside its screen");
	head_ok = axis_book_image_read(data, MIN(size, (size_t)AXIS_BOOK_IMAGE_HEAD_BYTES), FALSE, &head, &head_problem);
	if (!head_ok || head.type != info.type || head.width != info.width || head.height != info.height)
		FAIL("its start read alone says another thing");
	return 0;
}
