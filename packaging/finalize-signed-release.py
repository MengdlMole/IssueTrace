#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Finalize a clean, unpacked IssueTrace candidate on the target operating system."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile


REPO = Path(__file__).resolve().parent.parent
MANIFEST = "release-manifest.json"


def run(*command, **kwargs):
    return subprocess.run([str(part) for part in command], check=True, **kwargs)


def digest(path):
    with path.open("rb") as source:
        result = hashlib.sha256()
        while chunk := source.read(1024 * 1024):
            result.update(chunk)
        return result.hexdigest()


def files_under(root):
    files = {}
    for path in root.rglob("*"):
        if path.is_symlink():
            if os.path.isabs(os.readlink(path)) or not path.resolve(strict=True).is_relative_to(root):
                raise ValueError(f"Package symlink leaves the candidate: {path}")
        elif path.is_file():
            files[path.relative_to(root).as_posix()] = path
        elif not path.is_dir():
            raise ValueError(f"Unexpected package entry: {path}")
    return files


def verify_desk(root, version, os_name):
    files = files_under(root)
    manifest = json.loads(files.pop(MANIFEST).read_text(encoding="utf-8"))
    expected = {"schemaVersion": 1, "product": "IssueTrace", "version": version,
                "platform": os_name, "architecture": "arm64" if os_name == "macos" else "x86_64"}
    if any(manifest.get(key) != value for key, value in expected.items()):
        raise ValueError("Desk manifest does not match the requested product, version and platform")
    entries = manifest["files"]
    listed = {entry["path"]: entry for entry in entries}
    if len(listed) != len(entries) or listed.keys() != files.keys():
        raise ValueError("Desk candidate files differ from its release manifest")
    for name, path in files.items():
        entry = listed[name]
        if entry["size"] != path.stat().st_size or entry["sha256"] != digest(path):
            raise ValueError(f"Desk candidate failed manifest verification: {name}")


def check_version(binary, version):
    output = run(binary, "--version", stdout=subprocess.PIPE, text=True).stdout.strip()
    if output.split()[-1:] != [version]:
        raise ValueError(f"Unexpected package executable version: {binary.name}")


def inspect(args, candidate):
    files = files_under(candidate)
    prefix = "IssueTrace" if args.product == "desk" else "IssueTrace-Relay"
    arch = "arm64" if args.os == "macos" else "x86_64"
    name = f"{prefix}-{args.version}-{args.os}-{arch}"
    if candidate.name != name:
        raise ValueError(f"Expected extracted candidate directory named {name}")
    if args.product == "desk":
        verify_desk(candidate, args.version, args.os)
        if args.os == "macos":
            required = ["IssueTrace.app/Contents/MacOS/IssueTrace", "bin/IssueTraceUpdater",
                        "bin/issuetrace-cli"]
            metadata = candidate / "IssueTrace.app/Contents/Info.plist"
            with metadata.open("rb") as plist:
                bundle_id = plistlib.load(plist).get("CFBundleIdentifier", "")
            if not args.bundle_id or args.bundle_id != bundle_id or bundle_id == "io.issuetrace.desktop.dev":
                raise ValueError("Desk needs a matching, publisher-controlled --bundle-id")
        else:
            required = ["IssueTrace.exe", "IssueTraceUpdater.exe", "issuetrace-cli.exe"]
    else:
        required = ["bin/issuetrace-relay" + (".exe" if args.os == "windows" else "")]
        required += ["bin/issuetrace-relay-cli", "share/issuetrace-relay/index.html", "config.example.json"]
    for name in required:
        if name not in files:
            raise ValueError(f"Candidate is missing {name}")


def mac_sign(root, identity):
    def sign(path):
        run("codesign", "--force", "--sign", identity, "--options", "runtime", "--timestamp", path)

    # Some Qt libraries are not marked executable but still contain Mach-O code.
    bundles = []
    for path in sorted(root.rglob("*"), key=lambda item: len(item.parts), reverse=True):
        if path.is_symlink():
            continue
        if path.is_dir() and path.suffix in {".app", ".framework", ".xpc", ".bundle", ".appex"}:
            bundles.append(path)
        elif path.is_file():
            with path.open("rb") as source:
                magic = source.read(4)
            if magic in {b"\xfe\xed\xfa\xce", b"\xce\xfa\xed\xfe", b"\xfe\xed\xfa\xcf",
                         b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xbe\xba\xfe\xca",
                         b"\xca\xfe\xba\xbf", b"\xbf\xba\xfe\xca"}:
                sign(path)
    for bundle in bundles:
        sign(bundle)
    for entry in (root / "IssueTrace.app", root / "bin/IssueTraceUpdater",
                  root / "bin/issuetrace-cli", root / "bin/issuetrace-relay"):
        # The CLI script in the Relay package has no Mach-O signature.
        if entry.is_dir() or (entry.is_file() and
                              (entry.name != "issuetrace-cli" or (root / "IssueTrace.app").is_dir())):
            run("codesign", "--verify", "--strict", "--deep", entry)


