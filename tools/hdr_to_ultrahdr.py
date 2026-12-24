#!/usr/bin/env python3
"""Convert a Radiance .hdr equirectangular panorama into an UltraHDR Gain-Map JPEG.

Produces a standards-compliant UltraHDR JPEG (Adobe/Android/ISO gain-map XMP + CIPA DC-007 MPF)
that displays cleanly as a normal JPEG thumbnail everywhere and reconstructs linear HDR radiance
in frame3d (and Three.js UltraHDRLoader / Google libultrahdr / Android / Chrome).
"""

import io
import math
import struct
import sys
from pathlib import Path
from PIL import Image


def read_radiance_hdr(path: Path):
    data = path.read_bytes()
    idx = 0
    # Skip header lines until blank line
    while idx < len(data):
        nl = data.find(b"\n", idx)
        if nl < 0:
            raise ValueError("Invalid Radiance HDR header")
        line = data[idx:nl].strip()
        idx = nl + 1
        if line == b"":
            break
    # Resolution line: -Y H +X W
    nl = data.find(b"\n", idx)
    res_line = data[idx:nl].decode("ascii").strip().split()
    idx = nl + 1
    if len(res_line) != 4 or res_line[0] != "-Y" or res_line[2] != "+X":
        raise ValueError(f"Unsupported HDR orientation: {res_line}")
    height = int(res_line[1])
    width = int(res_line[3])

    rgb = [0.0] * (width * height * 3)
    mv = memoryview(data)
    pos = idx
    for y in range(height):
        if width < 8 or width > 0x7FFF or mv[pos] != 2 or mv[pos + 1] != 2 or (mv[pos + 2] & 0x80):
            # Uncompressed scanline
            row_bytes = mv[pos : pos + width * 4]
            pos += width * 4
            scan = [row_bytes[0::4], row_bytes[1::4], row_bytes[2::4], row_bytes[3::4]]
        else:
            w_check = (mv[pos + 2] << 8) | mv[pos + 3]
            if w_check != width:
                raise ValueError("HDR scanline width mismatch")
            pos += 4
            scan = [bytearray(width) for _ in range(4)]
            for ch in range(4):
                x = 0
                buf = scan[ch]
                while x < width:
                    count = mv[pos]
                    pos += 1
                    if count > 128:
                        run = count - 128
                        val = mv[pos]
                        pos += 1
                        buf[x : x + run] = bytes([val]) * run
                        x += run
                    else:
                        buf[x : x + count] = mv[pos : pos + count]
                        pos += count
                        x += count
        r_ch, g_ch, b_ch, e_ch = scan
        row_off = y * width * 3
        for x in range(width):
            e = e_ch[x]
            if e:
                f = math.ldexp(1.0, e - 136)
                rgb[row_off + x * 3 + 0] = (r_ch[x] + 0.5) * f
                rgb[row_off + x * 3 + 1] = (g_ch[x] + 0.5) * f
                rgb[row_off + x * 3 + 2] = (b_ch[x] + 0.5) * f
    return width, height, rgb


def downsample_hdr(w, h, rgb, tw, th):
    if w == tw and h == th:
        return rgb
    out = [0.0] * (tw * th * 3)
    sx = w / tw
    sy = h / th
    for y in range(th):
        y0 = int(y * sy)
        y1 = max(y0 + 1, min(h, int(math.ceil((y + 1) * sy))))
        for x in range(tw):
            x0 = int(x * sx)
            x1 = max(x0 + 1, min(w, int(math.ceil((x + 1) * sx))))
            r = g = b = 0.0
            n = 0
            for py in range(y0, y1):
                base = py * w * 3
                for px in range(x0, x1):
                    r += rgb[base + px * 3]
                    g += rgb[base + px * 3 + 1]
                    b += rgb[base + px * 3 + 2]
                    n += 1
            inv = 1.0 / n
            oi = (y * tw + x) * 3
            out[oi] = r * inv
            out[oi + 1] = g * inv
            out[oi + 2] = b * inv
    return out


def linear_to_srgb(v: float) -> int:
    v = max(0.0, min(1.0, v))
    s = v * 12.92 if v <= 0.0031308 else 1.055 * (v ** (1.0 / 2.4)) - 0.055
    return max(0, min(255, int(round(s * 255.0))))


