#!/usr/bin/env python3
"""Publish an ESP32 firmware binary and latest.json manifest to GitHub Pages."""

import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Optional, Tuple

ESP_APP_DESC_MAGIC = 0xABCD5432
ESP_APP_DESC_OFFSET = 0x20
ESP_APP_DESC_VERSION_OFFSET = 0x30
ESP_APP_DESC_VERSION_SIZE = 32
DEFAULT_BASE_URL = "https://gsbernstein.github.io/embedded-app"
SEMVER_RE = re.compile(r"^(\d+)\.(\d+)\.(\d+)$")


def normalize_version(raw: str) -> str:
    """Normalize versions like 'release/v1.6.1' or 'v1.6.1' to '1.6.1' and validate semver."""
    version = raw.strip()
    if version.startswith("release/v"):
        version = version[len("release/v") :]
    elif version.startswith("v"):
        version = version[1:]

    if not SEMVER_RE.match(version):
        raise ValueError(f"Version '{raw}' is not valid semantic version X.Y.Z")
    return version


def semver_tuple(version: str) -> Tuple[int, int, int]:
    match = SEMVER_RE.match(version)
    if not match:
        raise ValueError(f"Invalid semantic version: {version}")
    return (int(match.group(1)), int(match.group(2)), int(match.group(3)))


def extract_embedded_version(bin_path: Path) -> Tuple[str, Optional[str]]:
    """Read raw esp_app_desc_t.version and extracted semver from an ESP32 .bin image."""
    data = bin_path.read_bytes()
    if len(data) < ESP_APP_DESC_VERSION_OFFSET + ESP_APP_DESC_VERSION_SIZE:
        raise ValueError(f"Binary {bin_path} is too small ({len(data)} bytes) to contain esp_app_desc_t")

    (magic,) = struct.unpack_from("<I", data, ESP_APP_DESC_OFFSET)
    if magic != ESP_APP_DESC_MAGIC:
        raise ValueError(
            f"Binary {bin_path} does not have esp_app_desc_t magic 0x{ESP_APP_DESC_MAGIC:08x} "
            f"(got 0x{magic:08x})"
        )

    raw_bytes = data[
        ESP_APP_DESC_VERSION_OFFSET : ESP_APP_DESC_VERSION_OFFSET + ESP_APP_DESC_VERSION_SIZE
    ]
    raw_version = raw_bytes.split(b"\x00", 1)[0].decode("utf-8", errors="replace").strip()

    # Mirror src/Version.cpp ExtractVersion()
    extracted: Optional[str] = None
    if "release/v" in raw_version:
        after = raw_version.split("release/v", 1)[1]
        candidate = after.split("-", 1)[0]
        if SEMVER_RE.match(candidate):
            extracted = candidate
    else:
        candidate = raw_version[1:] if raw_version.startswith("v") else raw_version
        candidate = candidate.split("-", 1)[0]
        if SEMVER_RE.match(candidate):
            extracted = candidate

    return raw_version, extracted


def run_cmd(
    cmd: list[str],
    cwd: Optional[Path] = None,
    capture: bool = False,
    check: bool = True,
) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        cmd,
        cwd=str(cwd) if cwd else None,
        text=True,
        capture_output=capture,
        check=check,
    )


def detect_remote(repo_root: Path, requested: Optional[str]) -> str:
    if requested:
        return requested
    remotes_proc = run_cmd(["git", "remote"], cwd=repo_root, capture=True)
    remotes = [line.strip() for line in remotes_proc.stdout.splitlines() if line.strip()]
    if "gsbernstein" in remotes:
        return "gsbernstein"
    if "origin" in remotes:
        return "origin"
    if remotes:
        return remotes[0]
    raise RuntimeError("No git remotes configured")


def derive_base_url(repo_root: Path, remote: str, requested: Optional[str]) -> str:
    if requested:
        return requested.rstrip("/")

    proc = run_cmd(["git", "remote", "get-url", remote], cwd=repo_root, capture=True, check=False)
    if proc.returncode == 0:
        url = proc.stdout.strip()
        match = re.search(r"github\.com[:/]([^/]+)/([^/]+?)(?:\.git)?$", url)
        if match:
            owner, repo = match.group(1), match.group(2)
            return f"https://{owner}.github.io/{repo}"

    return DEFAULT_BASE_URL


def default_release_notes(repo_root: Path, version: str) -> str:
    tag_name = f"release/v{version}"
    tag_proc = run_cmd(
        ["git", "tag", "-n99", "--format=%(contents)", tag_name],
        cwd=repo_root,
        capture=True,
        check=False,
    )
    if tag_proc.returncode == 0 and tag_proc.stdout.strip():
        return tag_proc.stdout.strip()

    log_proc = run_cmd(
        ["git", "log", "-1", "--pretty=%s"],
        cwd=repo_root,
        capture=True,
        check=False,
    )
    if log_proc.returncode == 0 and log_proc.stdout.strip():
        return log_proc.stdout.strip()

    return f"Firmware release {version}"


