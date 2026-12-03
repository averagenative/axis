/*
 * axis-plugin-loadsum.c - the SHA-256 of what the loader loads of an object
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "plugin/axis-plugin-loadsum.h"

#include <elf.h>
#include <link.h>
#include <string.h>

static void
add_number(
	GChecksum *sum,
	guint64    value
){
	guint8 bytes[8];
	guint i;

	for (i = 0; i < 8; i++)
		bytes[i] = (guint8)(value >> (8 * i));
	g_checksum_update(sum, bytes, sizeof(bytes));
}

gchar *
axis_plugin_load_sha256(
	const guint8 *data,
	gsize         length
){
	g_autoptr(GChecksum) sum = NULL;
	ElfW(Ehdr) header;
	guint loaded = 0;
	guint i;

	if (data == NULL || length < sizeof(header))
		return NULL;
	memcpy(&header, data, sizeof(header));
	if (memcmp(header.e_ident, ELFMAG, SELFMAG) != 0 || header.e_phentsize != sizeof(ElfW(Phdr)) ||
	    header.e_phoff > length || (guint64)header.e_phnum * sizeof(ElfW(Phdr)) > length - header.e_phoff)
		return NULL;
	sum = g_checksum_new(G_CHECKSUM_SHA256);
	for (i = 0; i < header.e_phnum; i++) {
		ElfW(Phdr) part;

		memcpy(&part, data + header.e_phoff + i * sizeof(part), sizeof(part));
		if (part.p_type != PT_LOAD)
			continue;
		if (part.p_filesz > length || part.p_offset > length - part.p_filesz || part.p_filesz > part.p_memsz)
			return NULL;
		add_number(sum, part.p_vaddr);
		add_number(sum, part.p_memsz);
		add_number(sum, part.p_flags);
		add_number(sum, part.p_filesz);
		if (part.p_offset == 0 && part.p_filesz >= sizeof(header)) {
			/* The file's own header is loaded with the first segment: where
			 * its sections are, which strip(1) moves, is not what the loader
			 * reads, and is not summed. */
			ElfW(Ehdr) plain = header;

			plain.e_shoff = 0;
			plain.e_shnum = 0;
			plain.e_shstrndx = 0;
			g_checksum_update(sum, (const guint8 *)&plain, sizeof(plain));
			g_checksum_update(sum, data + sizeof(plain), (gssize)(part.p_filesz - sizeof(plain)));
		} else {
			g_checksum_update(sum, data + part.p_offset, (gssize)part.p_filesz);
		}
		loaded++;
	}
	if (loaded == 0)
		return NULL;
	return g_strdup(g_checksum_get_string(sum));
}