def srgb_to_linear(u: int) -> float:
    c = u / 255.0
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def build_mpf_segment(primary_size: int, gainmap_size: int, gainmap_offset_from_mpf: int) -> bytes:
    # Big-endian CIPA DC-007 MPF APP2 payload ("MPF\0" + TIFF header + 3 IFD tags + 2 MP entries)
    # Offsets inside MPF are relative to the start of the TIFF header ("MM\x00\x2a", byte 4 of payload).
    # Layout after "MPF\0" (4 bytes):
    #   0..7:   TIFF header (8 bytes): "MM", 0x002A, offset=8
    #   8..9:   IFD count = 3
    #   10..45: 3 IFD entries (12 bytes each = 36 bytes)
    #   46..49: next IFD offset = 0
    #   50..81: 2 MP entries (16 bytes each = 32 bytes)
    # Total TIFF body = 82 bytes; total payload = 86 bytes.
    tiff = bytearray()
    tiff += b"MM" + struct.pack(">HI", 42, 8)
    tiff += struct.pack(">H", 3)
    # Tag 0xB000 MPFVersion (UNDEFINED, 4, "0100")
    tiff += struct.pack(">HHI4s", 0xB000, 7, 4, b"0100")
    # Tag 0xB001 NumberOfImages (LONG, 1, 2)
    tiff += struct.pack(">HHII", 0xB001, 4, 1, 2)
    # Tag 0xB002 MPEntry (UNDEFINED, 32, offset=50)
    tiff += struct.pack(">HHII", 0xB002, 7, 32, 50)
    tiff += struct.pack(">I", 0)
    # Primary image MP Entry: attr=0x030000 (Baseline Primary), size=primary_size, offset=0, deps=0,0 (16 bytes)
    tiff += struct.pack(">IIIHH", 0x030000, primary_size, 0, 0, 0)
    # Secondary gainmap MP Entry: attr=0x000000, size=gainmap_size, offset=gainmap_offset_from_mpf, deps=0,0 (16 bytes)
    tiff += struct.pack(">IIIHH", 0x000000, gainmap_size, gainmap_offset_from_mpf, 0, 0)
    payload = b"MPF\x00" + bytes(tiff)
    return b"\xff\xe2" + struct.pack(">H", len(payload) + 2) + payload


