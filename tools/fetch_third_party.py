#!/usr/bin/env python3
"""Fetch the pinned third-party files that the Morse Scout firmware builds with.

The firmware repository does not carry third-party source code. Instead,
``tools/third_party.json`` names each upstream, the exact revision and every
file the build needs, with its SHA-256. This script obtains those files from
their upstream, verifies every hash and only then writes them into place.

Run it once after cloning, inside the ESP-IDF v6.0.1 environment, from the
repository root:

    python tools/fetch_third_party.py

Text files are compared and written with LF line endings, so a Windows
checkout and a Linux checkout produce the same bytes.

Maintainer options:

    --check             verify the files already in the tree; download nothing
    --refresh-hashes    record the hashes of the files currently in the tree
    --override NAME=DIR read one source from a local directory, for example a
                        local clone of a fork that has not been pushed yet
"""

from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
import sys
import tarfile
import urllib.request
from pathlib import Path, PurePosixPath


ROOT = Path(__file__).resolve().parents[1]
MANIFEST = ROOT / "tools" / "third_party.json"
USER_AGENT = "morsescout-fetch-third-party/1"
DOWNLOAD_LIMIT = 256 * 1024 * 1024


class FetchError(RuntimeError):
    pass


def normalize(data: bytes) -> bytes:
    """Return text with LF line endings; leave binary data unchanged."""
    if b"\0" in data:
        return data
    return data.replace(b"\r\n", b"\n")


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def safe_relative(path: str, what: str) -> PurePosixPath:
    candidate = PurePosixPath(path)
    if candidate.is_absolute() or ".." in candidate.parts or not candidate.parts:
        raise FetchError(f"{what} must be a relative path without '..': {path!r}")
    return candidate


def load_manifest() -> dict:
    try:
        manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        raise FetchError(f"cannot read {MANIFEST}: {exc}") from exc
    if manifest.get("schema_version") != 1:
        raise FetchError("unsupported tools/third_party.json schema_version")
    sources = manifest.get("sources", {})
    seen: set[str] = set()
    for entry in manifest.get("files", []):
        if entry.get("source") not in sources:
            raise FetchError(f"unknown source in file entry: {entry!r}")
        safe_relative(entry["from"], "from")
        destination = safe_relative(entry["to"], "to").as_posix()
        if destination in seen:
            raise FetchError(f"duplicate destination: {destination}")
        seen.add(destination)
    return manifest


def apply_edit(data: bytes, entry: dict) -> bytes:
    edit = entry.get("edit")
    if not edit:
        return data
    find = edit["find"].encode("utf-8")
    replace = edit["replace"].encode("utf-8")
    if data.count(find) != 1:
        raise FetchError(
            f"{entry['to']}: expected exactly one '{edit['find']}' in the upstream file")
    return data.replace(find, replace, 1)


def download(url: str) -> bytes:
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    print(f"  downloading {url}")
    with urllib.request.urlopen(request, timeout=120) as response:
        data = response.read(DOWNLOAD_LIMIT + 1)
    if len(data) > DOWNLOAD_LIMIT:
        raise FetchError(f"download exceeds {DOWNLOAD_LIMIT} bytes: {url}")
    return data


class GithubArchive:
    """Members of a GitHub commit archive, read without extracting to disk."""

    def __init__(self, repository: str, commit: str) -> None:
        if len(commit) != 40 or any(c not in "0123456789abcdef" for c in commit):
            raise FetchError(
                f"{repository}: the pinned commit '{commit}' is not a full Git hash")
        url = f"https://codeload.github.com/{repository}/tar.gz/{commit}"
        self._members: dict[str, bytes] = {}
        with tarfile.open(fileobj=io.BytesIO(download(url)), mode="r:gz") as archive:
            for member in archive.getmembers():
                if not member.isfile():
                    continue
                parts = PurePosixPath(member.name).parts
                if len(parts) < 2:
                    continue
                handle = archive.extractfile(member)
                if handle is not None:
                    self._members[PurePosixPath(*parts[1:]).as_posix()] = handle.read()

    def read(self, path: str) -> bytes:
        try:
            return self._members[path]
        except KeyError:
            raise FetchError(f"not present in the archive: {path}") from None


class LocalTree:
    def __init__(self, root: Path) -> None:
        if not root.is_dir():
            raise FetchError(f"directory not found: {root}")
        self._root = root

    def read(self, path: str) -> bytes:
        file_path = self._root.joinpath(*PurePosixPath(path).parts)
        try:
            return file_path.read_bytes()
        except OSError as exc:
            raise FetchError(f"cannot read {file_path}: {exc}") from exc


