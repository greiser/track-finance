#!/usr/bin/env python3
"""Build the release folder and zip: out/dist/TrackFinance-<version>/ and out/TrackFinance-<version>.zip.

Usage:
  python tools/package.py [--build-dir build] [--redist <dir with vcruntime140.dll>]

Run tools/build.bat and tools/test.bat first. The version comes from CMakeLists.txt. The folder holds:
  track-finance.exe and its DLLs (from the build directory)
  the Visual C++ runtime DLLs (msvcp140, vcruntime140, vcruntime140_1), found in Visual Studio's redist folder
  README.txt          tools/release/README.txt
  LICENSE.txt         LICENSE (MIT)
  THIRD-PARTY-NOTICES.txt  the licenses of the bundled libraries
  User Guide/         docs/user-guide
  samples/            the import and reconcile practice files from data/, plus sample-book.tfdb built with --fixture
"""
import argparse
import glob
import os
import re
import shutil
import subprocess
import sys
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VS_REDIST = r"C:\dev\tools\VisualStudio\community\VC\Redist\MSVC"
RUNTIME = ["msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll"]
# samples/<name> <- data/<source>
SAMPLES = {
    "sample.qif": "sample.qif",
    "checking_sep.ofx": "checking_sep.ofx",
    "checking_sep.csv": "chase_checking_sep.csv",
    "visa_sep.ofx": "visa_sep.ofx",
    "brokerage_sep.ofx": "brokerage_sep.ofx",
    "brokerage_sep.qif": "brokerage_sep.qif",
    "brokerage_sep.csv": "brokerage_sep.csv",
}


def version():
    text = open(os.path.join(ROOT, "CMakeLists.txt"), encoding="utf-8").read()
    return re.search(r"project\(track_finance VERSION (\d+\.\d+\.\d+)", text).group(1)


def find_redist(given):
    if given:
        return given
    hits = sorted(glob.glob(os.path.join(VS_REDIST, "*", "x64", "Microsoft.VC*.CRT")))
    if not hits:
        sys.exit("Visual C++ runtime not found; pass --redist <folder holding vcruntime140.dll>")
    return hits[-1]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir", default=os.path.join(ROOT, os.environ.get("TF_BUILD_DIR", "build")))
    ap.add_argument("--redist")
    args = ap.parse_args()

    ver = version()
    name = f"TrackFinance-{ver}"
    dist = os.path.join(ROOT, "out", "dist", name)
    zpath = os.path.join(ROOT, "out", name + ".zip")
    exe = os.path.join(args.build_dir, "track-finance.exe")
    if not os.path.isfile(exe):
        sys.exit(f"{exe} not found; run tools\\build.bat first")

    if os.path.isdir(dist):
        shutil.rmtree(dist)
    os.makedirs(os.path.join(dist, "samples"))

    shutil.copy2(exe, dist)
    for dll in glob.glob(os.path.join(args.build_dir, "*.dll")):
        shutil.copy2(dll, dist)
    redist = find_redist(args.redist)
    for dll in RUNTIME:
        shutil.copy2(os.path.join(redist, dll), dist)

    shutil.copy2(os.path.join(ROOT, "tools", "release", "README.txt"), dist)
    shutil.copy2(os.path.join(ROOT, "LICENSE"), os.path.join(dist, "LICENSE.txt"))
    shutil.copy2(os.path.join(ROOT, "THIRD-PARTY-NOTICES.txt"), dist)
    shutil.copytree(os.path.join(ROOT, "docs", "user-guide"), os.path.join(dist, "User Guide"))

    data = os.path.join(ROOT, "data")
    for dst, src in SAMPLES.items():
        shutil.copy2(os.path.join(data, src), os.path.join(dist, "samples", dst))
    # The statement summary only: the reconcile notes below it are for testers, not on a real statement.
    stmt = open(os.path.join(data, "statement_sep.txt"), encoding="utf-8").read().replace("\r\n", "\n")
    summary = stmt.split("\n\n")[0].rstrip("\n") + "\n"
    with open(os.path.join(dist, "samples", "statement_sep.txt"), "w", encoding="utf-8", newline="\r\n") as f:
        f.write(summary)

    book = os.path.join(dist, "samples", "sample-book.tfdb")
    subprocess.run([exe, "--fixture", book, "--data-dir", data], check=True)
    for side in (book + "-wal", book + "-shm"):
        if os.path.exists(side):
            sys.exit(f"{side} left behind: the sample book was not checkpointed")

    if os.path.exists(zpath):
        os.remove(zpath)
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for folder, _, files in os.walk(dist):
            for f in sorted(files):
                full = os.path.join(folder, f)
                z.write(full, os.path.relpath(full, os.path.dirname(dist)))
    count = sum(len(files) for _, _, files in os.walk(dist))
    print(f"{zpath}: {count} files, {os.path.getsize(zpath) / 1e6:.1f} MB")


if __name__ == "__main__":
    main()
