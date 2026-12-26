#!/usr/bin/env python3
"""Package an existing static Windows x64 client build. Requires Python 3.9+."""

import argparse
import configparser
import re
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZIP_DEFLATED, ZipFile


ROOT = Path(__file__).resolve().parents[1]
NAME = "Mumble_Hoshi_Portable_x64"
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
    if not re.fullmatch(r"[0-9A-Za-z][0-9A-Za-z._-]{0,63}", version) or ".." in version:
        raise ValueError(f"Unsafe hoshiClientVersion() value {version!r} in {header}")
    return version


def package(build: Path, output: Path) -> None:
    version = client_version()
    resources = ROOT / "installer" / "portable"
    config = configparser.ConfigParser(interpolation=None)
    config.read(resources / "portable.ini", encoding="utf-8-sig")
    server = config["Server"]
    if not (server["Name"].strip() and server["Address"].strip() and 1 <= server.getint("Port") <= 65535):
        raise ValueError("Invalid Server section in portable.ini")

    files = {
        "Mumble_Hoshi.exe": build / "mumble.exe",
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
    client = files["Mumble_Hoshi.exe"].read_bytes()
    if "portable.ini".encode("utf-16le") not in client:
        raise ValueError("Rebuild the client with portable support before packaging")
    pe = int.from_bytes(client[60:64], "little")
    if client[pe:pe + 6] != b"PE\0\0\x64\x86":
        raise ValueError("Expected a Windows x64 client")

    output.mkdir(parents=True, exist_ok=True)
    target = output / f"{NAME}_v{version}.zip"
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
        archive.replace(target)
    print(f"{target} ({target.stat().st_size / 1048576:.1f} MiB)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT.parent / "out")
    parser.add_argument("--output-dir", type=Path, default=ROOT.parent / "dist")
    args = parser.parse_args()
    package(args.build_dir.resolve(), args.output_dir.resolve())