def compute_md5(path: Path) -> str:
    digest = hashlib.md5()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


def prune_old_versions(firmware_dir: Path, keep: int, current_version: str) -> list[str]:
    if keep <= 0 or not firmware_dir.exists():
        return []

    versioned: list[Tuple[Tuple[int, int, int], str, Path]] = []
    for entry in firmware_dir.iterdir():
        if not entry.is_dir() or not entry.name.startswith("v"):
            continue
        ver_str = entry.name[1:]
        if not SEMVER_RE.match(ver_str):
            continue
        versioned.append((semver_tuple(ver_str), ver_str, entry))

    versioned.sort(key=lambda item: item[0], reverse=True)
    removed: list[str] = []
    kept_count = 0
    for _, ver_str, entry in versioned:
        if ver_str == current_version or kept_count < keep:
            kept_count += 1
            continue
        shutil.rmtree(entry)
        removed.append(ver_str)
    return removed


def build_firmware(repo_root: Path, target: str, version: str) -> None:
    env = os.environ.copy()
    env["TARGET"] = target
    env["PROJECT_VER"] = f"release/v{version}"
    print(f"Building firmware TARGET={target} PROJECT_VER=release/v{version}...")
    subprocess.run(["make", "build"], cwd=str(repo_root), env=env, check=True)


def publish_to_branch(
    repo_root: Path,
    remote: str,
    branch: str,
    bin_path: Path,
    version: str,
    manifest_json: str,
    keep: int,
) -> None:
    ls_proc = run_cmd(
        ["git", "ls-remote", "--heads", remote, branch],
        cwd=repo_root,
        capture=True,
    )
    branch_exists = bool(ls_proc.stdout.strip())

    with tempfile.TemporaryDirectory(prefix="fw-publish-") as tmp_str:
        worktree_dir = Path(tmp_str) / "worktree"
        temp_orphan_branch: Optional[str] = None

        if branch_exists:
            print(f"Fetching {remote}/{branch}...")
            run_cmd(["git", "fetch", remote, branch], cwd=repo_root)
            run_cmd(
                ["git", "worktree", "add", "--detach", str(worktree_dir), "FETCH_HEAD"],
                cwd=repo_root,
            )
        else:
            print(f"Creating new orphan branch '{branch}' on {remote}...")
            temp_orphan_branch = f"_publish_tmp_{os.getpid()}"
            run_cmd(["git", "worktree", "add", "--detach", str(worktree_dir), "HEAD"], cwd=repo_root)
            run_cmd(["git", "checkout", "--orphan", temp_orphan_branch], cwd=worktree_dir)
            run_cmd(["git", "rm", "-rf", "--quiet", "."], cwd=worktree_dir, check=False)

        try:
            (worktree_dir / ".nojekyll").touch()

            firmware_dir = worktree_dir / "firmware"
            version_dir = firmware_dir / f"v{version}"
            version_dir.mkdir(parents=True, exist_ok=True)

            shutil.copy2(bin_path, version_dir / "embedded-app.bin")
            (firmware_dir / "latest.json").write_text(manifest_json, encoding="utf-8")

            pruned = prune_old_versions(firmware_dir, keep, version)
            if pruned:
                print(f"Pruned old firmware versions: {', '.join(pruned)}")

            run_cmd(["git", "add", "-A"], cwd=worktree_dir)
            status_proc = run_cmd(["git", "status", "--porcelain"], cwd=worktree_dir, capture=True)
            if not status_proc.stdout.strip():
                print("No changes to commit on gh-pages; manifest and binary are already up to date.")
                return

            run_cmd(
                ["git", "commit", "-m", f"Publish firmware v{version}"],
                cwd=worktree_dir,
            )
            print(f"Pushing to {remote} {branch}...")
            run_cmd(
                ["git", "push", remote, f"HEAD:refs/heads/{branch}"],
                cwd=worktree_dir,
            )
        finally:
            run_cmd(
                ["git", "worktree", "remove", "--force", str(worktree_dir)],
                cwd=repo_root,
                check=False,
            )
            if temp_orphan_branch:
                run_cmd(
                    ["git", "branch", "-D", temp_orphan_branch],
                    cwd=repo_root,
                    check=False,
                )


