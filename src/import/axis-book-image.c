/*
 * axis-book-image.c - what an image inside a book says of itself (see
 * axis-book-image.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "import/axis-book-image.h"

#include <string.h>

static const guint8 png_signature[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };

static guint32
be32(const guint8 *p)
{
	return ((guint32)p[0] << 24) | ((guint32)p[1] << 16) | ((guint32)p[2] << 8) | (guint32)p[3];
}

static guint16
be16(const guint8 *p)
{
	return (guint16)((p[0] << 8) | p[1]);
}

static guint32
le32(const guint8 *p)
{
	return (guint32)p[0] | ((guint32)p[1] << 8) | ((guint32)p[2] << 16) | ((guint32)p[3] << 24);
}

static guint16
le16(const guint8 *p)
{
	return (guint16)(p[0] | (p[1] << 8));
}

static guint32
le24(const guint8 *p)
{
	return (guint32)p[0] | ((guint32)p[1] << 8) | ((guint32)p[2] << 16);
}

AxisBookImageType
axis_book_image_type(
	const guint8 *bytes,
	gsize         length
){
	if (bytes == NULL)
		return AXIS_BOOK_IMAGE_NONE;
	if (length >= 3 && bytes[0] == 0xff && bytes[1] == 0xd8 && bytes[2] == 0xff)
		return AXIS_BOOK_IMAGE_JPEG;
	if (length >= 8 && memcmp(bytes, png_signature, 8) == 0)
		return AXIS_BOOK_IMAGE_PNG;
	if (length >= 6 && (memcmp(bytes, "GIF87a", 6) == 0 || memcmp(bytes, "GIF89a", 6) == 0))
		return AXIS_BOOK_IMAGE_GIF;
	if (length >= 12 && memcmp(bytes, "RIFF", 4) == 0 && memcmp(bytes + 8, "WEBP", 4) == 0)
		return AXIS_BOOK_IMAGE_WEBP;
	return AXIS_BOOK_IMAGE_NONE;
}

const gchar *
axis_book_image_content_type(AxisBookImageType type)
{
	switch (type) {
	case AXIS_BOOK_IMAGE_JPEG:
		return "image/jpeg";
	case AXIS_BOOK_IMAGE_PNG:
		return "image/png";
	case AXIS_BOOK_IMAGE_GIF:
		return "image/gif";
	case AXIS_BOOK_IMAGE_WEBP:
		return "image/webp";
	default:
		return NULL;
	}
}

/* JPEG: the first frame header (SOFn), walking the segments. */
static gboolean
read_jpeg(
	const guint8       *b,
	gsize               length,
	AxisBookImageInfo  *info,
	const gchar       **problem
){
	gsize p = 2;
	guint segments = 0;
	gsize end = MIN(length, (gsize)AXIS_BOOK_IMAGE_JPEG_WALK);

	while (p < end) {
		guint8 marker;
		guint16 size;

		if (b[p] != 0xff) {
			*problem = "its JPEG segments are broken";
			return FALSE;
		}
		while (p < end && b[p] == 0xff)
			p++;	/* fill bytes */
		if (p >= end)
			break;
		marker = b[p++];
		if (++segments > AXIS_BOOK_IMAGE_JPEG_SEGMENTS) {
			*problem = "its JPEG frame header is not within its first segments";
			return FALSE;
		}
		if (marker == 0xd8 || marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7))
			continue;	/* no length */
		if (marker == 0xd9 || marker == 0xda) {
			*problem = "its JPEG has no frame header before its data";
			return FALSE;
		}
		if (p + 2 > end) {
			break;
		}
		size = be16(b + p);
		if (size < 2) {
			*problem = "its JPEG segments are broken";
			return FALSE;
		}
		if ((marker >= 0xc0 && marker <= 0xcf) && marker != 0xc4 && marker != 0xc8 && marker != 0xcc) {
			if (size < 8 || p + 7 > end) {
				*problem = "its JPEG frame header is cut short";
				return FALSE;
			}
			info->height = be16(b + p + 3);
			info->width = be16(b + p + 5);
			return TRUE;
		}
		p += size;
	}
	*problem = "its JPEG frame header is not within its first megabyte";
	return FALSE;
}

