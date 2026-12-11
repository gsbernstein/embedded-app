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
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path
from typing import Optional

ESP_APP_DESC_MAGIC = 0xABCD5432
ESP_APP_DESC_OFFSET = 0x20
ESP_APP_DESC_VERSION_OFFSET = 0x30
ESP_APP_DESC_VERSION_SIZE = 32
ESP_APP_DESC_TIME_OFFSET = 0x70
ESP_APP_DESC_TIME_SIZE = 16
ESP_APP_DESC_DATE_OFFSET = 0x80
ESP_APP_DESC_DATE_SIZE = 16
ESP_APP_DESC_SHA256_OFFSET = 0xB0
ESP_APP_DESC_SHA256_SIZE = 32
DEFAULT_BASE_URL = "https://gsbernstein.github.io/embedded-app"


@dataclass(frozen=True)
class AppMetadata:
    version: str
    compile_time: str
    app_sha256: str


def decode_c_str(raw: bytes) -> str:
    return raw.split(b"\x00", 1)[0].decode("utf-8", errors="replace").strip()


def parse_compile_time_iso(date_str: str, time_str: str) -> str:
    """Parse C __DATE__ ('Dec  5 2026') or ISO date ('2026-12-05') + time ('HH:MM:SS')."""
    normalized_date = " ".join(date_str.strip().split())
    normalized_time = time_str.strip()
    for fmt in ("%b %d %Y %H:%M:%S", "%Y-%m-%d %H:%M:%S"):
        try:
            dt = datetime.strptime(f"{normalized_date} {normalized_time}", fmt)
            return dt.strftime("%Y-%m-%dT%H:%M:%S")
        except ValueError:
            continue
    raise ValueError(f"Unrecognized esp_app_desc_t compile date/time: '{date_str}' '{time_str}'")


def extract_app_metadata(bin_path: Path, repo_root: Path) -> AppMetadata:
    """Extract version, ISO compile_time, and app_elf_sha256 from an ESP32 .bin image."""
    data = bin_path.read_bytes()
    min_size = ESP_APP_DESC_SHA256_OFFSET + ESP_APP_DESC_SHA256_SIZE
    if len(data) < min_size:
        raise ValueError(f"Binary {bin_path} is too small ({len(data)} bytes) to contain esp_app_desc_t")

    (magic,) = struct.unpack_from("<I", data, ESP_APP_DESC_OFFSET)
    if magic != ESP_APP_DESC_MAGIC:
        raise ValueError(
            f"Binary {bin_path} does not have esp_app_desc_t magic 0x{ESP_APP_DESC_MAGIC:08x} "
            f"(got 0x{magic:08x})"
        )

    raw_version = decode_c_str(
        data[ESP_APP_DESC_VERSION_OFFSET : ESP_APP_DESC_VERSION_OFFSET + ESP_APP_DESC_VERSION_SIZE]
    )
    if not raw_version:
        proc = run_cmd(
            ["git", "rev-parse", "--short", "HEAD"],
            cwd=repo_root,
            capture=True,
            check=False,
        )
        raw_version = proc.stdout.strip() if proc.returncode == 0 and proc.stdout.strip() else "dev"

    raw_time = decode_c_str(
        data[ESP_APP_DESC_TIME_OFFSET : ESP_APP_DESC_TIME_OFFSET + ESP_APP_DESC_TIME_SIZE]
    )
    raw_date = decode_c_str(
        data[ESP_APP_DESC_DATE_OFFSET : ESP_APP_DESC_DATE_OFFSET + ESP_APP_DESC_DATE_SIZE]
    )
    compile_time = parse_compile_time_iso(raw_date, raw_time)

    sha_bytes = data[ESP_APP_DESC_SHA256_OFFSET : ESP_APP_DESC_SHA256_OFFSET + ESP_APP_DESC_SHA256_SIZE]
    app_sha256 = sha_bytes.hex()

    return AppMetadata(
        version=raw_version,
        compile_time=compile_time,
        app_sha256=app_sha256,
    )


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


def detect_remote(repo_root: Path, requested: Optional[str]) -> Optional[str]:
    if requested:
        return requested
    remotes_proc = run_cmd(["git", "remote"], cwd=repo_root, capture=True, check=False)
    if remotes_proc.returncode != 0:
        return None
    remotes = [line.strip() for line in remotes_proc.stdout.splitlines() if line.strip()]
    if "gsbernstein" in remotes:
        return "gsbernstein"
    if "origin" in remotes:
        return "origin"
    return remotes[0] if remotes else None


