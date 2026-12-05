#!/usr/bin/env python3
"""Compare identical strict public-API workloads with the certified v0.2.0."""
import argparse
import csv
import io
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import tarfile

sys.dont_write_bytecode = True
from certify import ROOT, run, verify_flags

BASELINE = "5b2c7bfc3a001bf791d4c1fba559dd8f1a0595ee"


def capture(args):
    return subprocess.check_output([str(arg) for arg in args], text=True)


def build(source, directory, compiler, jobs):
    msvc = compiler == "msvc"
    wasm = compiler == "emscripten"
    cmake = ["emcmake", "cmake"] if wasm else ["cmake"]
    flags = "/O2 /DNDEBUG" if msvc else "-O2 -DNDEBUG"
    options = [] if wasm else [f"-DCMAKE_CXX_COMPILER={'cl' if msvc else compiler}"]
    run(cmake + ["-S", ROOT / "benchmarks", "-B", directory, "-G", "Ninja",
                 "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_CXX_FLAGS_RELEASE={flags}",
                 "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON", f"-DTWINK_SOURCE_DIR={source}", *options])
    verify_flags(directory, msvc, {"reactive.cpp", "reactive_parity.cpp"})
    run(["cmake", "--build", directory, "--parallel", jobs, "--target",
         "twink_reactive", "twink_reactive_parity"])
    suffix = ".js" if wasm else ".exe" if msvc else ""
    prefix = ["node"] if wasm else []
    return prefix + [directory / ("twink_reactive" + suffix)], prefix + [directory / ("twink_reactive_parity" + suffix)]


def profile(command, compiler, directory, label, case):
    # A single workload per profile attributes costs to the public update
    # path instead of mixing unrelated solver regimes.
    workload = ["50000", case]
    if compiler == "emscripten":
        run(["node", "--cpu-prof", "--cpu-prof-interval=100",
             f"--cpu-prof-dir={directory}", f"--cpu-prof-name={label}.cpuprofile",
             *command[1:], *workload])
    elif compiler == "msvc":
        # WPR/ETW is optional on the runner; do not pretend a timing trace
        # is a sampled CPU profile if privileges/tooling are unavailable.
        wpr = shutil.which("wpr")
        if not wpr:
            print("Windows CPU sampling unavailable: WPR not installed.", flush=True)
            return
        start = subprocess.run([wpr, "-start", "CPU", "-filemode"], check=False)
        if start.returncode != 0:
            print(f"Windows CPU sampling unavailable: WPR start returned {start.returncode}.", flush=True)
            return
        try:
            run(command + ["2000000", case])
        finally:
            run([wpr, "-stop", directory / f"{label}.etl"])
    else:
        output = directory / f"{label}.callgrind"
        run(["valgrind", "--tool=callgrind", f"--callgrind-out-file={output}",
             *command, *workload])
        summary = capture(["callgrind_annotate", "--inclusive=no", "--threshold=95", output])
        (directory / f"{label}.profile.txt").write_text(summary, encoding="utf-8")
        print(summary, flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", choices=["g++", "clang++", "msvc", "emscripten"], required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--count", type=int, default=20000)
    parser.add_argument("--trials", type=int, default=3)
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--profile", action="store_true")
    args = parser.parse_args()
    assert args.count > 0 and args.trials > 0 and args.jobs > 0
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    baseline_source = out / "v0.2.0-source"
    baseline_source.mkdir(exist_ok=False)
    archive = out / "v0.2.0.tar"
    run(["git", "-C", ROOT, "archive", "--format=tar", f"--output={archive}", BASELINE])
    with tarfile.open(archive) as tar:
        # This archive is produced from the pinned, trusted repository commit.
        tar.extractall(baseline_source)
    archive.unlink()
    print(f"Baseline {BASELINE}; candidate {capture(['git', '-C', ROOT, 'rev-parse', 'HEAD']).strip()}", flush=True)
    run(["git", "-C", ROOT, "status", "--short"])
    commands = {}
    witnesses = {}
    for label, source in (("baseline", baseline_source), ("candidate", ROOT)):
        commands[label], parity = build(source, out / label, args.compiler, args.jobs)
        witnesses[label] = capture(parity)
        (out / f"{label}.parity.txt").write_text(witnesses[label], encoding="utf-8")
        print(label, "public-state parity witness:\n", witnesses[label], flush=True)
    assert witnesses["baseline"] == witnesses["candidate"], "Public state/error digest differs from v0.2.0"

    samples = {}
    checksums = {}
    for trial in range(args.trials):
        order = ("baseline", "candidate") if trial % 2 == 0 else ("candidate", "baseline")
        for label in order:
            raw = capture(commands[label] + [str(args.count)])
            (out / f"{label}-{trial + 1}.csv").write_text(raw, encoding="utf-8")
            rows = list(csv.DictReader(io.StringIO(raw)))
            assert len(rows) == 120, f"Expected 40 workloads * 3 operations, got {len(rows)}"
            for row in rows:
                key = row["case"], row["operation"]
                assert int(row["allocations"]) == 0, f"{label}: allocation in {key}"
                checksum = row["normalized_checksum"]
                assert checksums.setdefault(key, checksum) == checksum, f"Checksum mismatch in {key}"
                samples.setdefault((label, *key), []).append(float(row["ns_per_operation"]))

    summary = io.StringIO()
    writer = csv.writer(summary, lineterminator="\n")
    writer.writerow(["case", "operation", "baseline_ns", "candidate_ns", "speedup", "allocations"])
    for case, operation in checksums:
        old = statistics.median(samples["baseline", case, operation])
        new = statistics.median(samples["candidate", case, operation])
        writer.writerow([case, operation, f"{old:.3f}", f"{new:.3f}", f"{old / new:.3f}", 0])
    report = summary.getvalue()
    (out / "summary.csv").write_text(report, encoding="utf-8")
    print(report, flush=True)
    if args.profile:
        for label, command in commands.items():
            for kind in ("damping", "critical"):
                profile(command, args.compiler, out, f"{label}-{kind}", f"float3/ordinary/{kind}")


if __name__ == "__main__":
    main()