/* PNG: IHDR, and an animated PNG's acTL among the chunks. */
static gboolean
read_png(
	const guint8       *b,
	gsize               length,
	gboolean            whole,
	AxisBookImageInfo  *info,
	const gchar       **problem
){
	gsize p;
	guint32 fc = 0;

	if (length < 33 || be32(b + 8) != 13 || memcmp(b + 12, "IHDR", 4) != 0) {
		*problem = "its PNG header is not readable";
		return FALSE;
	}
	info->width = be32(b + 16);
	info->height = be32(b + 20);
	if (!whole)
		return TRUE;
	p = 33;
	while (p + 12 <= length) {
		guint32 size = be32(b + p);

		if (memcmp(b + p + 4, "acTL", 4) == 0) {
			if (size < 8 || p + 16 > length) {
				*problem = "its PNG animation is not readable";
				return FALSE;
			}
			info->frames = be32(b + p + 8);
			if (info->frames == 0) {
				*problem = "its PNG animation is not readable";
				return FALSE;
			}
		} else if (memcmp(b + p + 4, "fcTL", 4) == 0) {
			guint64 right;
			guint64 bottom;

			if (size < 26 || p + 12 + 26 > length) {
				*problem = "its PNG animation is not readable";
				return FALSE;
			}
			/* A frame's width, height and offset: it lies in the image. */
			right = (guint64)be32(b + p + 12) + be32(b + p + 20);
			bottom = (guint64)be32(b + p + 16) + be32(b + p + 24);
			if (right > info->width || bottom > info->height) {
				*problem = "a frame of its PNG extends past its size";
				return FALSE;
			}
			info->frame_right = MAX(info->frame_right, (guint32)right);
			info->frame_bottom = MAX(info->frame_bottom, (guint32)bottom);
			info->frames = MAX(info->frames, fc + 1);
			if (++fc > AXIS_BOOK_IMAGE_MAX_FRAMES + 1) {
				*problem = "its PNG has more frames than Axis shows";
				return FALSE;
			}
		} else if (memcmp(b + p + 4, "IEND", 4) == 0) {
			return TRUE;
		}
		if ((guint64)size + 12 > length - p)
			return TRUE;	/* cut short: no more seen */
		p += (gsize)size + 12;
	}
	return TRUE;
}

/* Skips a GIF's data sub-blocks from @p: where they end, or 0 when cut. */
static gsize
gif_skip_blocks(
	const guint8 *b,
	gsize         length,
	gsize         p
){
	while (p < length) {
		guint8 n = b[p];

		if (n == 0)
			return p + 1;
		p += 1 + (gsize)n;
	}
	return 0;
}

/* GIF: the logical screen, and its image descriptors counted. */
static gboolean
read_gif(
	const guint8       *b,
	gsize               length,
	gboolean            whole,
	AxisBookImageInfo  *info,
	const gchar       **problem
){
	gsize p;
	guint32 frames = 0;

	if (length < 13) {
		*problem = "its GIF header is not readable";
		return FALSE;
	}
	info->width = le16(b + 6);
	info->height = le16(b + 8);
	if (!whole)
		return TRUE;
	p = 13;
	if (b[10] & 0x80)
		p += (gsize)3 << ((b[10] & 0x07) + 1);
	while (p < length) {
		guint8 block = b[p];

		if (block == 0x3b)
			break;
		if (block == 0x21) {
			gsize next;

			if (p + 2 > length)
				break;
			next = gif_skip_blocks(b, length, p + 2);
			if (next == 0)
				break;
			p = next;
		} else if (block == 0x2c) {
			gsize next;

			if (p + 10 > length)
				break;
			if (le16(b + p + 5) > AXIS_BOOK_IMAGE_MAX_SIDE || le16(b + p + 7) > AXIS_BOOK_IMAGE_MAX_SIDE) {
				*problem = "a frame of its GIF is larger than Axis shows";
				return FALSE;
			}
			/* A frame is drawn on the logical screen: past its edge a
			 * decoder allocates the frame's size, not the screen's. */
			if ((guint32)le16(b + p + 1) + le16(b + p + 5) > info->width ||
			    (guint32)le16(b + p + 3) + le16(b + p + 7) > info->height) {
				*problem = "a frame of its GIF extends past its screen";
				return FALSE;
			}
			info->frame_right = MAX(info->frame_right, (guint32)le16(b + p + 1) + le16(b + p + 5));
			info->frame_bottom = MAX(info->frame_bottom, (guint32)le16(b + p + 3) + le16(b + p + 7));
			if (++frames > AXIS_BOOK_IMAGE_MAX_FRAMES) {
				*problem = "its GIF has more frames than Axis shows";
				return FALSE;
			}
			next = p + 10;
			if (b[p + 9] & 0x80)
				next += (gsize)3 << ((b[p + 9] & 0x07) + 1);
			next += 1;	/* the LZW code size */
			if (next > length)
				break;
			next = gif_skip_blocks(b, length, next);
			if (next == 0)
				break;
			p = next;
		} else {
			*problem = "its GIF blocks are broken";
			return FALSE;
		}
	}
	info->frames = MAX(frames, 1);
	return TRUE;
}