def derive_base_url(repo_root: Path, remote: Optional[str], requested: Optional[str]) -> str:
    if requested:
        return requested.rstrip("/")

    if remote:
        proc = run_cmd(["git", "remote", "get-url", remote], cwd=repo_root, capture=True, check=False)
        if proc.returncode == 0:
            url = proc.stdout.strip()
            match = re.search(r"github\.com[:/]([^/]+)/([^/]+?)(?:\.git)?$", url)
            if match:
                owner, repo = match.group(1), match.group(2)
                return f"https://{owner}.github.io/{repo}"

    return DEFAULT_BASE_URL


def default_release_notes(repo_root: Path) -> str:
    log_proc = run_cmd(
        ["git", "log", "-1", "--pretty=%s"],
        cwd=repo_root,
        capture=True,
        check=False,
    )
    if log_proc.returncode == 0 and log_proc.stdout.strip():
        return log_proc.stdout.strip()

    return "Firmware update"


def compute_md5(path: Path) -> str:
    digest = hashlib.md5()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


def build_firmware(repo_root: Path, target: str) -> None:
    print(f"Building firmware TARGET={target}...")
    subprocess.run(["make", f"TARGET={target}", "build"], cwd=str(repo_root), check=True)


def copy_web_assets(repo_root: Path, dest_dir: Path) -> None:
    web_dir = repo_root / "web"
    if web_dir.is_dir():
        shutil.copytree(web_dir, dest_dir, dirs_exist_ok=True)


def publish_to_branch(
    repo_root: Path,
    remote: str,
    branch: str,
    bin_path: Optional[Path] = None,
    metadata: Optional[AppMetadata] = None,
    manifest_json: Optional[str] = None,
) -> None:
    with tempfile.TemporaryDirectory(prefix="fw-publish-") as tmp_str:
        worktree_dir = Path(tmp_str) / "worktree"
        temp_orphan_branch = f"_publish_tmp_{os.getpid()}"

        run_cmd(["git", "worktree", "add", "--detach", str(worktree_dir), "HEAD"], cwd=repo_root)
        run_cmd(["git", "checkout", "--orphan", temp_orphan_branch], cwd=worktree_dir)
        run_cmd(["git", "rm", "-rf", "--quiet", "."], cwd=worktree_dir, check=False)

        try:
            (worktree_dir / ".nojekyll").touch()
            copy_web_assets(repo_root, worktree_dir)

            if bin_path is not None and metadata is not None and manifest_json is not None:
                firmware_dir = worktree_dir / "firmware"
                firmware_dir.mkdir(parents=True, exist_ok=True)

                shutil.copy2(bin_path, firmware_dir / "latest.bin")
                (firmware_dir / "latest.json").write_text(manifest_json, encoding="utf-8")
                commit_msg = f"Publish firmware {metadata.compile_time} ({metadata.app_sha256[:12]})"
            else:
                ls_remote = run_cmd(
                    ["git", "ls-remote", "--heads", remote, branch],
                    cwd=repo_root,
                    capture=True,
                )
                if ls_remote.stdout.strip():
                    run_cmd(
                        [
                            "git",
                            "fetch",
                            "--depth",
                            "1",
                            remote,
                            f"refs/heads/{branch}:refs/remotes/{remote}/{branch}",
                        ],
                        cwd=repo_root,
                        capture=True,
                    )
                    ls_proc = run_cmd(
                        ["git", "ls-tree", f"refs/remotes/{remote}/{branch}", "--", "firmware"],
                        cwd=worktree_dir,
                        capture=True,
                    )
                    if ls_proc.stdout.strip():
                        run_cmd(
                            [
                                "git",
                                "checkout",
                                f"refs/remotes/{remote}/{branch}",
                                "--",
                                "firmware",
                            ],
                            cwd=worktree_dir,
                        )
                head_proc = run_cmd(
                    ["git", "rev-parse", "--short", "HEAD"],
                    cwd=repo_root,
                    capture=True,
                    check=False,
                )
                rev = (
                    head_proc.stdout.strip()
                    if head_proc.returncode == 0 and head_proc.stdout.strip()
                    else "HEAD"
                )
                commit_msg = f"Publish web app ({rev})"

            run_cmd(["git", "add", "-A"], cwd=worktree_dir)
            run_cmd(
                [
                    "git",
                    "commit",
                    "-m",
                    commit_msg,
                ],
                cwd=worktree_dir,
            )
            print(f"Force-pushing single-commit '{branch}' to {remote}...")
            run_cmd(
                ["git", "push", "--force", remote, f"HEAD:refs/heads/{branch}"],
                cwd=worktree_dir,
            )
        finally:
            run_cmd(
                ["git", "worktree", "remove", "--force", str(worktree_dir)],
                cwd=repo_root,
                check=False,
            )
            run_cmd(
                ["git", "branch", "-D", temp_orphan_branch],
                cwd=repo_root,
                check=False,
            )


