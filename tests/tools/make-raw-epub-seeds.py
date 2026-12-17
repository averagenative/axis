#!/usr/bin/env python3
# make-raw-epub-seeds.py - made-up raw EPUBs, as libmobi's tool writes them,
# for the normaliser of the MOBI converter
# SPDX-License-Identifier: AGPL-3.0-or-later
#
#   python3 -I tests/tools/make-raw-epub-seeds.py           writes them
#   python3 -I tests/tools/make-raw-epub-seeds.py --check   checks that what is
#                                                           committed is what it writes
#
# Writes tests/fuzz/corpus/fuzz-book-normalise/, the seeds of the normaliser's
# fuzz target, which /book-normalise/text-kept also runs (add-books-module,
# design.md section 6e; task 13.7), from nothing but the made-up text below:
# each construct of libmobi's output (old Mobipocket HTML without a namespace,
# with mbp:pagebreak, filepos anchors, names in capitals, unclosed br, img and
# hr, references to 128 to 159, an XML declaration inside, tags ended in the
# wrong order, unknown elements and prefixes, tables with loose content; KF8
# parts of XHTML with images and contents) and hostile forms (two ZIP bombs, a
# name with "..", an entity, a part past the bounds, a file cut short).
#
# Every title, author and word is made up.  The same run writes the same
# bytes: the ZIP is written here, its entries stored, and the bombs' deflate
# streams are made by hand, so that no build of zlib changes a byte.

import os
import struct
import sys
import tempfile
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CORPUS = "tests/fuzz/corpus/fuzz-book-normalise"

GIF = bytes.fromhex("47494638396101000100800000000000ffffff21f90401000000002c00000000010001000002024401003b")
PNG = (b"\x89PNG\r\n\x1a\n" + struct.pack(">I", 13) + b"IHDR" + struct.pack(">IIBBBBB", 2, 2, 8, 6, 0, 0, 0) +
       b"\x00\x00\x00\x00" + b"\x00\x00\x00\x00IEND\xae\x42\x60\x82")
JPEG = b"\xff\xd8" + bytes([0xFF, 0xC0, 0, 11, 8, 0, 3, 0, 4, 1, 0]) + b"\xff\xd9"
BMP = b"BM" + bytes(12)

CONTAINER = (b'<?xml version="1.0"?>\n<container version="1.0" '
             b'xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile '
             b'full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/></rootfiles></container>\n')


# ── A ZIP of Axis's tests ──────────────────────────────────────────

def zip_bytes(entries):
    """entries: (name, data, method, stated_size, compressed), in order; a
    stated size of None is the data's length, compressed None is data."""
    out = bytearray()
    central = bytearray()
    for name, data, method, stated, packed in entries:
        name = name.encode("utf-8")
        body = data if packed is None else packed
        size = len(data) if stated is None else stated
        crc = zlib.crc32(data) & 0xFFFFFFFF
        offset = len(out)
        out += struct.pack("<IHHHHHIIIHH", 0x04034B50, 20, 0, method, 0, 0x21, crc, len(body), size, len(name), 0)
        out += name + body
        central += struct.pack("<IHHHHHHIIIHHHHHII", 0x02014B50, 20, 20, 0, method, 0, 0x21, crc, len(body), size,
                               len(name), 0, 0, 0, 0, 0, offset)
        central += name
    end = struct.pack("<IHHHHIIH", 0x06054B50, 0, 0, len(entries), len(entries), len(central), len(out), 0)
    return bytes(out + central + end)


def stored(name, data):
    return (name, data, 0, None, None)


def opf(items, spine, toc=None, metadata=b""):
    manifest = b"".join(b'<item id="%s" href="%s" media-type="%s"/>' % (i, h, m) for i, h, m in items)
    refs = b"".join(b'<itemref idref="%s"/>' % s for s in spine)
    toc_attr = b' toc="%s"' % toc if toc else b""
    return (b'<?xml version="1.0"?>\n<package version="2.0" xmlns="http://www.idpf.org/2007/opf" '
            b'unique-identifier="uid">\n <metadata xmlns:opf="http://www.idpf.org/2007/opf" '
            b'xmlns:dc="http://purl.org/dc/elements/1.1/">\n  <dc:title>The Copper Lanterns</dc:title>\n'
            b'  <dc:language>en</dc:language>\n  <dc:identifier id="uid">0001</dc:identifier>\n'
            b'  <dc:creator>Ann Example</dc:creator>\n' + metadata + b' </metadata>\n <manifest>' + manifest +
            b'</manifest>\n <spine' + toc_attr + b'>' + refs + b'</spine>\n</package>\n')