/* The size that a WebP bitstream chunk (VP8 or VP8L) at @c says of itself,
 * when @n bytes of it are there: whether it was a readable one. */
static gboolean
webp_bitstream_size(
	const guint8 *c,
	gsize         n,
	guint32      *width,
	guint32      *height
){
	if (n < 8)
		return FALSE;
	if (memcmp(c, "VP8 ", 4) == 0 && n >= 8 + 10 && c[11] == 0x9d && c[12] == 0x01 && c[13] == 0x2a) {
		*width = le16(c + 14) & 0x3fff;
		*height = le16(c + 16) & 0x3fff;
		return TRUE;
	}
	if (memcmp(c, "VP8L", 4) == 0 && n >= 8 + 5 && c[8] == 0x2f) {
		guint32 bits = le32(c + 9);

		*width = (bits & 0x3fff) + 1;
		*height = ((bits >> 14) & 0x3fff) + 1;
		return TRUE;
	}
	return FALSE;
}

/* WebP: VP8, VP8L or VP8X, and an animated one's ANMF chunks counted. */
static gboolean
read_webp(
	const guint8       *b,
	gsize               length,
	gboolean            whole,
	AxisBookImageInfo  *info,
	const gchar       **problem
){
	const guint8 *c;
	guint32 size;

	if (length < 30) {
		*problem = "its WebP header is not readable";
		return FALSE;
	}
	c = b + 12;
	size = le32(c + 4);
	if (memcmp(c, "VP8 ", 4) == 0) {
		if (size < 10 || c[11] != 0x9d || c[12] != 0x01 || c[13] != 0x2a) {
			*problem = "its WebP header is not readable";
			return FALSE;
		}
		info->width = le16(c + 14) & 0x3fff;
		info->height = le16(c + 16) & 0x3fff;
		return TRUE;
	}
	if (memcmp(c, "VP8L", 4) == 0) {
		guint32 bits;

		if (size < 5 || c[8] != 0x2f) {
			*problem = "its WebP header is not readable";
			return FALSE;
		}
		bits = le32(c + 9);
		info->width = (bits & 0x3fff) + 1;
		info->height = ((bits >> 14) & 0x3fff) + 1;
		return TRUE;
	}
	if (memcmp(c, "VP8X", 4) == 0) {
		gboolean animated = (c[8] & 0x02) != 0;
		guint32 frames = 0;
		gsize p;

		if (size < 10) {
			*problem = "its WebP header is not readable";
			return FALSE;
		}
		info->width = le24(c + 12) + 1;
		info->height = le24(c + 15) + 1;
		if (!whole)
			return TRUE;
		p = 12 + 8 + (gsize)size + (size & 1);
		while (p + 8 <= length) {
			guint32 n = le32(b + p + 4);
			guint32 w;
			guint32 h;
			gsize avail = (guint64)n + 8 > length - p ? length - p : (gsize)n + 8;

			/* A still image in the extended format: its bitstream is the
			 * canvas, and no larger. */
			if (!animated && webp_bitstream_size(b + p, avail, &w, &h) && (w > info->width || h > info->height)) {
				*problem = "a bitstream of its WebP extends past its canvas";
				return FALSE;
			}
			if (animated && memcmp(b + p, "ANMF", 4) == 0) {
				if (++frames > AXIS_BOOK_IMAGE_MAX_FRAMES) {
					*problem = "its WebP has more frames than Axis shows";
					return FALSE;
				}
				if (n >= 16 && avail >= 8 + 16) {
					/* The offset (in twos), the size less one, a 24 bit each. */
					guint64 right = (guint64)le24(b + p + 8) * 2 + le24(b + p + 14) + 1;
					guint64 bottom = (guint64)le24(b + p + 11) * 2 + le24(b + p + 17) + 1;

					if (right > info->width || bottom > info->height) {
						*problem = "a frame of its WebP extends past its canvas";
						return FALSE;
					}
					info->frame_right = MAX(info->frame_right, (guint32)right);
					info->frame_bottom = MAX(info->frame_bottom, (guint32)bottom);
					/* The frame's own bitstream, after its optional ALPH. */
					{
						gsize q = p + 8 + 16;
						gsize end = p + avail;

						if (q + 8 <= end && memcmp(b + q, "ALPH", 4) == 0) {
							guint32 an = le32(b + q + 4);

							if ((guint64)an + 8 + (an & 1) <= end - q)
								q += 8 + (gsize)an + (an & 1);
						}
						if (q < end && webp_bitstream_size(b + q, end - q, &w, &h) &&
						    (w > right - (guint64)le24(b + p + 8) * 2 || h > bottom - (guint64)le24(b + p + 11) * 2)) {
							*problem = "a frame of its WebP is larger than its place";
							return FALSE;
						}
					}
				}
			}
			if ((guint64)n + 8 + (n & 1) > length - p)
				break;
			p += 8 + (gsize)n + (n & 1);
		}
		info->frames = MAX(frames, 1);
		return TRUE;
	}
	*problem = "its WebP header is not readable";
	return FALSE;
}

