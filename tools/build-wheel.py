#!/usr/bin/env python3
"""Build a self-contained platform Python wheel bundling libframe3d and preset data."""

from __future__ import annotations

import base64
import hashlib
import shutil
import sys
import tempfile
import zipfile
from pathlib import Path


def _record_line(rel: str, data: bytes) -> str:
    digest = base64.urlsafe_b64encode(hashlib.sha256(data).digest()).rstrip(b"=").decode("ascii")
    return f"{rel},sha256={digest},{len(data)}"


def build_wheel(
    pkg_src: Path,
    lib_path: Path,
    share_dir: Path,
    platform_tag: str,
    out_dir: Path,
    version: str = "2.0.0",
    extra_libs: list[Path] | None = None,
) -> Path:
    out_dir.mkdir(parents=True, exist_ok=True)
    wheel_name = f"frame3d-{version}-py3-none-{platform_tag}.whl"
    wheel_path = out_dir / wheel_name
    dist_info = f"frame3d-{version}.dist-info"

    files: list[tuple[str, bytes]] = []
    files.append(("frame3d/__init__.py", (pkg_src / "frame3d" / "__init__.py").read_bytes()))
    files.append((f"frame3d/{lib_path.name}", lib_path.read_bytes()))
    for extra in extra_libs or []:
        if extra.name != lib_path.name:
            files.append((f"frame3d/{extra.name}", extra.read_bytes()))

    if share_dir.is_dir():
        for item in sorted(share_dir.rglob("*")):
            if item.is_file():
                rel = item.relative_to(share_dir).as_posix()
                files.append((f"frame3d/share/frame3d/{rel}", item.read_bytes()))

    metadata = (
        "Metadata-Version: 2.1\n"
        "Name: frame3d\n"
        f"Version: {version}\n"
        "Summary: High-throughput headless 3D renderer, converter, and metadata inspector\n"
        "License: MIT\n"
        "Requires-Python: >=3.10\n"
    ).encode("utf-8")
    wheel_meta = (
        "Wheel-Version: 1.0\n"
        "Generator: frame3d-wheel-builder\n"
        "Root-Is-Purelib: false\n"
        f"Tag: py3-none-{platform_tag}\n"
    ).encode("utf-8")
    files.append((f"{dist_info}/METADATA", metadata))
    files.append((f"{dist_info}/WHEEL", wheel_meta))

    records = [_record_line(rel, data) for rel, data in files]
    records.append(f"{dist_info}/RECORD,,")
    record_bytes = ("\n".join(records) + "\n").encode("utf-8")

    with zipfile.ZipFile(wheel_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for rel, data in files:
            zf.writestr(rel, data)
        zf.writestr(f"{dist_info}/RECORD", record_bytes)
    return wheel_path


def main() -> int:
    args = sys.argv[1:]
    version = "2.0.0"
    extra_libs: list[Path] = []
    positional: list[str] = []
    i = 0
    while i < len(args):
        if args[i] == "--version" and i + 1 < len(args):
            version = args[i + 1]
            i += 2
        elif args[i] == "--extra-lib" and i + 1 < len(args):
            extra_libs.append(Path(args[i + 1]))
            i += 2
        else:
            positional.append(args[i])
            i += 1
    if len(positional) != 5:
        print(
            "usage: build-wheel.py <bindings/python> <libframe3d-path> <share/frame3d> <platform-tag> <out-dir> [--version X.Y.Z] [--extra-lib path]...",
            file=sys.stderr,
        )
        return 2
    wheel = build_wheel(
        Path(positional[0]),
        Path(positional[1]),
        Path(positional[2]),
        positional[3],
        Path(positional[4]),
        version=version,
        extra_libs=extra_libs,
    )
    print(wheel)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
