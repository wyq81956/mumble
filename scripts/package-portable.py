#!/usr/bin/env python3
"""Package an existing static Windows x64 client build. Requires Python 3.9+."""

import argparse
import configparser
import hashlib
import json
import os
import re
import shutil
import subprocess
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import List, Optional
from zipfile import ZIP_DEFLATED, ZipFile


ROOT = Path(__file__).resolve().parents[1]
NAME = "Mumble_Hoshi_Portable_x64"
MAX_ARCHIVE_SIZE = 268435456
MAX_MANIFEST_SIZE = 65536
VERSION_RE = re.compile(r"\d{1,9}\.\d{1,9}\.\d{1,9}")
RUNTIME = (
    "speexdsp.dll", "rnnoise.dll", "msvcp140.dll",
    "msvcp140_1.dll", "vcruntime140.dll", "vcruntime140_1.dll",
)
OVERLAY = (
    "mumble_ol.dll", "mumble_ol_x64.dll",
    "mumble_ol_helper.exe", "mumble_ol_helper_x64.exe",
)
# Never copy user-installed plugins or settings from a working installation.
PLUGINS = """
amongus aoc arma2 bf1 bf1942 bf2 bf2142 bf3 bf4_x86 bf4 bfbc2 bfheroes blacklight
borderlands borderlands2 breach cod2 cod4 cod5 codmw2 codmw2so cs dys etqw ffxiv_x64
ffxiv gmod grounded gtaiv gtasa gtav gw insurgency jc2 link lol lotro ql remnant2
rl se sr teardown ut2004 ut3 ut99 wolfet wow_x64 wow
""".split()


def client_version() -> str:
    header = ROOT / "src" / "mumble" / "HoshiClientVersion.h"
    try:
        text = header.read_text(encoding="utf-8")
    except OSError as exc:
        raise ValueError(f"Cannot read client version header {header}: {exc}") from exc
    func = re.search(r"\bhoshiClientVersion\s*\(\s*\)\s*\{(.*?)\}", text, re.S)
    literal = re.search(r'\bQStringLiteral\s*\(\s*"([^"\\]*)"\s*\)', func.group(1)) if func else None
    if not literal:
        raise ValueError(f"Cannot parse hoshiClientVersion() QStringLiteral in {header}")
    version = literal.group(1)
    if not VERSION_RE.fullmatch(version):
        raise ValueError(f"Expected three numeric version segments in hoshiClientVersion(), got {version!r}")
    return version


def has_utf16le_version(client: bytes, version: str) -> bool:
    needle = re.escape(version.encode("utf-16le"))
    pattern = re.compile(rb"(?<![0-9]\x00)(?<!\.\x00)" + needle + rb"(?![0-9]\x00)(?!\.\x00)")
    return pattern.search(client) is not None


def find_openssl(override: Optional[Path] = None) -> Path:
    if override is not None:
        candidate = override.expanduser()
        if candidate.is_file():
            return candidate.resolve()
        on_path = shutil.which(str(override))
        if on_path:
            return Path(on_path).resolve()
        raise FileNotFoundError(f"OpenSSL executable not found: {override}")

    candidates = []
    git = shutil.which("git")
    if git:
        git_path = Path(git).resolve()
        for parent in (git_path.parent, *git_path.parents):
            candidates.append(parent / "mingw64" / "bin" / "openssl.exe")
    for env_name in ("ProgramFiles", "ProgramFiles(x86)"):
        base = os.environ.get(env_name)
        if base:
            candidates.append(Path(base) / "Git" / "mingw64" / "bin" / "openssl.exe")
    local_app_data = os.environ.get("LOCALAPPDATA")
    if local_app_data:
        candidates.append(Path(local_app_data) / "Programs" / "Git" / "mingw64" / "bin" / "openssl.exe")
    for candidate in candidates:
        if candidate.is_file():
            return candidate.resolve()
    for name in ("openssl.exe", "openssl"):
        on_path = shutil.which(name)
        if on_path:
            return Path(on_path).resolve()
    raise FileNotFoundError("Cannot find Git's mingw64/bin/openssl.exe; pass --openssl PATH")