def notarize(artifact, profile):
    response = subprocess.run(
        ["xcrun", "notarytool", "submit", str(artifact), "--keychain-profile", profile,
         "--wait", "--output-format", "json"], stdout=subprocess.PIPE, text=True)
    result = json.loads(response.stdout) if response.stdout.strip() else {}
    if response.returncode != 0 or result.get("status") != "Accepted":
        raise ValueError(f"Apple notarization did not accept the artifact: {result.get('id', 'no submission ID')}")
    print(f"Apple notarization accepted: {result['id']}")


def archive_zip(root, destination):
    run("cmake", "-E", "tar", "cf", destination, "--format=zip", "--", root.name, cwd=root.parent)


def rebuild_desk_manifest(root, args):
    run("cmake", f"-DPACKAGE_ROOT={root}", f"-DVERSION={args.version}",
        f"-DPLATFORM={args.os}", f"-DARCHITECTURE={'arm64' if args.os == 'macos' else 'x86_64'}",
        "-P", REPO / "packaging/generate-release-manifest.cmake")
    verify_desk(root, args.version, args.os)


def finalize_mac(root, work, args):
    if not args.identity or not args.notary_profile:
        raise ValueError("Provide a Developer ID identity and saved notarytool keychain profile")
    identities = run("security", "find-identity", "-v", "-p", "codesigning",
                     stdout=subprocess.PIPE, text=True).stdout
    if not any(args.identity in line and "Developer ID Application:" in line for line in identities.splitlines()):
        raise ValueError("Selected Developer ID Application identity is unavailable")
    mac_sign(root, args.identity)
    if args.product == "relay":
        check_version(root / "bin/issuetrace-relay", args.version)
        dmg = work / (root.name + ".dmg")
        run("hdiutil", "create", "-srcfolder", root, "-volname", root.name, "-format", "UDZO", dmg)
        run("codesign", "--sign", args.identity, "--timestamp", dmg)
        notarize(dmg, args.notary_profile)
        run("xcrun", "stapler", "staple", dmg)
        run("xcrun", "stapler", "validate", dmg)
        run("hdiutil", "verify", dmg)
        mounted = work / "relay-smoke"
        mounted.mkdir()
        run("hdiutil", "attach", "-readonly", "-nobrowse", "-mountpoint", mounted, dmg)
        try:
            installed = mounted if (mounted / "bin").is_dir() else mounted / root.name
            binary = installed / "bin/issuetrace-relay"
            run("codesign", "--verify", "--strict", binary)
            run(sys.executable, REPO / "relay/tests/http_smoke.py", binary, installed)
        finally:
            run("hdiutil", "detach", mounted)
        return dmg

    archive = work / (root.name + ".zip")
    submission = work / "notary-submission.zip"
    archive_zip(root, submission)
    notarize(submission, args.notary_profile)
    app = root / "IssueTrace.app"
    run("xcrun", "stapler", "staple", app)
    run("xcrun", "stapler", "validate", app)
    rebuild_desk_manifest(root, args)
    archive_zip(root, archive)
    extracted = work / "extracted"
    extracted.mkdir()
    run("cmake", "-E", "tar", "xf", archive, cwd=extracted)
    installed = extracted / root.name
    verify_desk(installed, args.version, args.os)
    run("xcrun", "stapler", "validate", installed / "IssueTrace.app")
    run("codesign", "--verify", "--strict", "--deep", installed / "IssueTrace.app")
    smoke = work / "desk-smoke"
    run("cmake", f"-DTEST_ROOT={smoke}", f"-DARCHIVE={archive}", f"-DPACKAGE_NAME={root.name}",
        f"-DVERSION={args.version}", "-P", REPO / "tests/portable_package_smoke.cmake")
    return archive


