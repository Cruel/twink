#!/usr/bin/env python3
"""Reproducible strict build, test, and independent consumer certification."""
import argparse
import json
import os
from pathlib import Path
import re
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[1]
COMPONENTS = {"math": "math", "evaluation": "evaluation", "twink": "full"}
MODES = ("installed", "subdirectory", "fetchcontent")


def run(args, cwd=None, capture=False):
    args = [str(arg) for arg in args]
    print("+", shlex.join(args), flush=True)
    if capture:
        result = subprocess.check_output(args, cwd=cwd, text=True, stderr=subprocess.STDOUT)
        print(result, end="", flush=True)
        return result
    subprocess.run(args, cwd=cwd, check=True)


def verify_flags(build, msvc, expected):
    commands = json.loads((build / "compile_commands.json").read_text(encoding="utf-8"))
    assert commands, f"No compile commands in {build}"
    # MSVC Ninja may quote /D options; check actual command tokens, not the cache.
    flags = ("/GR-", "/EHs-c-", "/permissive-", "/Zc:__cplusplus", "_HAS_EXCEPTIONS=0") if msvc else (
        "-std=c++17", "-fno-rtti", "-fno-exceptions")
    files = set()
    for entry in commands:
        cmd = entry.get("command") or " ".join(entry["arguments"])
        if msvc:
            # CL accepts either slash or dash; CMake emits -std:c++17.
            assert re.search(r"(?<!\S)[/-]std:c\+\+17(?=\s|$)", cmd), f"Missing C++17 flag: {cmd}"
        for flag in (*flags, "TWINK_STRICT_ENFORCED=1"):
            assert flag in cmd, f"Missing {flag}: {entry['file']}: {cmd}"
        files.add(Path(entry["file"]).name)
        print(cmd, flush=True)
    assert expected <= files, f"Missing compile witnesses: {expected - files}"
    reports = list(build.rglob("twink_*flags_*.txt"))
    assert reports, f"Missing resolved strict reports: {build}"
    for report in sorted(reports):
        print(report.relative_to(build), flush=True)
        print(report.read_text(encoding="utf-8"), flush=True)
    print(f"Verified {len(commands)} actual strict compile commands.", flush=True)


def verify_link(build, component, target):
    # Ninja expands the dependency graph and prints the actual link command.
    commands = run(["ninja", "-C", build, "-t", "commands", target], capture=True)
    last = commands.strip().splitlines()[-1]
    names = set(re.findall(r"(?:lib)?(twink(?:_math|_evaluation)?)\.(?:a|lib)(?=[\s\"']|$)", last))
    expected = {"twink_math"}
    if component in ("evaluation", "twink"):
        expected.add("twink_evaluation")
    if component == "twink":
        expected.add("twink")
    assert names == expected, f"{component}: link libraries {names}, expected {expected}: {last}"
    print(f"Verified {target} links only {sorted(names)}", flush=True)
    (build / "consumer-link.txt").write_text(last + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", choices=["g++", "clang++", "msvc", "emscripten"], required=True)
    parser.add_argument("--config", choices=["Debug", "Release"], required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--sanitize", action="store_true")
    args = parser.parse_args()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    assert args.jobs > 0
    assert not args.sanitize or args.compiler in ("g++", "clang++"), "Native sanitizers only"
    msvc = args.compiler == "msvc"
    wasm = args.compiler == "emscripten"
    cmake = ["emcmake", "cmake"] if wasm else ["cmake"]
    common = ["-G", "Ninja", f"-DCMAKE_BUILD_TYPE={args.config}", "-DTWINK_STRICT=ON",
              "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON", "-DBUILD_SHARED_LIBS=OFF"]
    if not wasm:
        common += [f"-DCMAKE_CXX_COMPILER={'cl' if msvc else args.compiler}"]
    if args.sanitize:
        common += ["-DTWINK_CALLGRIND_WITNESS=OFF",
                   "-DCMAKE_CXX_FLAGS=-fsanitize=address,undefined -fno-omit-frame-pointer",
                   "-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address,undefined"]
        os.environ["ASAN_OPTIONS"] = "detect_leaks=1:halt_on_error=1"
        os.environ["UBSAN_OPTIONS"] = "halt_on_error=1:print_stacktrace=1"
    build = out / "library"
    install = out / "install"
    run(cmake + ["-S", ROOT, "-B", build, *common, "-DTWINK_BUILD_TESTS=ON", "-DTWINK_BUILD_EXAMPLES=ON"])
    if not args.sanitize and not msvc and not wasm and os.name == "posix":
        assert "twink_keyframe_lookup_witness" in (build / "CTestTestfile.cmake").read_text(), "Missing Callgrind witness (install valgrind and headers)"
    verify_flags(build, msvc, {"config.cpp", "evaluation.cpp", "twink.cpp", "math_consumer.cpp",
                              "evaluation_consumer.cpp", "full_consumer.cpp"})
    run(["cmake", "--build", build, "--config", args.config, "--parallel", args.jobs])
    run(["ctest", "--test-dir", build, "-C", args.config, "--output-on-failure", "--verbose"])
    run(["cmake", "--install", build, "--config", args.config, "--prefix", install])
    package_dir = next(install.rglob("TwinkConfig.cmake")).parent
    for mode in MODES:
        for component, suffix in COMPONENTS.items():
            target = f"standalone_{suffix}_consumer"
            consumer = out / f"{mode}-{component}"
            run(cmake + ["-S", ROOT / "tests/standalone_consumer", "-B", consumer, *common,
                         f"-DTWINK_CONSUMPTION={mode}", f"-DTWINK_COMPONENT={component}",
                         f"-DCMAKE_PREFIX_PATH={install}", f"-Dtwink_DIR={package_dir}", f"-DTwink_DIR={package_dir}"])
            expected = {"full_shell.cpp" if component == "twink" else f"{component}_only.cpp"}
            if mode != "installed":
                expected |= {"config.cpp", "evaluation.cpp", "twink.cpp"}
            verify_flags(consumer, msvc, expected)
            run(["cmake", "--build", consumer, "--config", args.config, "--target", target, "--parallel", args.jobs])
            verify_link(consumer, component, target)
            run(["ctest", "--test-dir", consumer, "-C", args.config, "--output-on-failure", "--verbose"])
    print(f"PASS: {args.compiler} {args.config}, all 9 independent consumer gates.", flush=True)


if __name__ == "__main__":
    main()