gboolean
axis_book_image_read(
	const guint8       *bytes,
	gsize               length,
	gboolean            whole,
	AxisBookImageInfo  *info,
	const gchar       **problem
){
	gboolean ok = FALSE;
	guint64 pixels;

	memset(info, 0, sizeof(*info));
	info->frames = 1;
	*problem = NULL;
	if (whole && length > AXIS_BOOK_IMAGE_MAX_BYTES) {
		*problem = "it is larger than Axis shows";
		return FALSE;
	}
	info->type = axis_book_image_type(bytes, length);
	switch (info->type) {
	case AXIS_BOOK_IMAGE_JPEG:
		ok = read_jpeg(bytes, length, info, problem);
		break;
	case AXIS_BOOK_IMAGE_PNG:
		ok = read_png(bytes, length, whole, info, problem);
		break;
	case AXIS_BOOK_IMAGE_GIF:
		ok = read_gif(bytes, length, whole, info, problem);
		break;
	case AXIS_BOOK_IMAGE_WEBP:
		ok = read_webp(bytes, length, whole, info, problem);
		break;
	default:
		*problem = "its first bytes are not those of a JPEG, a PNG, a GIF or a WebP";
		break;
	}
	if (!ok)
		return FALSE;
	pixels = (guint64)info->width * info->height;
	if (info->width == 0 || info->height == 0) {
		*problem = "its dimensions are not readable";
		return FALSE;
	}
	if (info->width > AXIS_BOOK_IMAGE_MAX_SIDE || info->height > AXIS_BOOK_IMAGE_MAX_SIDE ||
	    pixels > AXIS_BOOK_IMAGE_MAX_PIXELS) {
		*problem = "it is larger than Axis shows";
		return FALSE;
	}
	if (info->frames > AXIS_BOOK_IMAGE_MAX_FRAMES || pixels * info->frames > AXIS_BOOK_IMAGE_MAX_FRAME_PIXELS) {
		*problem = "it has more frames than Axis shows";
		return FALSE;
	}
	return TRUE;
}
