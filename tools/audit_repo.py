#!/usr/bin/env python3
"""Check the tracked files for content this repository must not carry.

The public repository holds source, build instructions and source-only tests
- never the disc, the extracted game, or what the build makes from them:
decrypted XEX images, generated HLSL, shader caches, build trees. Those stay
local (docs/next-steps.md, "Publication boundary"). Saying so in a guideline
is not a check; this is the mechanical half of one, meant to run in CI.

What it rejects, over `git ls-files` (so an ignored or never-added file is
not its business):

  1. a path component that belongs to a build or extraction tree:
     game/, game_eu/, game_us/, generated/, .cache/;
  2. a disc or executable extension: .xex, .iso, .xbe (case-insensitive);
  3. content that identifies itself regardless of the name it was given:
     the XEX1/XEX2 magic at offset 0, the ISO 9660 "CD001" volume
     descriptor at 0x8001;
  4. a single tracked file over MAX_FILE_BYTES - game rips arrive in large
     files, and nothing this project writes as source comes close (the
     largest tracked file is under 1.2 MB). Raise the constant deliberately,
     not quietly, if a legitimate file ever needs more.

What it cannot see: generated HLSL that reads like hand-written HLSL, or a
shipped cache kept small and renamed to a source extension. The scan is a
net for accidents, not a proof against a determined author.

The size and magic checks read the worktree copy of each tracked file, so
run it on a clean checkout - which is what CI does.
"""

import argparse
import subprocess
import sys
from pathlib import Path, PurePosixPath

MAX_FILE_BYTES = 4 * 1024 * 1024
BLACKLIST_DIRS = {"game", "game_eu", "game_us", "generated", ".cache"}
BAD_SUFFIXES = {".xex", ".iso", ".xbe"}
ISO9660_MAGIC = b"CD001"
ISO9660_MAGIC_OFFSET = 0x8001  # sector 16 holds the first volume descriptor


def check_path(rel: str) -> list[str]:
    """Rule-based failures that need only the path: directories, suffixes."""
    reasons = []
    path = PurePosixPath(rel)
    for part in path.parts:
        if part.lower() in BLACKLIST_DIRS:
            reasons.append(f"path component '{part}' is not source")
            break
    if path.suffix.lower() in BAD_SUFFIXES:
        reasons.append(f"extension '{path.suffix}' is disc or console data")
    return reasons


def check_content(path: Path) -> list[str]:
    """Rule-based failures that need the bytes: size, XEX and ISO magic."""
    reasons = []
    try:
        size = path.stat().st_size
    except OSError:
        return reasons  # absent from the worktree: nothing to read
    if size > MAX_FILE_BYTES:
        reasons.append(f"{size} bytes exceeds {MAX_FILE_BYTES}")
        return reasons
    try:
        with path.open("rb") as handle:
            if handle.read(4) in (b"XEX1", b"XEX2"):
                reasons.append("XEX magic at offset 0")
            if size > ISO9660_MAGIC_OFFSET + len(ISO9660_MAGIC):
                handle.seek(ISO9660_MAGIC_OFFSET)
                if handle.read(len(ISO9660_MAGIC)) == ISO9660_MAGIC:
                    reasons.append("ISO 9660 volume descriptor at 0x8001")
    except OSError:
        pass
    return reasons


def audit(root: Path) -> tuple[int, list[str]]:
    listing = subprocess.run(
        ["git", "-C", str(root), "ls-files", "-z"],
        check=True,
        stdout=subprocess.PIPE,
    ).stdout
    checked = 0
    violations = []
    for raw in listing.split(b"\0"):
        if not raw:
            continue
        rel = raw.decode("utf-8", "surrogateescape")
        checked += 1
        reasons = check_path(rel)
        if not reasons:
            reasons = check_content(root / rel)
        if reasons:
            violations.append(f"{rel}: {'; '.join(reasons)}")
    return checked, violations


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "root",
        nargs="?",
        default=".",
        help="repository to audit (default: the current directory)",
    )
    args = parser.parse_args()

    root = Path(args.root)
    try:
        checked, violations = audit(root)
    except FileNotFoundError:
        print("audit: git is not on PATH", file=sys.stderr)
        return 2
    except subprocess.CalledProcessError as error:
        print(f"audit: git ls-files failed in {root}: {error}", file=sys.stderr)
        return 2

    for line in violations:
        print(f"audit: {line}")
    print(f"audit: {checked} file(s) checked, {len(violations)} violation(s)")
    return 1 if violations else 0


if __name__ == "__main__":
    sys.exit(main())
