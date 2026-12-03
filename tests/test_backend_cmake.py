"""Exercise actual component CMake in isolated IDF early/full-pass harnesses."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

COMPONENT = Path(__file__).resolve().parents[1] / "CMakeLists.txt"
CMAKE = os.environ.get("CMAKE_COMMAND") or shutil.which("cmake")


class BackendCMakeTests(unittest.TestCase):
    def run_pass(self, exported, cached, early):
        if not CMAKE:
            self.skipTest("CMake is required for component dependency tests")
        with tempfile.TemporaryDirectory(prefix="persistent-settings-cmake-") as temporary:
            root = Path(temporary)
            properties = root / "build-properties.cmake"
            properties.write_text(
                "" if exported is None else f'set(PERSISTENT_SETTINGS_BACKEND "{exported}")\n',
                encoding="utf-8")
            report = root / "registered.txt"
            script = root / "pass.cmake"
            script.write_text(f'''
# ESP-IDF exports registered build properties to a file, then launches a separate
# cmake -P process for dependency discovery. Arbitrary parent cache entries are
# deliberately absent from this script. Mirror only that SDK boundary here.
include([==[{properties.as_posix()}]==])
set(test_exported_mode "${{PERSISTENT_SETTINGS_BACKEND}}")
set(CMAKE_BUILD_EARLY_EXPANSION {"TRUE" if early else "FALSE"})
set(CONFIG_COMPILER_CXX_EXCEPTIONS TRUE)
set(test_report [==[{report.as_posix()}]==])
function(idf_build_get_property output property)
    if(NOT property STREQUAL "PERSISTENT_SETTINGS_BACKEND")
        message(FATAL_ERROR "Unexpected SDK property: ${{property}}")
    endif()
    set(${{output}} "${{test_exported_mode}}" PARENT_SCOPE)
endfunction()
macro(idf_component_register)
    cmake_parse_arguments(reg "" "" "SRCS;INCLUDE_DIRS;REQUIRES" ${{ARGN}})
    file(WRITE "${{test_report}}" "sources=${{reg_SRCS}}\nrequires=${{reg_REQUIRES}}\n")
    set(COMPONENT_LIB test_component)
    if(CMAKE_BUILD_EARLY_EXPANSION)
        return()
    endif()
endmacro()
function(target_compile_features)
endfunction()
function(target_compile_options)
endfunction()
function(target_compile_definitions target visibility)
    file(APPEND "${{test_report}}" "definitions=${{ARGN}}\n")
endfunction()
'''+(
                "" if early else
                'unset(PERSISTENT_SETTINGS_BACKEND)\n' +
                ("" if cached is None else
                 f'set(PERSISTENT_SETTINGS_BACKEND "{cached}" CACHE STRING "Test caller mode" FORCE)\n')
            )+f'include([==[{COMPONENT.as_posix()}]==])\n', encoding="utf-8")
            process = subprocess.run([str(CMAKE), "-P", str(script)], cwd=root,
                                     capture_output=True, text=True, encoding="utf-8", errors="replace")
            fields = {}
            if report.exists():
                for line in report.read_text(encoding="utf-8").splitlines():
                    name, value = line.split("=", 1)
                    fields[name] = set(value.split(";")) if value else set()
            return process.returncode, fields, process.stdout + process.stderr

    def assert_mode(self, mode, fields, full):
        fat = mode in ("fat", "both")
        nvs = mode in ("nvs", "both")
        self.assertEqual(fields["sources"], {"src/Store.cpp"} |
                         ({"src/FatStorage.cpp"} if fat else set()) |
                         ({"src/NvsStorage.cpp"} if nvs else set()))
        self.assertEqual(fields["requires"], {"grasp"} |
                         ({"fat_filesystem"} if fat else set()) |
                         ({"nvs_flash"} if nvs else set()))
        if full:
            self.assertEqual(fields["definitions"], {
                f"PERSISTENT_SETTINGS_HAS_FAT={int(fat)}",
                f"PERSISTENT_SETTINGS_HAS_NVS={int(nvs)}"})

    def test_exported_modes_have_identical_early_and_full_dependencies(self):
        for mode in ("nvs", "fat", "both"):
            with self.subTest(mode=mode):
                early_code, early, output = self.run_pass(mode, None, True)
                self.assertEqual(early_code, 0, output)
                full_code, full, output = self.run_pass(mode, mode, False)
                self.assertEqual(full_code, 0, output)
                self.assert_mode(mode, early, False)
                self.assert_mode(mode, full, True)
                self.assertEqual(early["requires"], full["requires"])

    def test_nvs_only_does_not_register_fat_in_either_process(self):
        for early in (True, False):
            code, fields, output = self.run_pass("nvs", "nvs", early)
            self.assertEqual(code, 0, output)
            self.assertNotIn("fat_filesystem", fields["requires"])
            self.assertNotIn("src/FatStorage.cpp", fields["sources"])

    def test_default_both_without_explicit_export(self):
        for early in (True, False):
            code, fields, output = self.run_pass(None, None, early)
            self.assertEqual(code, 0, output)
            self.assert_mode("both", fields, not early)

    def test_cache_cannot_silently_disagree_with_early_scan(self):
        for exported, cached in (("nvs", "both"), ("fat", "nvs"), (None, "nvs")):
            with self.subTest(exported=exported, cached=cached):
                code, fields, _ = self.run_pass(exported, cached, False)
                self.assertNotEqual(code, 0)
                self.assertEqual(fields, {}, "Mismatch must fail before registering dependencies")

    def test_invalid_exported_mode_fails_before_registration(self):
        for early in (True, False):
            code, fields, _ = self.run_pass("invalid", "invalid", early)
            self.assertNotEqual(code, 0)
            self.assertEqual(fields, {})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--cmake")
    arguments, remaining = parser.parse_known_args()
    if arguments.cmake:
        CMAKE = arguments.cmake
    unittest.main(argv=[sys.argv[0], *remaining])