def ncx(points):
    body = b"".join(b'<navPoint id="n%d" playOrder="%d"><navLabel><text>%s</text></navLabel>'
                    b'<content src="%s"/></navPoint>' % (n + 1, n + 1, label, src)
                    for n, (label, src) in enumerate(points))
    return (b'<?xml version="1.0" encoding="UTF-8"?>\n<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" '
            b'version="2005-1"><head></head><docTitle><text>The Copper Lanterns</text></docTitle><navMap>' + body +
            b'</navMap></ncx>\n')


def raw_epub(parts, resources=(), points=(), metadata=b"", extra=()):
    """The layout of mobitool -e: mimetype, the container, the parts, the
    resources and the NCX, then content.opf.  parts: (name, bytes) under
    OEBPS/, all in the spine; resources: (name, media type, bytes)."""
    entries = [stored("mimetype", b"application/epub+zip"), stored("META-INF/container.xml", CONTAINER)]
    items = []
    spine = []
    for n, (name, data) in enumerate(parts):
        entries.append(stored("OEBPS/" + name, data))
        ident = b"part%05d" % n
        items.append((ident, name.encode(), b"application/xhtml+xml"))
        spine.append(ident)
    for n, (name, media, data) in enumerate(resources):
        entries.append(stored("OEBPS/" + name, data))
        items.append((b"resource%05d" % n, name.encode(), media.encode()))
    n = len(resources)
    entries.append(stored("OEBPS/resource%05d.ncx" % n, ncx(points)))
    toc = b"resource%05d" % n
    items.append((toc, b"resource%05d.ncx" % n, b"application/x-dtbncx+xml"))
    entries.extend(extra)
    entries.append(stored("OEBPS/content.opf", opf(items, spine, toc, metadata)))
    return zip_bytes(entries)


def old(body):
    """An old Mobipocket book's one part, as libmobi writes it."""
    return (b'<html><head><guide><reference type="toc" title="Contents" href="#0000000100" /></guide></head>'
            b'<body>' + body + b'</body></html>')


def kf8(title, body):
    return (b'<?xml version="1.0" encoding="utf-8"?><html xmlns="http://www.w3.org/1999/xhtml"><head><title>' +
            title + b'</title></head><body>' + body + b'</body></html>')


# ── Deflate by hand ────────────────────────────────────────────────

class Bits:
    def __init__(self):
        self.out = bytearray()
        self.acc = 0
        self.n = 0

    def put(self, value, count):
        """count bits of value, the least significant first."""
        self.acc |= value << self.n
        self.n += count
        while self.n >= 8:
            self.out.append(self.acc & 0xFF)
            self.acc >>= 8
            self.n -= 8

    def put_code(self, code, count):
        """A Huffman code, its most significant bit first."""
        for i in range(count - 1, -1, -1):
            self.put((code >> i) & 1, 1)

    def done(self):
        if self.n:
            self.out.append(self.acc & 0xFF)
        return bytes(self.out)


def bomb_stream(prefix, repeats):
    """One block of the fixed codes: the bytes of prefix as literals, then
    repeats copies of 258 bytes at distance 1, then the end of the block."""
    b = Bits()
    b.put(1, 1)	# the last block
    b.put(1, 2)	# fixed codes
    for c in prefix:
        if c < 144:
            b.put_code(0x30 + c, 8)
        else:
            b.put_code(0x190 + c - 144, 9)
    for _ in range(repeats):
        b.put_code(0xC5, 8)	# length code 285: 258
        b.put_code(0, 5)	# distance code 0: 1
    b.put_code(0, 7)	# 256, the end of the block
    return b.done()


def bomb_data(prefix, repeats):
    return prefix + prefix[-1:] * (258 * repeats)


# ── The seeds ──────────────────────────────────────────────────────