def parse_args(argv: Optional[list[str]] = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Build/package an ESP32 firmware binary and publish it to GitHub Pages."
    )
    parser.add_argument(
        "--version",
        help="Semantic version X.Y.Z (accepts vX.Y.Z or release/vX.Y.Z). Required with --build.",
    )
    parser.add_argument(
        "--bin",
        help="Path to embedded-app.bin (default: build-<target>/embedded-app.bin).",
    )
    parser.add_argument(
        "--build",
        action="store_true",
        help="Run 'TARGET=<target> PROJECT_VER=release/v<version> make build' before publishing.",
    )
    parser.add_argument(
        "--target",
        default="glasses-release",
        help="Build target name used for --build and default --bin path (default: glasses-release).",
    )
    parser.add_argument(
        "--release-notes",
        default=None,
        help="Release notes string for latest.json (defaults to tag message or latest commit subject).",
    )
    parser.add_argument(
        "--base-url",
        default=None,
        help=f"Base GitHub Pages URL (default: derived from git remote or {DEFAULT_BASE_URL}).",
    )
    parser.add_argument(
        "--remote",
        default=None,
        help="Git remote to push the Pages branch to (default: gsbernstein if present, else origin).",
    )
    parser.add_argument(
        "--branch",
        default="gh-pages",
        help="Branch to publish firmware artifacts to (default: gh-pages).",
    )
    parser.add_argument(
        "--keep",
        type=int,
        default=5,
        help="Maximum number of historical version directories to retain (default: 5).",
    )
    mode_group = parser.add_mutually_exclusive_group()
    mode_group.add_argument(
        "--push",
        action="store_true",
        help="Commit and push the firmware artifact and manifest to the Pages branch.",
    )
    mode_group.add_argument(
        "--dry-run",
        action="store_true",
        help="Validate binary and print the generated manifest without modifying git (default).",
    )
    parser.add_argument(
        "--force",
        action="store_true",
        help="Allow publishing even if the binary's embedded esp_app_desc_t version mismatches --version.",
    )
    return parser.parse_args(argv)


def main(argv: Optional[list[str]] = None) -> int:
    args = parse_args(argv)
    repo_root = Path(__file__).resolve().parent.parent

    if args.build and not args.version:
        print("Error: --version is required when --build is set.", file=sys.stderr)
        return 2

    requested_version: Optional[str] = None
    if args.version:
        try:
            requested_version = normalize_version(args.version)
        except ValueError as exc:
            print(f"Error: {exc}", file=sys.stderr)
            return 2

    if args.build:
        assert requested_version is not None
        build_firmware(repo_root, args.target, requested_version)

    bin_path = Path(args.bin) if args.bin else repo_root / f"build-{args.target}" / "embedded-app.bin"
    if not bin_path.is_absolute():
        bin_path = (Path.cwd() / bin_path).resolve()

    if not bin_path.is_file():
        print(f"Error: Firmware binary not found at {bin_path}", file=sys.stderr)
        return 1

    try:
        raw_embedded, embedded_semver = extract_embedded_version(bin_path)
    except ValueError as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 1

    if requested_version is None:
        if embedded_semver is None:
            print(
                f"Error: Could not extract semantic version from binary header ('{raw_embedded}'); "
                "pass --version explicitly.",
                file=sys.stderr,
            )
            return 1
        version = embedded_semver
    else:
        version = requested_version
        if embedded_semver != version and not args.force:
            print(
                f"Error: Embedded binary version '{raw_embedded}' (parsed as '{embedded_semver}') "
                f"does not match requested version '{version}'.\n"
                f"Rebuild with PROJECT_VER=release/v{version} to prevent an infinite OTA update loop, "
                "or pass --force to override.",
                file=sys.stderr,
            )
            return 1

    if "-" in raw_embedded and not args.force:
        print(
            f"Warning: Embedded binary version '{raw_embedded}' contains a git suffix; "
            "SemanticVersionString() truncates at '-', which is fine if the prefix matches "
            f"'{version}'.",
            file=sys.stderr,
        )

    remote = detect_remote(repo_root, args.remote)
    base_url = derive_base_url(repo_root, remote, args.base_url)
    release_notes = (
        args.release_notes if args.release_notes is not None else default_release_notes(repo_root, version)
    )

    file_size = bin_path.stat().st_size
    md5_hash = compute_md5(bin_path)
    artifact_url = f"{base_url}/firmware/v{version}/embedded-app.bin"
    manifest_url = f"{base_url}/firmware/latest.json"

    manifest = {
        "latest_glasses_firmware": {
            "version": version,
            "url": artifact_url,
            "file_size": file_size,
            "md5_hash": md5_hash,
            "release_notes": release_notes,
        }
    }
    manifest_json = json.dumps(manifest, indent=2) + "\n"

    print(f"Binary:           {bin_path}")
    print(f"Embedded version: {raw_embedded} (semver: {embedded_semver})")
    print(f"Publish version:  {version}")
    print(f"File size:        {file_size} bytes")
    print(f"MD5:              {md5_hash}")
    print(f"Manifest URL:     {manifest_url}")
    print(f"Artifact URL:     {artifact_url}")
    print("\nGenerated latest.json:")
    print(manifest_json, end="")

    if not args.push:
        print("\nDry run only (pass --push to commit and push to GitHub Pages).")
        return 0

    publish_to_branch(
        repo_root=repo_root,
        remote=remote,
        branch=args.branch,
        bin_path=bin_path,
        version=version,
        manifest_json=manifest_json,
        keep=args.keep,
    )
    print(f"\nPublished firmware v{version} to {remote}/{args.branch}.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
