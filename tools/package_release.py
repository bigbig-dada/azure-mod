#!/usr/bin/env python3
"""Build a versioned Win64 ZIP from a completed CMake build."""

import argparse
import hashlib
import re
import sys
import zipfile
from pathlib import Path


def find_binary(build: Path, name: str) -> Path:
    candidates = [build / "Release" / name, build / name]
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    raise FileNotFoundError(f"cannot find {name} under {build}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", required=True)
    parser.add_argument("--build-dir", type=Path, default=Path("build"))
    parser.add_argument("--output-dir", type=Path, default=Path("out"))
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._+-]*", args.version):
        parser.error("version may contain only letters, digits, '.', '_', '+', and '-'")

    root = Path(__file__).resolve().parents[1]
    manager = find_binary(args.build_dir, "apmod_manager.exe")
    cli = find_binary(args.build_dir, "apmod.exe")
    generator = root / "tools" / "make_character_demo.py"
    analyzer = root / "tools" / "analyze_frames.py"
    documents = [root / "README.md", root / "docs" / "architecture.md"]
    for path in (manager, cli, generator, analyzer, *documents):
        if not path.is_file():
            raise FileNotFoundError(path)

    args.output_dir.mkdir(parents=True, exist_ok=True)
    archive = args.output_dir / f"apmod-{args.version}-win64.zip"
    checksum = archive.with_suffix(archive.suffix + ".sha256")
    if archive.exists() or checksum.exists():
        raise FileExistsError(f"release output already exists: {archive}")

    files = [
        (manager, "apmod_manager.exe"),
        (cli, "apmod.exe"),
        (generator, "make_character_demo.py"),
        (analyzer, "analyze_frames.py"),
        (documents[0], "README.md"),
        (documents[1], "docs/architecture.md"),
    ]
    temporary = archive.with_suffix(".zip.tmp")
    try:
        with zipfile.ZipFile(temporary, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as package:
            for source, name in files:
                package.write(source, name)
        digest = hashlib.sha256(temporary.read_bytes()).hexdigest()
        temporary.replace(archive)
        with checksum.open("x", encoding="ascii") as out:
            out.write(f"{digest}  {archive.name}\n")
    finally:
        temporary.unlink(missing_ok=True)

    print(f"archive={archive}")
    print(f"sha256={digest}")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, zipfile.BadZipFile) as error:
        print(f"error: {error}", file=sys.stderr)
        sys.exit(1)