def run_openssl(args: List[str]) -> bytes:
    result = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
    if result.returncode != 0:
        detail = result.stderr.decode("utf-8", errors="replace").strip()
        raise RuntimeError(f"OpenSSL command failed (exit {result.returncode}): {detail}")
    return result.stdout


def sign_and_verify_manifest(json_path: Path, sig_path: Path, signing_key: Path, openssl: Path) -> None:
    public_key = ROOT / "src" / "mumble" / "HoshiUpdatePublic.pem"
    if not public_key.is_file():
        raise FileNotFoundError(f"Missing update public key: {public_key}")
    if not signing_key.is_file():
        raise FileNotFoundError(f"Signing key not found: {signing_key}")

    openssl_str = str(openssl)
    signature = run_openssl([
        openssl_str, "pkeyutl", "-sign", "-rawin",
        "-inkey", str(signing_key), "-in", str(json_path),
    ])
    if len(signature) != 64:
        raise ValueError(f"Expected a 64-byte Ed25519 signature, got {len(signature)} bytes")
    sig_path.write_bytes(signature)
    run_openssl([
        openssl_str, "pkeyutl", "-verify", "-rawin", "-pubin",
        "-inkey", str(public_key), "-in", str(json_path), "-sigfile", str(sig_path),
    ])