def seeds():
    out = {}

    out["old-mobi-basic"] = raw_epub(
        [("part00000.html", old(
            b'<a id="0000000100"></a><h1>The First Lantern</h1>'
            b'<p>The lamplighter of Example Lane went out at dusk.<br>She carried a copper lantern.</p>'
            b'<P ALIGN="center">It was the town&#146;s oldest light &#x93;they said&#x94;.<IMG SRC="resource00000.gif" '
            b'ALT="A lantern"></P><mbp:pagebreak/><a id="0000000300"></a><h1>The Second Lantern</h1>'
            b'<p>Back to <a href="#0000000100">the first lantern</a>.<hr>The end of the night.</p>'
            b'<p>A dash &#150; and a euro &#128; and nothing &#129;.</p>'))],
        [("resource00000.gif", "image/gif", GIF)],
        metadata=b'  <meta name="cover" content="resource00000"/>\n')

    out["old-mobi-mends"] = raw_epub(
        [("part00000.html", old(
            b'<font size="2"><div>Mended words</font></div><p>A stray</b> end tag.</p>'
            b'<?xml version="1.0" encoding="UTF-8"?><p>After a second declaration.<?pi skipped?></p>'
            b'<p><i><b>Bold italics</i></b> and on.</p><blockquote>Quoted<p>inside</blockquote>'))])

    out["old-mobi-capitals"] = raw_epub(
        [("part00000.html", old(
            b'<SCRIPT>var hidden = 1;</SCRIPT><STYLE>p { margin: 0 }</STYLE><P>First</P><P>Second</p>'
            b'<P>Third<BR>line</P><H2>A Heading</H2><A NAME="x" ID="x"></A><P><A HREF="#x">Back</A></P>'))])

    out["old-mobi-pagebreaks"] = raw_epub(
        [("part00000.html", old(
            b'<p>Part one of the made-up book.</p><mbp:pagebreak/><p>Part two of the made-up book.</p>'
            b'<mbp:pagebreak/><mbp:pagebreak/><p>Part three of the made-up book.</p>'))])

    out["old-mobi-headings"] = raw_epub(
        [("part00000.html", old(
            b'<p>A preface.</p><h1>One</h1><p>The first.</p><h2>Two</h2><p>The second.</p>'
            b'<h3>Not a cut</h3><p>The third.</p>'))])

    out["old-mobi-contents"] = raw_epub(
        [("part00000.html", old(
            b'<a id="0000000100"></a><h3>One</h3><p>The first chapter.</p>'
            b'<div><a id="0000000200"></a><h3>Two</h3><p>The second chapter.</p>'
            b'<div><a id="0000000300"></a><h3>Three</h3><p>The third chapter.</p></div></div>'))],
        points=[(b"One", b"part00000.html#0000000100"), (b"Two", b"part00000.html#0000000200"),
                (b"Three", b"part00000.html#0000000300"), (b"Nowhere", b"part00000.html#0000000999")])

    out["old-mobi-unknown"] = raw_epub(
        [("part00000.html", old(
            b'<p>one<made>two</made>three</p><p>four<x:y>five</x:y>six</p>'
            b'<p><idx:entry>An entry</idx:entry> <mbp:section>A section</mbp:section></p>'
            b'<p><o:p xmlns:o="urn:made-up:office">Other words</o:p></p><svg:svg><svg:rect/></svg:svg>'
            b'<p>wo<span>r</span>d<font>s</font></p>'))])

    out["old-mobi-tables"] = raw_epub(
        [("part00000.html", old(
            b'<table><tr><td>A</td><td>B</td></tr>Loose text<blockquote>Quoted</blockquote>'
            b'<tr><td>C</td></tr><caption>Late caption</caption></table><table>Only loose</table>'))])

    out["old-mobi-head"] = raw_epub(
        [("part00000.html", b'<html><head><title>Book</head><body><p>The words of the book.</p></body></html>')])

    out["old-mobi-head-never-ended"] = raw_epub(
        [("part00000.html", b'<html><head><title>T</title><body><p>The whole book</p></body></html>')])

    # A head inside the body: a reader shows its text, so the text check
    # counts it, and the copy that loses it is refused.
    out["old-mobi-head-stray"] = raw_epub(
        [("part00000.html", b'<html><head></head><body><p>Before it.</p><head>Lantern words inside a stray head'
                            b'</head><p>After it.</p></body></html>')])

    out["old-mobi-links-outside"] = raw_epub(
        [("part00000.html", old(
            b'<p>See <a href="https://lanterns.example/map">the map</a> and <a href="mailto:ann@lanterns.example">'
            b'a letter</a>.<img src="resource00009.gif" alt="A missing picture"></p>'))])

    out["kf8-parts"] = raw_epub(
        [("part00000.html", kf8(b"One", b'<h1 id="c1">One</h1><p>The tide came in twice.</p>'
                                b'<p><img src="resource00000.gif" alt="A gull"/></p>')),
         ("part00001.html", kf8(b"Two", b'<h2 id="c2">Two</h2><p>A second <a href="part00000.html#c1">part</a>.</p>'
                                b'<p><img src="resource00001.png" alt="A boat"/><img src="resource00002.jpg"/></p>')),
         ("part00002.html", kf8(b"Three", b'<div><p>The <span id="s">last</span> part.</p>'
                                b'<p><img src="resource00003.bmp" alt="A bitmap"/></p></div>'))],
        [("resource00000.gif", "image/gif", GIF), ("resource00001.png", "image/png", PNG),
         ("resource00002.jpg", "image/jpeg", JPEG), ("resource00003.bmp", "image/bmp", BMP)],
        points=[(b"One", b"part00000.html#c1"), (b"Two", b"part00001.html#c2"), (b"Last", b"part00002.html#s")],
        extra=[stored("OEBPS/flow00001.css", b"p { margin: 0 }\n")])

    # Hostile forms.
    prefix = old(b'<p>Bomb')
    out["hostile-zip-bomb-stated"] = zip_bytes([
        stored("mimetype", b"application/epub+zip"), stored("META-INF/container.xml", CONTAINER),
        ("OEBPS/part00000.html", bomb_data(prefix, 4000), 8, 0x7FFFFFFF, bomb_stream(prefix, 4000)),
        stored("OEBPS/content.opf", opf([(b"part00000", b"part00000.html", b"application/xhtml+xml")],
                                        [b"part00000"]))])
    out["hostile-zip-bomb-lying"] = zip_bytes([
        stored("mimetype", b"application/epub+zip"), stored("META-INF/container.xml", CONTAINER),
        ("OEBPS/part00000.html", bomb_data(prefix, 4000), 8, 1000, bomb_stream(prefix, 4000)),
        stored("OEBPS/content.opf", opf([(b"part00000", b"part00000.html", b"application/xhtml+xml")],
                                        [b"part00000"]))])
    out["hostile-past-bound"] = zip_bytes([
        stored("mimetype", b"application/epub+zip"), stored("META-INF/container.xml", CONTAINER),
        ("OEBPS/part00000.html", bomb_data(prefix, 10), 8, 70 * 1024 * 1024, bomb_stream(prefix, 10)),
        stored("OEBPS/content.opf", opf([(b"part00000", b"part00000.html", b"application/xhtml+xml")],
                                        [b"part00000"]))])
    out["hostile-dot-dot"] = zip_bytes([
        stored("mimetype", b"application/epub+zip"), stored("META-INF/container.xml", CONTAINER),
        stored("OEBPS/../../part00000.html", old(b'<p>Climbing out.</p>')),
        stored("OEBPS/content.opf", opf([(b"part00000", b"../../part00000.html", b"application/xhtml+xml")],
                                        [b"part00000"]))])
    out["hostile-entity"] = raw_epub(
        [("part00000.html", b'<!DOCTYPE html [<!ENTITY lantern "a copper lantern">]>'
                            b'<html><body><p>&lantern;</p></body></html>')])
    whole = out["old-mobi-basic"]
    out["hostile-cut-short"] = whole[:len(whole) // 2]
    return out


def files():
    return {os.path.join(CORPUS, name): data for name, data in seeds().items()}


def write(root, contents):
    for path, data in sorted(contents.items()):
        full = os.path.join(root, path)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, "wb") as out:
            out.write(data)


def main(argv):
    contents = files()
    if len(argv) == 2 and argv[1] == "--check":
        failures = 0
        with tempfile.TemporaryDirectory() as fresh:
            write(fresh, contents)
            for path in sorted(contents):
                with open(os.path.join(fresh, path), "rb") as made:
                    data = made.read()
                try:
                    with open(os.path.join(ROOT, path), "rb") as source:
                        if source.read() == data:
                            continue
                except OSError:
                    pass
                print("make-raw-epub-seeds.py: %s is not what this script writes: run it" % path)
                failures += 1
        corpus = os.path.join(ROOT, CORPUS)
        if os.path.isdir(corpus):
            for name in sorted(os.listdir(corpus)):
                if os.path.join(CORPUS, name) not in contents:
                    print("make-raw-epub-seeds.py: %s/%s is not one of its seeds" % (CORPUS, name))
                    failures += 1
        return 1 if failures else 0
    if len(argv) != 1:
        sys.stderr.write("usage: make-raw-epub-seeds.py [--check]\n")
        return 2
    write(ROOT, contents)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