def encode_ultrahdr(hdr_path: Path, out_path: Path, width: int = 1024, height: int = 512, quality: int = 88):
    sw, sh, raw = read_radiance_hdr(hdr_path)
    hdr = downsample_hdr(sw, sh, raw, width, height)

    # Compute exposure so median luminance sits nicely in SDR (~0.22)
    lums = sorted(0.2126 * hdr[i] + 0.7152 * hdr[i + 1] + 0.0722 * hdr[i + 2] for i in range(0, len(hdr), 3))
    med = max(lums[len(lums) // 2], 1e-3)
    exposure = 0.22 / med

    # Tone-map SDR base (Reinhard) -> encode to JPEG -> decode back so gain map compensates JPEG quantization too!
    sdr_bytes = bytearray(width * height * 3)
    for p in range(width * height):
        r = max(0.0, hdr[p * 3 + 0] * exposure)
        g = max(0.0, hdr[p * 3 + 1] * exposure)
        b = max(0.0, hdr[p * 3 + 2] * exposure)
        sdr_bytes[p * 3 + 0] = linear_to_srgb(r / (1.0 + r))
        sdr_bytes[p * 3 + 1] = linear_to_srgb(g / (1.0 + g))
        sdr_bytes[p * 3 + 2] = linear_to_srgb(b / (1.0 + b))

    base_img = Image.frombytes("RGB", (width, height), bytes(sdr_bytes))
    base_buf = io.BytesIO()
    base_img.save(base_buf, format="JPEG", quality=quality, subsampling=0)
    base_jpg = base_buf.getvalue()

    # Decode compressed SDR base so gain map accurately recovers HDR radiance
    dec_sdr = Image.open(io.BytesIO(base_jpg)).convert("RGB").tobytes()
    lut = [srgb_to_linear(i) for i in range(256)]

    eps = 1.0 / 64.0  # OffsetSDR / OffsetHDR = 0.015625 (standard UltraHDR offset)
    log_gains = [0.0] * (width * height * 3)
    gmin = [1e9, 1e9, 1e9]
    gmax = [-1e9, -1e9, -1e9]
    for p in range(width * height):
        for c in range(3):
            h_lin = min(max(0.0, hdr[p * 3 + c]), 4096.0)
            s_lin = lut[dec_sdr[p * 3 + c]]
            lg = math.log2((h_lin + eps) / (s_lin + eps))
            log_gains[p * 3 + c] = lg
            if lg < gmin[c]:
                gmin[c] = lg
            if lg > gmax[c]:
                gmax[c] = lg

    for c in range(3):
        if gmax[c] - gmin[c] < 1e-4:
            gmax[c] = gmin[c] + 1.0

    gm_raw = bytearray(width * height * 3)
    for p in range(width * height):
        for c in range(3):
            t = (log_gains[p * 3 + c] - gmin[c]) / (gmax[c] - gmin[c])
            gm_raw[p * 3 + c] = max(0, min(255, int(round(t * 255.0))))

    # Half-res gain map JPEG (very compact, smooth HDR recovery)
    gm_img = Image.frombytes("RGB", (width, height), bytes(gm_raw)).resize((width // 2, height // 2), Image.BILINEAR)
    gm_buf = io.BytesIO()
    gm_img.save(gm_buf, format="JPEG", quality=86, subsampling=0)
    gm_jpg_raw = gm_buf.getvalue()

    # Secondary XMP inside gain-map JPEG (Adobe/Google UltraHDR hdrgm:1.0 spec)
    cap_max = max(0.0, max(gmax))
    gm_xmp_xml = (
        '<x:xmpmeta xmlns:x="adobe:ns:meta/">'
        '<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">'
        '<rdf:Description rdf:about="" xmlns:hdrgm="http://ns.adobe.com/hdr-gain-map/1.0/" '
        'hdrgm:Version="1.0" '
        f'hdrgm:GainMapMin="{gmin[0]:.6f},{gmin[1]:.6f},{gmin[2]:.6f}" '
        f'hdrgm:GainMapMax="{gmax[0]:.6f},{gmax[1]:.6f},{gmax[2]:.6f}" '
        'hdrgm:Gamma="1.0,1.0,1.0" '
        f'hdrgm:OffsetSDR="{eps:.6f},{eps:.6f},{eps:.6f}" '
        f'hdrgm:OffsetHDR="{eps:.6f},{eps:.6f},{eps:.6f}" '
        'hdrgm:HDRCapacityMin="0.0" '
        f'hdrgm:HDRCapacityMax="{cap_max:.6f}" '
        'hdrgm:BaseRenditionIsHDR="False"/>'
        '</rdf:RDF></x:xmpmeta>'
    ).encode("utf-8")
    gm_xmp_payload = b"http://ns.adobe.com/xap/1.0/\x00" + gm_xmp_xml
    gm_xmp_seg = b"\xff\xe1" + struct.pack(">H", len(gm_xmp_payload) + 2) + gm_xmp_payload
    gm_jpg = gm_jpg_raw[:2] + gm_xmp_seg + gm_jpg_raw[2:]

    # Primary XMP (GContainer pointing to appended GainMap) + MPF APP2
    pri_xmp_xml = (
        '<x:xmpmeta xmlns:x="adobe:ns:meta/">'
        '<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">'
        '<rdf:Description rdf:about="" '
        'xmlns:hdrgm="http://ns.adobe.com/hdr-gain-map/1.0/" '
        'xmlns:Container="http://ns.google.com/photos/1.0/container/" '
        'xmlns:Item="http://ns.google.com/photos/1.0/container/item/" '
        'hdrgm:Version="1.0">'
        '<Container:Directory><rdf:Seq>'
        '<rdf:li rdf:parseType="Resource"><Container:Item Item:Semantic="Primary" Item:Mime="image/jpeg"/></rdf:li>'
        f'<rdf:li rdf:parseType="Resource"><Container:Item Item:Semantic="GainMap" Item:Mime="image/jpeg" Item:Length="{len(gm_jpg)}"/></rdf:li>'
        '</rdf:Seq></Container:Directory>'
        '</rdf:Description></rdf:RDF></x:xmpmeta>'
    ).encode("utf-8")
    pri_xmp_payload = b"http://ns.adobe.com/xap/1.0/\x00" + pri_xmp_xml
    pri_xmp_seg = b"\xff\xe1" + struct.pack(">H", len(pri_xmp_payload) + 2) + pri_xmp_payload

    # Build primary JPEG: SOI + pri_xmp_seg + MPF_seg + rest of base_jpg
    # Offset of MPF TIFF header from start of file = 2 + len(pri_xmp_seg) + 4 (marker+len) + 4 ("MPF\0")
    mpf_placeholder = build_mpf_segment(0, len(gm_jpg), 0)
    primary_size = 2 + len(pri_xmp_seg) + len(mpf_placeholder) + (len(base_jpg) - 2)
    tiff_header_pos = 2 + len(pri_xmp_seg) + 8
    mpf_seg = build_mpf_segment(primary_size, len(gm_jpg), primary_size - tiff_header_pos)
    final_bytes = base_jpg[:2] + pri_xmp_seg + mpf_seg + base_jpg[2:] + gm_jpg
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(final_bytes)
    print(f"{out_path.name}: {len(final_bytes)/1024:.1f} KB (base={len(base_jpg)/1024:.1f} KB, gainmap={len(gm_jpg)/1024:.1f} KB, gain=[{min(gmin):.2f}, {max(gmax):.2f}])")


if __name__ == "__main__":
    if len(sys.argv) < 3:
        sys.exit("usage: hdr_to_ultrahdr.py <input.hdr> <output.jpg> [width height]")
    w = int(sys.argv[3]) if len(sys.argv) > 3 else 1024
    h = int(sys.argv[4]) if len(sys.argv) > 4 else 512
    encode_ultrahdr(Path(sys.argv[1]), Path(sys.argv[2]), w, h)