def sha256_hex(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def package(
    build: Path,
    output: Path,
    release: bool = False,
    signing_key: Optional[Path] = None,
    openssl: Optional[Path] = None,
    changelog: Optional[List[str]] = None,
    force_update: bool = False,
) -> None:
    version = client_version()
    openssl_exe = None
    key = (signing_key or Path.home() / ".hoshi-release" / "update-ed25519.pem").expanduser().resolve()
    if release:
        openssl_exe = find_openssl(openssl)
        if not key.is_file():
            raise FileNotFoundError(f"Signing key not found: {key}")
        if not (ROOT / "src" / "mumble" / "HoshiUpdatePublic.pem").is_file():
            raise FileNotFoundError("Missing src/mumble/HoshiUpdatePublic.pem")

    resources = ROOT / "installer" / "portable"
    config = configparser.ConfigParser(interpolation=None)
    config.read(resources / "portable.ini", encoding="utf-8-sig")
    server = config["Server"]
    if not (server["Name"].strip() and server["Address"].strip() and 1 <= server.getint("Port") <= 65535):
        raise ValueError("Invalid Server section in portable.ini")

    files = {
        "Mumble_Hoshi.exe": build / "mumble.exe",
        "HoshiUpdater.exe": build / "HoshiUpdater.exe",
        "portable.ini": resources / "portable.ini",
        "README.txt": resources / "README.txt",
        "LICENSE": ROOT / "LICENSE",
    }
    for name in RUNTIME:
        files[name] = build / name
    for name in OVERLAY:
        files["Overlay/" + name] = build / name
    for plugin in PLUGINS:
        dll = build / "plugins" / (plugin + ".dll")
        if dll.is_file():
            files["Plugins/" + dll.name] = dll
    for name in ("Mumble.rtf", "gpl.txt", "lgpl.txt", "portaudio.txt", "qt.txt", "speex.txt"):
        files["Licenses/" + name] = ROOT / "installer" / name

    sounds = {
        name: build / "SoundPacks" / "Discord" / name
        for name in ("user_join.wav", "user_leave.wav")
    }
    present = [name for name, source in sounds.items() if source.exists()]
    if len(present) == 1:
        raise FileNotFoundError(
            f"Only one Discord notification sound exists; expected both or neither: {sounds[present[0]]}"
        )
    if len(present) == 2:
        for name in present:
            files[f"SoundPacks/Discord/{name}"] = sounds[name]
    else:
        print("Note: Discord notification sounds not found; packaging without them.")

    for source in files.values():
        if not source.is_file() or source.stat().st_size == 0:
            raise FileNotFoundError(f"Missing or empty file: {source}")
    update_config = ROOT / "update.ini"
    if not release and update_config.is_file():
        files["update.ini"] = update_config
    client = files["Mumble_Hoshi.exe"].read_bytes()
    if "portable.ini".encode("utf-16le") not in client:
        raise ValueError("Rebuild the client with portable support before packaging")
    pe = int.from_bytes(client[60:64], "little")
    if client[pe:pe + 6] != b"PE\0\0\x64\x86":
        raise ValueError("Expected a Windows x64 client")
    if not has_utf16le_version(client, version):
        raise ValueError(f"{files['Mumble_Hoshi.exe']} does not contain version {version} (UTF-16LE); rebuild first")

    output.mkdir(parents=True, exist_ok=True)
    releases_dir = output / "releases"
    if release:
        releases_dir.mkdir(parents=True, exist_ok=True)
    target = (releases_dir if release else output) / f"{NAME}_v{version}.zip"
    with TemporaryDirectory(dir=output) as temp:
        archive = Path(temp) / target.name
        with ZipFile(archive, "w", ZIP_DEFLATED, compresslevel=6) as package_zip:
            for name, source in files.items():
                package_zip.write(source, NAME + "/" + name)
            for folder in ("Data", "Themes", "SoundPacks"):
                package_zip.writestr(f"{NAME}/{folder}/", b"")
        with ZipFile(archive) as check:
            bad = check.testzip()
            if bad:
                raise ValueError(f"Corrupt ZIP entry: {bad}")

        if not release:
            archive.replace(target)
        else:
            size = archive.stat().st_size
            if not 1 <= size <= MAX_ARCHIVE_SIZE:
                raise ValueError(f"Archive size {size} outside 1..{MAX_ARCHIVE_SIZE}")
            manifest = {
                "version": version,
                "file": f"releases/{target.name}",
                "size": size,
                "sha256": sha256_hex(archive),
                "changelog": list(changelog or []),
                "forceUpdate": bool(force_update),
            }
            json_bytes = json.dumps(manifest, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
            if len(json_bytes) > MAX_MANIFEST_SIZE:
                raise ValueError(f"version.json is {len(json_bytes)} bytes (limit {MAX_MANIFEST_SIZE})")
            json_temp = Path(temp) / "version.json"
            sig_temp = Path(temp) / "version.json.sig"
            json_temp.write_bytes(json_bytes)
            sign_and_verify_manifest(json_temp, sig_temp, key, openssl_exe)

            archive.replace(target)
            sig_temp.replace(output / "version.json.sig")
            json_temp.replace(output / "version.json")
    print(f"{target} ({target.stat().st_size / 1048576:.1f} MiB)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT.parent / "out")
    parser.add_argument("--output-dir", type=Path, default=ROOT.parent / "dist")
    parser.add_argument("--release", action="store_true", help="Publish signed release ZIP, version.json and version.json.sig")
    parser.add_argument("--signing-key", type=Path, default=Path.home() / ".hoshi-release" / "update-ed25519.pem")
    parser.add_argument("--openssl", type=Path, help="Path to openssl.exe (auto-detected from Git for Windows by default)")
    parser.add_argument("--changelog", action="append", default=[], help="Changelog entry; repeatable")
    parser.add_argument("--force-update", action="store_true", help="Set forceUpdate (disallow skipping the version)")
    args = parser.parse_args()
    package(
        args.build_dir.resolve(),
        args.output_dir.resolve(),
        release=args.release,
        signing_key=args.signing_key,
        openssl=args.openssl,
        changelog=args.changelog,
        force_update=args.force_update,
    )
