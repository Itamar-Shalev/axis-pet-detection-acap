#!/usr/bin/env python3
"""Stage only public runtime inputs and build a developer EAP with the official SDK."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile
import time
from urllib.request import urlopen

ROOT = Path(__file__).resolve().parents[1]
CACHE = ROOT / "vendor"
DIST = ROOT / "dist"
SDK = ("axisecp/acap-native-sdk:13.0.0-aarch64-ubuntu26.04"
       "@sha256:0fed80b13051984edf298db7ca3e88380d882dae7ad40eb33786d1ed4994447d")
CORAL = "https://raw.githubusercontent.com/google-coral/test_data/104342d2d3480b3e66203073dac24f4e2dbb4c41/"
JSON = "https://raw.githubusercontent.com/nlohmann/json/v3.12.0/"
ASSETS = {
    "pets.tflite": (CORAL + "ssd_mobilenet_v2_coco_quant_postprocess.tflite",
                    "42fb3d70ffb7bb37dd518f730f7be784b831c2078f30c497d0019cc2e987fa26"),
    "model-LICENSE": (CORAL + "LICENSE", "f9946796a8a5bd5981565142fa42e3b0cc36aef6f80e86beaf5905b3c0fef1b5"),
    "json.hpp": (JSON + "single_include/nlohmann/json.hpp",
                 "aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63"),
    "json-LICENSE": (JSON + "LICENSE.MIT", "46a65cffd1ea955132d95a8dd921640714a8d6b537d2e4e482d31145ae95b603"),
}
WEB = ["html/index.html", "html/app.css", "html/app.js"]


def digest(data):
    return hashlib.sha256(data).hexdigest()


def dependencies():
    CACHE.mkdir(exist_ok=True)
    for name, (url, sha) in ASSETS.items():
        dest = CACHE / name
        if dest.exists() and digest(dest.read_bytes()) == sha:
            continue
        for attempt in range(3):
            try:
                with urlopen(url, timeout=90) as source:
                    data = source.read(10_000_000)
                if digest(data) != sha:
                    raise ValueError(f"SHA-256 mismatch for {name}")
                dest.write_bytes(data)
                break
            except OSError:
                if attempt == 2:
                    raise
                time.sleep(2**attempt)


def stage(folder, vendor, vendor_id):
    src = ROOT / "app"
    (folder / "model").mkdir()
    (folder / "html").mkdir()
    for name in ["Makefile", "main.cpp", *WEB] + [
        f"{unit}.{ext}" for unit in ("camera", "runtime", "detector", "events", "http")
        for ext in ("cpp", "hpp")
    ]:
        shutil.copyfile(src / name, folder / name)
    shutil.copyfile(CACHE / "pets.tflite", folder / "model/pets.tflite")
    shutil.copyfile(CACHE / "json.hpp", folder / "json.hpp")
    license_text = (ROOT / "LICENSE").read_bytes()
    for title, name in (("Google Coral SSD MobileNet V2 COCO", "model-LICENSE"),
                        ("JSON for Modern C++", "json-LICENSE")):
        license_text += f"\n{title}\n\n".encode() + (CACHE / name).read_bytes()
    (folder / "LICENSE").write_bytes(license_text)
    manifest = json.loads((src / "manifest.json").read_bytes())
    manifest["acapPackageConf"]["setup"].update(vendor=vendor, vendorId=vendor_id)
    (folder / "manifest.json").write_bytes(json.dumps(manifest, indent=2).encode())
    return manifest


def validate(package, manifest):
    expected = {"pet_detection", "LICENSE", "manifest.json", "model/pets.tflite", *WEB}
    with tarfile.open(package, "r:gz") as tar:
        files = [m for m in tar if not m.isdir()]
        if len(files) != len(expected) or {m.name for m in files} != expected or not all(m.isfile() for m in files):
            raise ValueError("Unexpected file list in EAP")
        binary = tar.extractfile("pet_detection").read()
        if binary[:6] != b"\x7fELF\x02\x01" or binary[18:20] != b"\xb7\x00" or not tar.getmember("pet_detection").mode & 0o111:
            raise ValueError("Expected an executable little-endian AArch64 ELF")
        if digest(tar.extractfile("model/pets.tflite").read()) != ASSETS["pets.tflite"][1]:
            raise ValueError("Packaged model checksum changed")
        contents = json.load(tar.extractfile("manifest.json"))
        if contents["acapPackageConf"]["setup"].pop("architecture") != "aarch64" or contents != manifest:
            raise ValueError("Unexpected packaged manifest")
        for path in WEB:
            if tar.extractfile(path).read() != (ROOT / "app" / path).read_bytes():
                raise ValueError(f"Packaged UI file mismatch: {path}")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--vendor", default=os.environ.get("ACAP_VENDOR", "Itamar Shalev"))
    p.add_argument("--vendor-id", default=os.environ.get("ACAP_VENDOR_ID"))
    p.add_argument("--sdk-env", action="store_true", help="Use an already sourced ACAP SDK environment")
    p.add_argument("--fetch-only", action="store_true", help="Verify and cache dependencies only")
    args = p.parse_args()
    if not args.fetch_only:
        if not re.fullmatch(r"[a-fA-F0-9]{10}", args.vendor_id or ""):
            p.error("Pass a 10-character hexadecimal --vendor-id")
        if not args.vendor.strip() or any(ord(c) < 32 for c in args.vendor):
            p.error("Invalid vendor name")
    dependencies()
    if args.fetch_only:
        return
    # Use the preview release date unless the builder supplies a source timestamp.
    os.environ.setdefault("SOURCE_DATE_EPOCH", "1797465600")
    DIST.mkdir(exist_ok=True)
    # Stage on the project drive to support Docker Desktop bind mounts on Windows.
    with tempfile.TemporaryDirectory(dir=DIST, prefix="build-") as temp:
        folder = Path(temp)
        manifest = stage(folder, args.vendor, args.vendor_id)
        build = ["acap-build", ".", "-a", "model/pets.tflite"]
        if args.sdk_env:
            subprocess.run(build, cwd=folder, check=True)
        else:
            user = ["--user", f"{os.getuid()}:{os.getgid()}"] if os.name == "posix" else []
            subprocess.run(["docker", "run", "--rm", *user, "-e", "HOME=/tmp",
                            "-e", "SOURCE_DATE_EPOCH", "--platform", "linux/amd64", "--network=none",
                            "--mount", f"type=bind,source={folder},target=/opt/app", "-w", "/opt/app",
                            "--entrypoint", "/bin/bash", SDK, "-ec",
                            '. /opt/axis/acapsdk/environment-setup* && exec "$@"', "build", *build],
                           check=True)
        package, = folder.glob("*.eap")
        validate(package, manifest)
        result = DIST / package.name
        shutil.copyfile(package, result)
        checksum = f"{digest(result.read_bytes())}  {result.name}\n"
        (DIST / "SHA256SUMS").write_bytes(checksum.encode())
        print(checksum, end="")


if __name__ == "__main__":
    main()
