#!/usr/bin/env python3
"""Amalgamate src/engine/*.hpp modules into single-header include/render_engine.h."""

import argparse
import hashlib
import os
import sys

MODULES = [
    "prelude.hpp",
    "math.hpp",
    "texture.hpp",
    "lighting.hpp",
    "platform.hpp",
    "screen.hpp",
    "camera.hpp",
    "raster.hpp",
    "renderer.hpp",
    "impl_mesh.hpp",
    "impl_screen.hpp",
    "impl_camera.hpp",
    "impl_raster.hpp",
    "impl_ui.hpp",
    "impl_renderer.hpp",
    "epilogue.hpp",
]


def build_amalgamated(engine_dir: str) -> bytes:
    parts = []
    for name in MODULES:
        path = os.path.join(engine_dir, name)
        if not os.path.isfile(path):
            raise FileNotFoundError(f"Missing engine module: {path}")
        with open(path, "rb") as f:
            parts.append(f.read())
    return b"".join(parts)


def main() -> int:
    repo_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--engine-dir",
        default=os.path.join(repo_root, "src", "engine"),
        help="Directory containing modular .hpp files",
    )
    parser.add_argument(
        "--output",
        default=os.path.join(repo_root, "include", "render_engine.h"),
        help="Output amalgamated header path",
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="Verify output matches amalgamated modules without writing",
    )
    args = parser.parse_args()

    assembled = build_amalgamated(args.engine_dir)

    existing = None
    if os.path.isfile(args.output):
        with open(args.output, "rb") as f:
            existing = f.read()

    if args.check:
        if existing == assembled:
            sha = hashlib.sha256(assembled).hexdigest()
            print(f"OK: {args.output} is up to date ({len(assembled)} bytes, sha256={sha})")
            return 0
        print(
            f"OUT OF SYNC: {args.output} does not match {args.engine_dir}. "
            "Run `python scripts/amalgamate.py` to regenerate.",
            file=sys.stderr,
        )
        return 1

    if existing == assembled:
        print(f"Unchanged: {args.output} ({len(assembled)} bytes)")
        return 0

    os.makedirs(os.path.dirname(args.output), exist_ok=True)
    with open(args.output, "wb") as f:
        f.write(assembled)
    print(f"Generated: {args.output} ({len(assembled)} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
