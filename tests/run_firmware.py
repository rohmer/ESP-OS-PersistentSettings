#!/usr/bin/env python3
"""Verify an already-built fixture in fresh, private ESP32-S3 QEMU flash.

No downloads, serial ports, physical flash operations or TCP listeners. Only
the child processes launched here are stopped. Existing QEMU sessions and
images are never reused or inspected.
"""
from __future__ import annotations

import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import queue
import re
import subprocess
import tempfile
import threading
import time


TESTS = Path(__file__).resolve().parent
PACKAGE = TESTS.parent
APP = "persistent_settings_firmware_contract"


def sha(path: Path) -> str:
    value = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(block)
    return value.hexdigest()


def create_image(build: Path, output: Path) -> tuple[Path, Path]:
    data = json.loads((build / "flasher_args.json").read_text(encoding="utf-8"))
    if data.get("extra_esptool_args", {}).get("chip") != "esp32s3":
        raise ValueError("The configured firmware must target ESP32-S3")
    size = re.fullmatch(r"(2|4|8|16|32|64|128)MB", data.get("flash_settings", {}).get("flash_size", ""))
    if not size:
        raise ValueError("Unsupported flash size in the SDK build manifest")
    capacity = int(size[1]) * 1024 * 1024
    segments = []
    for address, relative in data["flash_files"].items():
        path = (build / relative).resolve(strict=True)
        if not path.is_relative_to(build) or not path.is_file() or path.is_symlink():
            raise ValueError("The SDK flash input escapes the selected build directory")
        offset = int(address, 0)
        if offset < 0 or offset + path.stat().st_size > capacity:
            raise ValueError("Flash input exceeds the declared image size")
        segments.append((offset, path))
    end = 0
    for offset, path in sorted(segments):
        if offset < end:
            raise ValueError("SDK flash input regions overlap")
        end = offset + path.stat().st_size
    flash = output / "flash.bin"
    with flash.open("xb") as stream:
        chunk = b"\xff" * 65536
        for _ in range(capacity // len(chunk)):
            stream.write(chunk)
        for offset, path in segments:
            stream.seek(offset)
            with path.open("rb") as source:
                for block in iter(lambda: source.read(65536), b""):
                    stream.write(block)
    # Match the ESP-OS helper's unencrypted S3 revision-0 eFuse seed.
    efuse = output / "efuse.bin"
    initial = bytearray(1024)
    initial[38] = 0x0c
    with efuse.open("xb") as stream:
        stream.write(initial)
    return flash, efuse


def drive_path(path: Path) -> str:
    return str(path).replace("\\", "/").replace(",", ",,")


def emulate(qemu: Path, data: Path, flash: Path, efuse: Path, output: Path,
            timeout: float, phase: str) -> dict:
    command = [str(qemu), "-L", str(data), "-M", "esp32s3", "-smp", "2", "-m", "32M",
               "-drive", f"file={drive_path(flash)},if=mtd,format=raw",
               "-drive", f"file={drive_path(efuse)},if=none,format=raw,id=efuse",
               "-global", "driver=nvram.esp32s3.efuse,property=drive,value=efuse",
               "-global", "driver=timer.esp32s3.timg,property=wdt_disable,value=true",
               "-nic", "none", "-display", "none", "-monitor", "none", "-serial", "stdio"]
    process = subprocess.Popen(command, cwd=output, stdin=subprocess.DEVNULL,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0)
    received = queue.Queue()
    lines = []
    def read() -> None:
        for line in iter(process.stdout.readline, b""):
            received.put(line)
        received.put(None)
    reader = threading.Thread(target=read, daemon=True)
    reader.start()
    passed = False
    deadline = time.monotonic() + timeout
    started = time.monotonic()
    try:
        while time.monotonic() < deadline:
            try:
                line = received.get(timeout=0.2)
            except queue.Empty:
                continue
            if line is None:
                break
            lines.append(line)
            if b"PERSISTENT_SETTINGS_FIRMWARE_PASS" in line:
                passed = True
                break
            if any(marker in line for marker in (b"PERSISTENT_SETTINGS_FIRMWARE_FAIL", b"Guru Meditation", b"assert failed", b"abort() was called")):
                break
    finally:
        # Hold and terminate this exact Popen handle, never enumerate/kill QEMU
        # by executable name, ports or another process's image path.
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)
        reader.join(timeout=2)
        while not received.empty():
            line = received.get_nowait()
            if line is not None:
                lines.append(line)
        process.stdout.close()
    text = b"".join(lines).decode("utf-8", errors="replace")
    log = output / f"qemu-{phase}.log"
    log.write_text(text, encoding="utf-8")
    reset = "PERSISTENT_SETTINGS_RESET_PHASE1" in text
    if not passed or (phase == "fresh" and not reset) or (phase == "power-cycle" and reset):
        raise RuntimeError(f"{phase} QEMU contract failed; see {log}\n{text[-10000:]}")
    return {"phase": phase, "status": "passed", "seconds": round(time.monotonic() - started, 3),
            "actualEspRestartObserved": reset, "ownedProcessStopped": process.poll() is not None,
            "log": log.name, "logSha256": sha(log)}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True, help="Completed tests/firmware SDK build")
    parser.add_argument("--qemu", type=Path, required=True, help="Existing Espressif qemu-system-xtensa executable")
    parser.add_argument("--qemu-data", type=Path, help="QEMU ROM directory (default: ../share/qemu beside bin)")
    parser.add_argument("--timeout", type=float, default=120)
    args = parser.parse_args()
    if not 1 <= args.timeout <= 600:
        parser.error("--timeout must be from 1 to 600 seconds per phase")
    build = args.build_dir.resolve(strict=True)
    qemu = args.qemu.resolve(strict=True)
    data = (args.qemu_data or qemu.parent.parent / "share/qemu").resolve(strict=True)
    if not qemu.is_file() or not data.is_dir():
        parser.error("Choose an existing QEMU executable and ROM directory; the runner downloads nothing")
    description = json.loads((build / "project_description.json").read_text(encoding="utf-8"))
    if description.get("project_name") != APP or description.get("target") != "esp32s3":
        parser.error("The selected build is not this ESP32-S3 contract fixture")
    app = build / (APP + ".bin")
    if not app.is_file():
        parser.error("Complete the SDK build before running its firmware")
    sources = [PACKAGE / "CMakeLists.txt", *sorted((PACKAGE / "include").rglob("*.h")),
               *sorted((PACKAGE / "src").glob("*.cpp")), TESTS / "firmware/CMakeLists.txt",
               TESTS / "firmware/main/CMakeLists.txt", TESTS / "firmware/main/Main.cpp",
               TESTS / "firmware/sdkconfig.defaults", TESTS / "firmware/partitions.csv"]
    # Reconfiguration can legitimately leave the application bytes unchanged
    # after a CMake/defaults edit. Compiled C++ inputs must never be newer.
    if any(source.suffix in {".cpp", ".h"} and source.stat().st_mtime_ns > app.stat().st_mtime_ns for source in sources):
        parser.error("The firmware predates a production/fixture change; rebuild it first")
    config = (build / "sdkconfig").read_text(encoding="utf-8")
    if "CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG=y" in config or "CONFIG_USJ_ENABLE_USB_SERIAL_JTAG=y" in config:
        parser.error("Reconfigure the QEMU fixture for UART0 with no USB Serial/JTAG console or connection monitor")
    if "CONFIG_COMPILER_CXX_EXCEPTIONS=y" not in config or not re.search(r"^CONFIG_COMPILER_CXX_EXCEPTIONS_EMG_POOL_SIZE=[1-9][0-9]*$", config, re.M):
        parser.error("The fixture requires the SDK exception runtime and a nonzero emergency pool")
    # A new exclusively owned directory and image on EVERY run. No replacement,
    # deletion or reuse of user images, ports, devices or emulator sessions.
    output = Path(tempfile.mkdtemp(prefix="persistent-qemu-", dir=build))
    flash, efuse = create_image(build, output)
    proof = {"status": "running", "observedAt": datetime.now(timezone.utc).isoformat(),
             "target": "esp32s3", "sdkVersion": description.get("idf_ver"), "qemu": str(qemu),
             "sdkconfigSha256": sha(build / "sdkconfig"),
             "schedulerCores": 1 if "CONFIG_FREERTOS_UNICORE=y" in config else 2,
             "qemuCpuCount": 2,
             "qemuSha256": sha(qemu), "firmwareSha256": sha(app), "freshFlashSha256": sha(flash),
             "sources": {path.relative_to(PACKAGE).as_posix(): sha(path) for path in sources},
             "physicalHardwareAccessed": False, "networkEnabled": False, "portsOpened": False,
             "output": str(output)}
    try:
        proof["phases"] = [emulate(qemu, data, flash, efuse, output, args.timeout, "fresh"),
                           emulate(qemu, data, flash, efuse, output, args.timeout, "power-cycle")]
        proof.update(status="passed", actualRebootPersistenceVerified=True,
                     powerCyclePersistenceVerified=True, finalFlashSha256=sha(flash))
    except BaseException as error:
        proof.update(status="failed", error=str(error))
        raise
    finally:
        (output / "validation.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
    print("PERSISTENT_SETTINGS_QEMU_VERIFIED " + str(output / "validation.json"))


if __name__ == "__main__":
    main()
