"""Pack matching, installed LaplaceNative CMake prefixes into an offline NuGet feed."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
from zipfile import ZipFile
import xml.etree.ElementTree as ET


PROJECT = Path(__file__).resolve().parents[2] / "bindings/csharp/Laplace.Native.Interop.csproj"
MANAGED = "lib/net10.0/Laplace.Native.Interop.dll"
RUNTIMES = {"runtimes/win-x64/native/laplace.dll": "bin/laplace.dll",
            "runtimes/linux-x64/native/liblaplace.so": "lib/liblaplace.so"}


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def version_key(prefix):
    # Operations' CMake package keys include a host-specific configuration
    # digest. The source revision and any local source delta must agree.
    key = re.fullmatch(r"([0-9a-f]{40}(?:-dirty-[0-9a-f]+)?)-[0-9a-f]+", prefix.name)
    if not key:
        raise ValueError(f"Expected a revision-addressed native prefix: {prefix}")
    return key[1]


def pair(windows, linux):
    key = version_key(windows)
    if key != version_key(linux):
        raise ValueError("Native runtime revisions differ")
    for name in ("LaplaceNative.g.cs", "Abi.g.cs"):
        win = windows / "csharp" / name
        if not win.stat().st_size or digest(win) != digest(linux / "csharp" / name):
            raise ValueError(f"Native generated bindings differ: {name}")
    binaries = {name: root / leaf for (name, leaf), root in zip(RUNTIMES.items(), (windows, linux), strict=True)}
    with (windows / "bin/laplace.dll").open("rb") as stream:
        dos = stream.read(64)
        if len(dos) != 64 or dos[:2] != b"MZ":
            raise ValueError("Expected a Windows DLL")
        stream.seek(struct.unpack_from("<I", dos, 60)[0])
        header = stream.read(24)
        if len(header) != 24 or header[:6] != b"PE\0\0\x64\x86" or not (header[23] & 0x20):
            raise ValueError("Expected a win-x64 DLL")
    with (linux / "lib/liblaplace.so").open("rb") as stream:
        elf = stream.read(20)
        if elf[:6] != b"\x7fELF\x02\x01" or elf[16:20] != b"\x03\x00\x3e\x00":
            raise ValueError("Expected a linux-x64 shared library")
    return key, binaries


def verify(package, version, binaries):
    with ZipFile(package) as archive:
        names = archive.namelist()
        if len(names) != len(set(names)) or archive.testzip() is not None:
            raise ValueError("Invalid NuGet archive")
        meta = ET.fromstring(archive.read("Laplace.Native.Interop.nuspec"))
        if (meta.findtext(".//{*}id") != "Laplace.Native.Interop"
                or meta.findtext(".//{*}version") != version):
            raise ValueError("Unexpected NuGet identity")
        if not archive.read(MANAGED).startswith(b"MZ"):
            raise ValueError("Invalid managed interop assembly")
        if {n for n in names if n.startswith("runtimes/")} != set(binaries):
            raise ValueError("Unexpected native package contents")
        for name, source in binaries.items():
            with archive.open(name) as stream:
                if digest(source) != hashlib.file_digest(stream, "sha256").hexdigest():
                    raise ValueError(f"Packaged runtime differs: {name}")


def stage(windows, linux, feed):
    key, binaries = pair(windows, linux)
    # The same native revision can be repackaged with a changed managed contract.
    inputs = [PROJECT, windows / "csharp/LaplaceNative.g.cs", windows / "csharp/Abi.g.cs", *binaries.values()]
    fingerprint = hashlib.sha256("".join(map(digest, inputs)).encode()).hexdigest()
    base = re.search(r"project\(LaplaceNative VERSION ([0-9.]+) ", (PROJECT.parents[2] / "CMakeLists.txt").read_text())
    if not base:
        raise ValueError("Missing Native version")
    version = f"{base[1]}-native.g{key[:12]}.p{fingerprint[:16]}"
    feed.mkdir(parents=True, exist_ok=True)
    target = feed / f"Laplace.Native.Interop.{version}.nupkg"
    if target.exists():
        verify(target, version, binaries)
        return target
    with tempfile.TemporaryDirectory(dir=feed.parent) as tmp:
        out = Path(tmp)
        subprocess.run(["dotnet", "pack", str(PROJECT), "-c", "Release",
                        "--artifacts-path", str(out / "artifacts"), "-o", str(out),
                        f"-p:RestoreSources={feed}", "-p:NuGetAudit=false",
                        f"-p:LaplaceNativeGenerated={windows / 'csharp'}",
                        f"-p:LaplaceNativeVersion={version}",
                        f"-p:LaplaceNativeWinX64={windows / 'bin/laplace.dll'}",
                        f"-p:LaplaceNativeLinuxX64={linux / 'lib/liblaplace.so'}"], check=True)
        candidate = out / target.name
        verify(candidate, version, binaries)
        # Never publish a partial zip or overwrite a concurrent publisher.
        try:
            os.link(candidate, target)
        except FileExistsError:
            verify(target, version, binaries)
    return target


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("windows", "linux", "feed"):
        parser.add_argument("--" + option, type=lambda s: Path(s).resolve(), required=True)
    args = parser.parse_args()
    print(stage(args.windows, args.linux, args.feed))