def finalize_windows(root, work, args):
    if not args.windows_signer or not args.windows_cert_sha256:
        raise ValueError("Provide the Authenticode signer adapter and expected certificate SHA-256")
    if not re.fullmatch("[0-9a-fA-F]{64}", args.windows_cert_sha256):
        raise ValueError("The Windows certificate SHA-256 must be 64 hexadecimal characters")
    names = ["IssueTrace.exe", "IssueTraceUpdater.exe", "issuetrace-cli.exe"] if args.product == "desk" else [
        "bin/issuetrace-relay.exe"]
    for name in names:
        source = root / name
        signed = work / ("signed-" + source.name)
        if args.windows_signer.suffix.lower() == ".ps1":
            run("pwsh", "-NoProfile", "-File", args.windows_signer, source, signed)
        else:
            run(args.windows_signer, source, signed)
        run("pwsh", "-NoProfile", "-File", REPO / "packaging/verify-authenticode.ps1",
            signed, args.windows_cert_sha256)
        signed.replace(source)
    archive = work / (root.name + ".zip")
    if args.product == "desk":
        rebuild_desk_manifest(root, args)
        archive_zip(root, archive)
        run("pwsh", "-NoProfile", "-File", REPO / "tests/portable_package_smoke_windows.ps1",
            "-TestRoot", work / "desk-smoke", "-Archive", archive,
            "-PackageName", root.name, "-Version", args.version)
    else:
        check_version(root / names[0], args.version)
        archive_zip(root, archive)
        extracted = work / "relay-smoke"
        extracted.mkdir()
        run("cmake", "-E", "tar", "xf", archive, cwd=extracted)
        installed = extracted / root.name
        run(sys.executable, REPO / "relay/tests/http_smoke.py", installed / names[0], installed)
    return archive


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("product", choices=["desk", "relay"])
    parser.add_argument("os", choices=["macos", "windows"])
    parser.add_argument("version")
    parser.add_argument("candidate", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--bundle-id")
    parser.add_argument("--identity")
    parser.add_argument("--notary-profile")
    parser.add_argument("--windows-signer", type=Path)
    parser.add_argument("--windows-cert-sha256")
    parser.add_argument("--check", action="store_true", help="Validate candidate contents only")
    args = parser.parse_args()
    if not re.fullmatch("[0-9]+\.[0-9]+\.[0-9]+", args.version):
        parser.error("Expected a version such as 2.1.3")
    if args.candidate.is_symlink():
        parser.error("Use the actual extracted candidate directory")
    candidate = args.candidate.resolve(strict=True)
    if not candidate.is_dir():
        parser.error("Expected an extracted candidate directory")
    output = args.output.resolve()
    if output.is_relative_to(candidate):
        parser.error("Use an output directory outside the candidate")
    inspect(args, candidate)
    if args.check:
        print(f"Candidate check passed: {candidate.name}")
        return
    wanted_host = "Darwin" if args.os == "macos" else "Windows"
    if platform.system() != wanted_host or platform.machine().lower() not in (
        {"arm64", "aarch64"} if args.os == "macos" else {"amd64", "x86_64"}
    ):
        parser.error("Run signing and packaged smoke tests natively on the target architecture")
    if args.windows_signer:
        args.windows_signer = args.windows_signer.resolve(strict=True)
    output.mkdir(parents=True, exist_ok=True)
    suffix = ".dmg" if args.product == "relay" and args.os == "macos" else ".zip"
    target = output / (candidate.name + suffix)
    checksum = target.with_name(target.name + ".sha256")
    if target.exists() or checksum.exists():
        parser.error("Choose an output directory without an existing signed artifact")
    with tempfile.TemporaryDirectory(prefix=".signing-", dir=output) as temporary:
        work = Path(temporary)
        staged = work / candidate.name
        shutil.copytree(candidate, staged, symlinks=True)
        finalize = finalize_mac if args.os == "macos" else finalize_windows
        artifact = finalize(staged, work, args)
        staged_checksum = work / checksum.name
        with staged_checksum.open("w", encoding="utf-8", newline="\n") as destination:
            destination.write(f"{digest(artifact)}  {artifact.name}\n")
        # Both files were staged on the output volume. Publish complete files
        # and fail on collisions, including artifacts from a concurrent run.
        os.link(artifact, target)
        try:
            os.link(staged_checksum, checksum)
        except OSError:
            target.unlink()
            raise


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
