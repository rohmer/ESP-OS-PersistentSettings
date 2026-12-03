#!/usr/bin/env python3
"""Build and run production persistent-settings contracts with local dependencies.

Run from a C++20 compiler developer shell. No packages are downloaded, no device
is accessed, and all generated files stay in the selected build directory.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import subprocess


PACKAGE = Path(__file__).resolve().parents[1]


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path)
    parser.add_argument("--grasp-root", type=Path, default=PACKAGE.parent / "grasp")
    parser.add_argument("--fat-root", type=Path, default=PACKAGE.parent / "fat_filesystem")
    parser.add_argument("--cmake", default="cmake")
    parser.add_argument("--ctest", default="ctest")
    parser.add_argument("--jobs", type=int, default=2)
    parser.add_argument("--sanitizers", action="store_true")
    args = parser.parse_args()
    if not 1 <= args.jobs <= 64:
        parser.error("--jobs must be from 1 to 64")
    grasp = args.grasp_root.resolve()
    fat = args.fat_root.resolve()
    if not (grasp / "include/grasp/json/Json.h").is_file():
        parser.error("--grasp-root must contain the real Grasp JSON implementation")
    if not (fat / "include/fat_filesystem/Volume.h").is_file():
        parser.error("--fat-root must contain the native FAT Volume public API")
    tests = (PACKAGE / "tests/native").resolve()
    build = (args.build_dir or PACKAGE / "build/native-tests").resolve()
    if build == PACKAGE or PACKAGE.is_relative_to(build) or build.is_relative_to(tests):
        parser.error("Choose a build directory separate from the library sources/tests")
    cache = build / "CMakeCache.txt"
    if cache.is_file():
        for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
            if line.startswith("CMAKE_HOME_DIRECTORY:INTERNAL=") and Path(line.split("=", 1)[1]).resolve() != tests:
                parser.error("The selected build directory belongs to another CMake project")
    build.mkdir(parents=True, exist_ok=True)
    configure = [args.cmake, "-S", str(tests), "-B", str(build)]
    if not cache.exists() and shutil.which("ninja"):
        configure += ["-G", "Ninja"]
    configure += ["-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_TRY_COMPILE_CONFIGURATION=Release",
                  "-DPERSISTENT_SETTINGS_GRASP_ROOT=" + str(grasp),
                  "-DPERSISTENT_SETTINGS_FAT_ROOT=" + str(fat),
                  "-DPERSISTENT_SETTINGS_SANITIZERS=" + ("ON" if args.sanitizers else "OFF")]
    # Keep caller-provided compiler/toolchain settings intact. Only subprocesses
    # inherit this copy; no persistent environment or machine settings change.
    environment = dict(os.environ)
    subprocess.run(configure, env=environment, check=True)
    subprocess.run([args.cmake, "--build", str(build), "--config", "Release", "--parallel", str(args.jobs)],
                   env=environment, check=True)
    subprocess.run([args.ctest, "--test-dir", str(build), "-C", "Release", "--output-on-failure",
                    "--output-junit", str(build / "results.xml")], env=environment, check=True)


if __name__ == "__main__":
    main()