def parse_args(argv: Optional[list[str]] = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Build/package an ESP32 firmware binary and publish latest.bin + latest.json to GitHub Pages."
    )
    parser.add_argument(
        "--bin",
        help="Path to embedded-app.bin (default: build-<target>/embedded-app.bin).",
    )
    parser.add_argument(
        "--build",
        action="store_true",
        help="Run 'TARGET=<target> make build' before publishing.",
    )
    parser.add_argument(
        "--target",
        default="glasses-release",
        choices=["glasses-release", "glasses-debug"],
        help="Build target name used for --build and default --bin path (default: glasses-release).",
    )
    parser.add_argument(
        "--release-notes",
        default=None,
        help="Release notes string for latest.json (defaults to latest commit subject).",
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
        "--deploy-branch",
        default="last-deploy",
        help="Branch to force-push to HEAD after publishing (default: last-deploy, pass '' to disable).",
    )
    parser.add_argument(
        "--web-only",
        action="store_true",
        help="Publish only static web assets from web/ to GitHub Pages, preserving existing firmware/.",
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
    return parser.parse_args(argv)


def main(argv: Optional[list[str]] = None) -> int:
    args = parse_args(argv)
    repo_root = Path(__file__).resolve().parent.parent

    remote = detect_remote(repo_root, args.remote)
    base_url = derive_base_url(repo_root, remote, args.base_url)

    if args.push:
        if not remote:
            print("Error: No git remote configured to push to.", file=sys.stderr)
            return 1
        status_proc = run_cmd(["git", "status", "--porcelain"], cwd=repo_root, capture=True)
        if status_proc.stdout.strip():
            print(
                "Error: Working tree has uncommitted changes. Commit or stash before publishing.",
                file=sys.stderr,
            )
            return 1
        if not args.web_only and base_url != DEFAULT_BASE_URL and args.base_url is None:
            print(
                f"Error: Derived publishing URL '{base_url}' does not match '{DEFAULT_BASE_URL}'. "
                "Use --remote gsbernstein or pass --base-url explicitly.",
                file=sys.stderr,
            )
            return 1

    if args.web_only:
        web_dir = repo_root / "web"
        if not web_dir.is_dir():
            print(f"Error: Web directory not found at {web_dir}", file=sys.stderr)
            return 1
        web_files = sorted(p.relative_to(web_dir).as_posix() for p in web_dir.rglob("*") if p.is_file())
        print(f"Web dir:      {web_dir}")
        print(f"Web files:    {len(web_files)} ({', '.join(web_files)})")
        if not args.push:
            print("\nDry run only (pass --push to commit and push to GitHub Pages).")
            return 0
        publish_to_branch(
            repo_root=repo_root,
            remote=remote,
            branch=args.branch,
        )
        print(f"\nPublished web app to {remote}/{args.branch}.")
        return 0

    if args.build:
        build_firmware(repo_root, args.target)

    bin_path = Path(args.bin) if args.bin else repo_root / f"build-{args.target}" / "embedded-app.bin"
    if not bin_path.is_absolute():
        bin_path = (Path.cwd() / bin_path).resolve()

    if not bin_path.is_file():
        print(f"Error: Firmware binary not found at {bin_path}", file=sys.stderr)
        return 1

    try:
        metadata = extract_app_metadata(bin_path, repo_root)
    except ValueError as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 1

    release_notes = args.release_notes if args.release_notes is not None else default_release_notes(repo_root)

    file_size = bin_path.stat().st_size
    md5_hash = compute_md5(bin_path)
    artifact_url = f"{base_url}/firmware/latest.bin"
    manifest_url = f"{base_url}/firmware/latest.json"

    manifest = {
        "latest_glasses_firmware": {
            "version": metadata.version,
            "app_sha256": metadata.app_sha256,
            "compile_time": metadata.compile_time,
            "url": artifact_url,
            "file_size": file_size,
            "md5_hash": md5_hash,
            "release_notes": release_notes,
        }
    }
    manifest_json = json.dumps(manifest, indent=2) + "\n"

    print(f"Binary:       {bin_path}")
    print(f"Version:      {metadata.version}")
    print(f"App SHA256:   {metadata.app_sha256}")
    print(f"Compile time: {metadata.compile_time}")
    print(f"File size:    {file_size} bytes")
    print(f"MD5:          {md5_hash}")
    print(f"Manifest URL: {manifest_url}")
    print(f"Artifact URL: {artifact_url}")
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
        metadata=metadata,
        manifest_json=manifest_json,
    )
    if args.deploy_branch:
        print(f"Updating '{args.deploy_branch}' on {remote} to HEAD...")
        run_cmd(
            ["git", "push", "--force", remote, f"HEAD:refs/heads/{args.deploy_branch}"],
            cwd=repo_root,
        )
    print(f"\nPublished latest firmware ({metadata.compile_time}) to {remote}/{args.branch}.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
