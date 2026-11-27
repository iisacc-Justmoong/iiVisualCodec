#!/usr/bin/env python3
"""Prepare the pinned, header-only pybind11 source in resources/dependencies."""
import hashlib
from pathlib import Path
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
RESOURCES = ROOT / "resources" / "dependencies"
VERSION = "3.0.1"
ARCHIVE = RESOURCES / f"pybind11-{VERSION}.tar.gz"
SOURCE = RESOURCES / "sources" / f"pybind11-{VERSION}"
URL = f"https://codeload.github.com/pybind/pybind11/tar.gz/refs/tags/v{VERSION}"
SHA256 = "741633da746b7c738bb71f1854f957b9da660bcd2dce68d71949037f0969d0ca"

def main():
    RESOURCES.mkdir(parents=True, exist_ok=True)
    if not ARCHIVE.is_file():
        partial = ARCHIVE.with_suffix(".partial")
        try:
            urllib.request.urlretrieve(URL, partial)
            partial.replace(ARCHIVE)
        finally:
            partial.unlink(missing_ok=True)
    if hashlib.sha256(ARCHIVE.read_bytes()).hexdigest() != SHA256:
        raise ValueError("pybind11 archive SHA-256 mismatch")
    if SOURCE.exists():
        if not (SOURCE / "CMakeLists.txt").is_file():
            raise ValueError("Existing pybind11 source is incomplete")
        return
    SOURCE.parent.mkdir(parents=True, exist_ok=True)
    with tarfile.open(ARCHIVE) as archive:
        for member in archive.getmembers():
            path = Path(member.name)
            if path.is_absolute() or ".." in path.parts or not path.parts or path.parts[0] != SOURCE.name:
                raise ValueError("Unsafe pybind11 archive path")
            if not (member.isfile() or member.isdir()):
                raise ValueError("Unsafe pybind11 archive entry")
        archive.extractall(SOURCE.parent)

if __name__ == "__main__":
    main()
