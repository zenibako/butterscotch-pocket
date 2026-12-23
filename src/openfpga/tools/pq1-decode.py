#!/usr/bin/env python3
"""Decodes a Pocket report QR code (PQ1) back to its text.

The Pocket shows a benchmark report, or a fatal error's log, as a QR code
holding "PQ1:" + base45 (RFC 9285) of a zlib stream of the text (see the
SDK's of_qr.h). The Debug menu's "Show log as QR code" can split a long text
over pages, each "PQ1 i/N:" + its own stream; pass every page's photo, in
any order, and they are joined. Pass a photo or screenshot of the code, or
the PQ1 text itself (as an argument, a file, or on stdin):

    tools/pq1-decode.py photo.jpg
    tools/pq1-decode.py page1.jpg page2.jpg page3.jpg
    tools/pq1-decode.py 'PQ1:NCF6-L...'
    pbpaste | tools/pq1-decode.py

Reading a photo needs zxing-cpp and Pillow (pip install zxing-cpp pillow).
The zlib checksum makes a bad read fail loudly instead of printing junk.
"""

import os
import re
import sys
import zlib

BASE45 = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:"
PREFIX = "PQ1"
PAGED = re.compile(r"PQ1(?: (\d+)/(\d+))?:")


def b45decode(text):
    values = [BASE45.index(c) for c in text]
    out = bytearray()
    for i in range(0, len(values), 3):
        chunk = values[i:i + 3]
        if len(chunk) == 3:
            n = chunk[0] + chunk[1] * 45 + chunk[2] * 2025
            if n > 0xFFFF:
                raise ValueError("not base45")
            out += bytes((n >> 8, n & 0xFF))
        elif len(chunk) == 2:
            n = chunk[0] + chunk[1] * 45
            if n > 0xFF:
                raise ValueError("not base45")
            out.append(n)
        else:
            raise ValueError("base45 text has a stray last character")
    return bytes(out)


MAX_PAGES = 16  # OF_QR_MAX_PAGES in the SDK's of_qr.h


def decode_payload(payload):
    """Return (page, pages, bytes); page and pages are 1 for a single code."""
    payload = payload.strip()
    match = PAGED.match(payload)
    if match is None:
        raise ValueError("not a PQ1 code (it starts %r)" % payload[:8])
    page, pages = (int(match.group(1)), int(match.group(2))) if match.group(1) else (1, 1)
    if not 1 <= page <= pages <= MAX_PAGES:
        raise ValueError("bad page number %d/%d" % (page, pages))
    return page, pages, zlib.decompress(b45decode(payload[match.end():]))


def join_pages(decoded):
    """Join decoded codes: single codes as given, pages of one text in order.

    Pages split the text by bytes, so they are joined before UTF-8 decoding."""
    out, pages = [], {}
    for page, count, data in decoded:
        if count == 1:
            out.append(data.decode("utf-8", "replace"))
            continue
        got = pages.setdefault(count, {})
        if page in got and got[page] != data:
            sys.exit("two different page %d of %d: photos from more than one log?" % (page, count))
        got[page] = data
    for count, got in pages.items():
        missing = [str(i) for i in range(1, count + 1) if i not in got]
        if missing:
            sys.exit("missing page%s %s of %d" % ("s" if len(missing) > 1 else "", ", ".join(missing), count))
        out.append(b"".join(got[i] for i in range(1, count + 1)).decode("utf-8", "replace"))
    return out


def read_image(path):
    try:
        import zxingcpp
        from PIL import Image, ImageOps
    except ImportError:
        sys.exit("reading a photo needs: pip install zxing-cpp pillow")
    image = ImageOps.exif_transpose(Image.open(path))
    # A photo of a screen sometimes reads only once it is smaller or grey.
    candidates = [image, image.convert("L")]
    for factor in (2, 3, 4):
        candidates.append(image.convert("L").resize((image.width // factor, image.height // factor)))
    for candidate in candidates:
        for result in zxingcpp.read_barcodes(candidate):
            if PAGED.match(result.text):
                return result.text
    sys.exit("%s: no PQ1 QR code found" % path)


def main():
    args = sys.argv[1:]
    if not args:
        payloads = [sys.stdin.read()]
    else:
        payloads = []
        for arg in args:
            if PAGED.match(arg):
                payloads.append(arg)
            elif os.path.isfile(arg):
                with open(arg, "rb") as f:
                    head = f.read(len(PREFIX))
                if head == PREFIX.encode():
                    with open(arg) as f:
                        payloads.append(f.read())
                else:
                    payloads.append(read_image(arg))
            else:
                sys.exit("%s: not a file or PQ1 text" % arg)
    for text in join_pages(decode_payload(p) for p in payloads):
        sys.stdout.write(text)


if __name__ == "__main__":
    main()
