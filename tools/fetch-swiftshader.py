#!/usr/bin/env python3
"""Download and SHA-256 verify libvk_swiftshader.so via HTTP range requests."""

import hashlib
import json
import struct
import sys
import urllib.request
import zlib
from pathlib import Path

ZIP_URL = (
    "https://storage.googleapis.com/chrome-for-testing-public/"
    "159.0.8154.59/linux64/chrome-headless-shell-linux64.zip"
)
EXPECTED_SHA256 = "115f90e0c1d4e5749ecf8b7c5d6b1318be28110cac284c6721e2f3e66ee182cc"
TARGET_ENTRY = "chrome-headless-shell-linux64/libvk_swiftshader.so"


def http_range(url: str, start: int, end: int) -> bytes:
    req = urllib.request.Request(url, headers={"Range": f"bytes={start}-{end}"})
    with urllib.request.urlopen(req, timeout=60) as resp:
        return resp.read()


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: fetch-swiftshader.py <out-dir> <runtime-lib-dir>", file=sys.stderr)
        return 2
    out_dir = Path(sys.argv[1])
    runtime_lib_dir = sys.argv[2].rstrip("/")
    out_dir.mkdir(parents=True, exist_ok=True)

    head = urllib.request.Request(ZIP_URL, method="HEAD")
    with urllib.request.urlopen(head, timeout=30) as resp:
        total_size = int(resp.headers["Content-Length"])

    tail = http_range(ZIP_URL, max(0, total_size - 65536), total_size - 1)
    eocd = tail.rfind(b"PK\x05\x06")
    if eocd < 0:
        raise RuntimeError("missing ZIP EOCD in Chrome for Testing archive")
    cd_size, cd_off = struct.unpack("<II", tail[eocd + 12 : eocd + 20])
    cd = http_range(ZIP_URL, cd_off, cd_off + cd_size - 1)

    pos = 0
    raw: bytes | None = None
    while pos < len(cd):
        _, _, _, _, meth, _, _, _, csz, _, nlen, elen, clen, _, _, _, loff = struct.unpack(
            "<IHHHHHHIIIHHHHHII", cd[pos : pos + 46]
        )
        name = cd[pos + 46 : pos + 46 + nlen].decode("utf-8", errors="replace")
        pos += 46 + nlen + elen + clen
        if name == TARGET_ENTRY:
            chunk = http_range(ZIP_URL, loff, loff + 30 + nlen + 512 + csz)
            lnlen, lelen = struct.unpack("<HH", chunk[26:30])
            comp = chunk[30 + lnlen + lelen : 30 + lnlen + lelen + csz]
            raw = comp if meth == 0 else zlib.decompress(comp, -zlib.MAX_WBITS)
            break

    if raw is None:
        raise RuntimeError(f"entry {TARGET_ENTRY} not found in archive")
    digest = hashlib.sha256(raw).hexdigest()
    if digest != EXPECTED_SHA256:
        raise RuntimeError(f"SHA-256 mismatch: expected {EXPECTED_SHA256}, got {digest}")

    so_path = out_dir / "libvk_swiftshader.so"
    so_path.write_bytes(raw)
    so_path.chmod(0o755)
    icd = {
        "file_format_version": "1.0.0",
        "ICD": {
            "library_path": f"{runtime_lib_dir}/libvk_swiftshader.so",
            "api_version": "1.0.5",
        },
    }
    (out_dir / "vk_swiftshader_icd.json").write_text(json.dumps(icd, indent=2) + "\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
