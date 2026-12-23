#!/usr/bin/env python3
"""Build and run only H2's settings/runtime foundation tests.

Uses the same Windows C++ sources as build-vr.ps1. It never changes dist or
package INIs. Linux hosts can cross-compile and explicitly opt into a runner.
"""
from __future__ import annotations

import argparse
from dataclasses import dataclass
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
from typing import Sequence

ROOT = Path(__file__).resolve().parents[2]
FLAGS = ("-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror", "-DNDEBUG", "-static")


@dataclass(frozen=True)
class Target:
    name: str
    module: str
    libraries: tuple[str, ...] = ()


CATALOG = (
    Target("h2_settings_model_test", "settings"),
    Target("h2_settings_adapter_test", "settings", ("-lbcrypt", "-lshell32")),
    Target("h2_connection_test", "settings"),
    Target("h2_game_options_test", "settings"),
    Target("h2_renderer_selection_test", "settings"),
    Target("h2_runtime_settings_test", "runtime"),
)


class ConfigurationError(RuntimeError):
    """Invalid prerequisites; no build or test has started."""


class CommandError(RuntimeError):
    """A compiler or test command could not complete successfully."""


@dataclass(frozen=True)
class Job:
    target: Target
    compile: tuple[str, ...]
    run: tuple[str, ...]


def parser() -> argparse.ArgumentParser:
    result = argparse.ArgumentParser(description=__doc__)
    result.add_argument("--toolchain", type=Path, help="LLVM-MinGW root or bin directory")
    result.add_argument("--module", choices=("settings", "runtime", "all"), default="all")
    result.add_argument("--arch", choices=("x86", "x64"), default="x86")
    result.add_argument("--runner", help="Test runner executable, for example /path/to/wine64")
    result.add_argument("--build-only", action="store_true", help="Compile tests without executing them")
    result.add_argument("--list", action="store_true", help="List selected tests without checking prerequisites")
    return result


def select_targets(module: str) -> tuple[Target, ...]:
    if module not in ("settings", "runtime", "all"):
        raise ConfigurationError(f"Unknown module: {module}")
    return tuple(target for target in CATALOG if module == "all" or target.module == module)


def compiler_path(toolchain: Path | None, arch: str, windows: bool) -> Path:
    if toolchain is None:
        raise ConfigurationError("Pass --toolchain with the LLVM-MinGW root or bin directory.")
    prefix = "i686" if arch == "x86" else "x86_64"
    base = f"{prefix}-w64-mingw32-clang++"
    suffixes = (".exe", "") if windows else ("", ".exe")
    toolchain = toolchain.expanduser().resolve()
    for folder in (toolchain, toolchain / "bin"):
        for suffix in suffixes:
            candidate = folder / (base + suffix)
            if candidate.is_file():
                return candidate
    raise ConfigurationError(f"Missing {base} compiler in {toolchain} or its bin directory.")


def runner_command(value: str | None, windows: bool, build_only: bool) -> tuple[str, ...]:
    if build_only:
        return ()
    if not value:
        if windows:
            return ()
        raise ConfigurationError("On non-Windows hosts pass --runner or use --build-only. Tests are never skipped.")
    path = Path(value).expanduser()
    if path.is_file():
        return (str(path.resolve()),)
    found = shutil.which(value)
    if found:
        return (found,)
    raise ConfigurationError(f"Test runner executable was not found: {value}")


def make_plan(options: argparse.Namespace, root: Path, windows: bool) -> tuple[Job, ...]:
    targets = select_targets(options.module)
    runner = runner_command(options.runner, windows, options.build_only)
    if any(target.module == "settings" for target in targets):
        shared = root / "src" / "launcher" / "settings" / "ui"
        if not all((shared / name).is_file() for name in ("model.hpp", "connection.hpp", "theme.hpp", "window.hpp")):
            raise ConfigurationError("The Hitman 2 settings UI sources are missing.")
    compiler = compiler_path(options.toolchain, options.arch, windows)
    output = root / ".cache-build" / "foundation" / options.arch
    jobs = []
    for target in targets:
        source = root / "tests" / "unit" / f"{target.name}.cpp"
        if not source.is_file():
            raise ConfigurationError(f"Test source is missing: {source}")
        binary = output / f"{target.name}.exe"
        compile_command = (str(compiler), *FLAGS, "-I", str(root / "src"), str(source), "-o", str(binary), *target.libraries)
        test_command = () if options.build_only else (*runner, str(binary))
        jobs.append(Job(target, compile_command, test_command))
    return tuple(jobs)


def display_command(command: Sequence[str], windows: bool) -> str:
    return subprocess.list2cmdline(command) if windows else shlex.join(command)


def execute(command: tuple[str, ...], root: Path, windows: bool) -> None:
    shown = display_command(command, windows)
    print(f"$ {shown}", flush=True)
    try:
        result = subprocess.run(command, cwd=root, check=False)
    except OSError as error:
        raise CommandError(f"Could not execute {shown}: {error}") from error
    if result.returncode:
        raise CommandError(f"Command failed (exit {result.returncode}): {shown}")


def main(argv: Sequence[str] | None = None, *, root: Path = ROOT, windows: bool | None = None) -> int:
    options = parser().parse_args(argv)
    if options.list:
        for target in select_targets(options.module):
            print(f"{target.module}: {target.name}")
        return 0
    windows = os.name == "nt" if windows is None else windows
    root = root.resolve()
    try:
        # Validate the whole selection before creating output or running a compiler.
        jobs = make_plan(options, root, windows)
        output = root / ".cache-build" / "foundation" / options.arch
        output.mkdir(parents=True, exist_ok=True)
        for job in jobs:
            print(f"[{options.arch}] {job.target.name}", flush=True)
            execute(job.compile, root, windows)
            if job.run:
                execute(job.run, root, windows)
        action = "compiled" if options.build_only else "compiled and passed"
        print(f"{len(jobs)} foundation tests {action}; output: {output}", flush=True)
        return 0
    except ConfigurationError as error:
        print(f"Configuration error: {error}", file=sys.stderr)
        return 2
    except CommandError as error:
        print(str(error), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
