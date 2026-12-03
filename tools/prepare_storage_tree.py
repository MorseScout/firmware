"""Stage board-specific files for the internal FAT storage image."""

from __future__ import annotations

import argparse
import json
import shutil
from pathlib import Path


PROFILES = ("waveshare", "elecrow")


def prepare_storage_tree(
    source: Path, output: Path, profile: str, hardware_overlay: Path | None = None
) -> None:
    source = source.resolve()
    output = output.resolve()

    if profile not in PROFILES:
        raise ValueError(f"unsupported board profile: {profile}")
    if not source.is_dir():
        raise ValueError(f"storage source is not a directory: {source}")
    if output == source or source in output.parents or output in source.parents:
        raise ValueError("storage source and output must not contain one another")

    if output.exists():
        shutil.rmtree(output)

    ignored = shutil.ignore_patterns("books") if profile == "elecrow" else None
    shutil.copytree(source, output, ignore=ignored)

    if hardware_overlay is not None:
        base_path = output / "device_config.json"
        base = json.loads(base_path.read_text(encoding="utf-8"))
        overlay = json.loads(hardware_overlay.read_text(encoding="utf-8"))
        base["board"] = overlay["board"]
        base["hardware"] = overlay["hardware"]
        base_path.write_text(json.dumps(base, indent=2) + "\n", encoding="utf-8")


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--profile", choices=PROFILES, required=True)
    parser.add_argument("--hardware-overlay", type=Path)
    args = parser.parse_args()
    prepare_storage_tree(args.source, args.output, args.profile, args.hardware_overlay)


if __name__ == "__main__":
    main()