def open_source(name: str, source: dict, overrides: dict[str, Path]):
    if name in overrides:
        print(f"[{name}] using local override {overrides[name]}")
        return LocalTree(overrides[name])
    origin = source["origin"]
    if origin["type"] == "github":
        print(f"[{name}] {origin['repository']} at {origin['commit']}")
        return GithubArchive(origin["repository"], origin["commit"])
    if origin["type"] == "esp-idf":
        idf_path = os.environ.get("IDF_PATH")
        if not idf_path:
            raise FetchError(
                f"[{name}] IDF_PATH is not set; run this script inside the "
                f"ESP-IDF v{origin['version']} environment")
        component = Path(idf_path).joinpath(*PurePosixPath(origin["path"]).parts)
        print(f"[{name}] ESP-IDF v{origin['version']} {component}")
        return LocalTree(component)
    raise FetchError(f"[{name}] unsupported origin type: {origin['type']}")


def fetch(manifest: dict, overrides: dict[str, Path], force: bool) -> int:
    staged: list[tuple[Path, bytes]] = []
    errors: list[str] = []
    by_source: dict[str, list[dict]] = {}
    for entry in manifest["files"]:
        by_source.setdefault(entry["source"], []).append(entry)

    for name, entries in by_source.items():
        source = manifest["sources"][name]
        reader = open_source(name, source, overrides)
        for entry in entries:
            try:
                data = apply_edit(normalize(reader.read(entry["from"])), entry)
            except FetchError as exc:
                errors.append(str(exc))
                continue
            if sha256(data) != entry["sha256"]:
                hint = ""
                if source["origin"]["type"] == "esp-idf":
                    hint = f" (is ESP-IDF v{source['origin']['version']} active?)"
                errors.append(f"hash mismatch for {entry['to']}{hint}")
                continue
            staged.append((ROOT.joinpath(*PurePosixPath(entry["to"]).parts), data))

    if errors:
        raise FetchError("verification failed; nothing was written:\n  " + "\n  ".join(errors))

    conflicts = [
        path for path, data in staged
        if path.exists() and normalize(path.read_bytes()) != data
    ]
    if conflicts and not force:
        listing = "\n  ".join(str(p.relative_to(ROOT)) for p in conflicts)
        raise FetchError(
            "these files exist with different content; rerun with --force to "
            f"replace them:\n  {listing}")

    written = 0
    for path, data in staged:
        if path.exists() and normalize(path.read_bytes()) == data:
            continue
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        written += 1
    print(f"Verified {len(staged)} third-party files; wrote {written}.")
    return 0


def check(manifest: dict) -> int:
    problems = []
    for entry in manifest["files"]:
        path = ROOT.joinpath(*PurePosixPath(entry["to"]).parts)
        if not path.is_file():
            problems.append(f"missing: {entry['to']}")
        elif sha256(normalize(path.read_bytes())) != entry["sha256"]:
            problems.append(f"differs from the pinned file: {entry['to']}")
    for problem in problems:
        print(problem, file=sys.stderr)
    if problems:
        print(f"{len(problems)} of {len(manifest['files'])} third-party files are not "
              "as pinned. Run: python tools/fetch_third_party.py", file=sys.stderr)
        return 1
    print(f"All {len(manifest['files'])} third-party files match tools/third_party.json.")
    return 0


def refresh_hashes(manifest: dict) -> int:
    changed = 0
    for entry in manifest["files"]:
        path = ROOT.joinpath(*PurePosixPath(entry["to"]).parts)
        digest = sha256(normalize(path.read_bytes()))
        if entry.get("sha256") != digest:
            entry["sha256"] = digest
            changed += 1
    MANIFEST.write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n",
                        encoding="utf-8", newline="\n")
    print(f"Refreshed {changed} hash(es) in {MANIFEST.relative_to(ROOT)}.")
    return 0


def parse_overrides(values: list[str]) -> dict[str, Path]:
    overrides: dict[str, Path] = {}
    for value in values:
        name, separator, directory = value.partition("=")
        if not separator or not name or not directory:
            raise FetchError(f"--override expects NAME=DIRECTORY, got {value!r}")
        overrides[name] = Path(directory).resolve()
    return overrides


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true",
                      help="verify files already in the tree; download nothing")
    mode.add_argument("--refresh-hashes", action="store_true",
                      help="maintainers: record the hashes of the files in the tree")
    parser.add_argument("--override", action="append", default=[], metavar="NAME=DIR",
                        help="read one source from a local directory")
    parser.add_argument("--force", action="store_true",
                        help="replace existing files whose content differs")
    args = parser.parse_args()

    try:
        manifest = load_manifest()
        overrides = parse_overrides(args.override)
        unknown = sorted(set(overrides) - set(manifest["sources"]))
        if unknown:
            raise FetchError(f"unknown source(s) for --override: {', '.join(unknown)}")
        if args.check:
            return check(manifest)
        if args.refresh_hashes:
            return refresh_hashes(manifest)
        return fetch(manifest, overrides, args.force)
    except FetchError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    except OSError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
