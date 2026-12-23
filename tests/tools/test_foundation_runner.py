"""Pure runner checks: no Windows compiler, game or VR runtime is executed."""
import contextlib
import importlib.util
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("h2_test_foundation", ROOT / "tests" / "tools" / "test_foundation.py")
foundation = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = foundation
SPEC.loader.exec_module(foundation)


class RunnerTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="h2 runner spaces ")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name) / "repository path"
        self.root.mkdir()
        self.toolchain = Path(self.temp.name) / "llvm mingw"
        self.bin = self.toolchain / "bin"
        self.bin.mkdir(parents=True)
        for arch in ("i686", "x86_64"):
            for suffix in ("", ".exe"):
                (self.bin / f"{arch}-w64-mingw32-clang++{suffix}").touch()
        for target in foundation.CATALOG:
            source = self.root / "tests" / "unit" / f"{target.name}.cpp"
            source.parent.mkdir(parents=True, exist_ok=True)
            source.touch()
        self.shared = self.root / "src" / "launcher" / "settings" / "ui"
        self.shared.mkdir(parents=True)
        for name in ("model.hpp", "connection.hpp", "theme.hpp", "window.hpp"):
            (self.shared / name).touch()

    def options(self, *args):
        return foundation.parser().parse_args(["--toolchain", str(self.toolchain), *args])

    def test_catalog_is_unique_and_module_selection_is_exact(self):
        self.assertEqual(6, len(foundation.CATALOG))
        self.assertEqual(6, len({target.name for target in foundation.CATALOG}))
        self.assertEqual(5, len(foundation.select_targets("settings")))
        self.assertEqual(["h2_runtime_settings_test"], [target.name for target in foundation.select_targets("runtime")])
        with self.assertRaises(foundation.ConfigurationError):
            foundation.select_targets("camera")

    def test_defaults_match_windows_game_architecture(self):
        options = foundation.parser().parse_args([])
        self.assertEqual("all", options.module)
        self.assertEqual("x86", options.arch)
        self.assertFalse(options.build_only)

    def test_list_needs_no_compiler_submodule_runner_or_source(self):
        with mock.patch.object(foundation, "make_plan", side_effect=AssertionError("must not validate")), contextlib.redirect_stdout(io.StringIO()) as output:
            self.assertEqual(0, foundation.main(["--list", "--module", "runtime"], root=self.root / "absent", windows=False))
        self.assertEqual("runtime: h2_runtime_settings_test\n", output.getvalue())

    def test_compile_argv_preserves_spaces_and_has_release_checks(self):
        jobs = foundation.make_plan(self.options("--module", "settings", "--build-only"), self.root, False)
        adapter = next(job for job in jobs if job.target.name == "h2_settings_adapter_test")
        self.assertEqual(str(self.bin / "i686-w64-mingw32-clang++"), adapter.compile[0])
        for flag in foundation.FLAGS:
            self.assertIn(flag, adapter.compile)
        self.assertIn(str(self.root / "tests" / "unit" / "h2_settings_adapter_test.cpp"), adapter.compile)
        self.assertIn(str(self.root / ".cache-build" / "foundation" / "x86" / "h2_settings_adapter_test.exe"), adapter.compile)
        self.assertEqual(("-lbcrypt", "-lshell32"), adapter.compile[-2:])
        self.assertEqual((), adapter.run)
        self.assertNotIn("-lbcrypt", jobs[0].compile)
        self.assertFalse((self.root / ".cache-build").exists())

    def test_compiler_root_bin_and_windows_suffix(self):
        self.assertEqual(self.bin / "x86_64-w64-mingw32-clang++.exe", foundation.compiler_path(self.toolchain, "x64", True))
        self.assertEqual(self.bin / "i686-w64-mingw32-clang++", foundation.compiler_path(self.bin, "x86", False))
        with self.assertRaises(foundation.ConfigurationError):
            foundation.compiler_path(None, "x86", True)
        with self.assertRaises(foundation.ConfigurationError):
            foundation.compiler_path(self.root, "x64", True)

    def test_linux_rejects_execution_without_runner_before_any_output(self):
        with contextlib.redirect_stderr(io.StringIO()) as error, mock.patch.object(foundation, "execute") as execute:
            self.assertEqual(2, foundation.main(["--toolchain", str(self.toolchain)], root=self.root, windows=False))
        self.assertIn("--runner", error.getvalue())
        execute.assert_not_called()
        self.assertFalse((self.root / ".cache-build").exists())

    def test_missing_launcher_source_is_explicit_and_runtime_is_independent(self):
        (self.shared / "model.hpp").unlink()
        with self.assertRaisesRegex(foundation.ConfigurationError, "settings UI sources are missing"):
            foundation.make_plan(self.options("--module", "settings", "--build-only"), self.root, False)
        jobs = foundation.make_plan(self.options("--module", "runtime", "--build-only"), self.root, False)
        self.assertEqual(1, len(jobs))

    def test_missing_source_refuses_entire_plan(self):
        (self.root / "tests" / "unit" / "h2_runtime_settings_test.cpp").unlink()
        with self.assertRaisesRegex(foundation.ConfigurationError, "Test source is missing"):
            foundation.make_plan(self.options("--build-only"), self.root, False)
        self.assertFalse((self.root / ".cache-build").exists())

    def test_runner_is_one_executable_argument_and_respects_arch(self):
        runner = Path(self.temp.name) / "Wine executable"
        runner.touch()
        jobs = foundation.make_plan(self.options("--arch", "x64", "--module", "runtime", "--runner", str(runner)), self.root, False)
        self.assertEqual((str(runner), str(self.root / ".cache-build" / "foundation" / "x64" / "h2_runtime_settings_test.exe")), jobs[0].run)
        self.assertIn("x86_64-w64-mingw32-clang++", jobs[0].compile[0])
        with mock.patch.object(foundation.shutil, "which", return_value=None):
            with self.assertRaisesRegex(foundation.ConfigurationError, "runner executable was not found"):
                foundation.runner_command("not-a-runner", False, False)
        with mock.patch.object(foundation.shutil, "which", return_value="/usr/bin/wine64"):
            self.assertEqual(("/usr/bin/wine64",), foundation.runner_command("wine64", False, False))

    def test_windows_runs_native_binary_without_runner(self):
        jobs = foundation.make_plan(self.options("--module", "runtime"), self.root, True)
        self.assertEqual((str(self.root / ".cache-build" / "foundation" / "x86" / "h2_runtime_settings_test.exe"),), jobs[0].run)

    def test_build_only_does_not_require_or_resolve_runner(self):
        with mock.patch.object(foundation.shutil, "which", side_effect=AssertionError("unused runner")):
            jobs = foundation.make_plan(self.options("--module", "runtime", "--build-only", "--runner", "missing"), self.root, False)
        self.assertEqual((), jobs[0].run)

    def test_execute_uses_argv_and_reports_failed_command(self):
        command = ("compiler path", "source path.cpp", "-o", "test output.exe")
        with mock.patch.object(foundation.subprocess, "run", return_value=subprocess.CompletedProcess(command, 7)) as run, contextlib.redirect_stdout(io.StringIO()):
            with self.assertRaisesRegex(foundation.CommandError, "exit 7") as error:
                foundation.execute(command, self.root, False)
        run.assert_called_once_with(command, cwd=self.root, check=False)
        self.assertIn("source path.cpp", str(error.exception))
        self.assertNotIn("shell", run.call_args.kwargs)
        with mock.patch.object(foundation.subprocess, "run", side_effect=OSError("unavailable")), contextlib.redirect_stdout(io.StringIO()):
            with self.assertRaisesRegex(foundation.CommandError, "Could not execute"):
                foundation.execute(command, self.root, True)

    def test_main_stops_on_first_failure_without_touching_dist(self):
        with mock.patch.object(foundation, "execute", side_effect=foundation.CommandError("test failure")) as execute, contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(1, foundation.main(["--toolchain", str(self.toolchain), "--build-only"], root=self.root, windows=False))
        self.assertEqual(1, execute.call_count)
        self.assertTrue((self.root / ".cache-build" / "foundation" / "x86").is_dir())
        self.assertFalse((self.root / "dist-vr-hitman2-native").exists())

    def test_main_executes_every_selected_build_and_test(self):
        with mock.patch.object(foundation, "execute") as execute, contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(0, foundation.main(["--toolchain", str(self.toolchain), "--module", "runtime"], root=self.root, windows=True))
        self.assertEqual(2, execute.call_count)
        self.assertIn("-DNDEBUG", execute.call_args_list[0].args[0])
        self.assertEqual(1, len(execute.call_args_list[1].args[0]))


if __name__ == "__main__":
    unittest.main()
