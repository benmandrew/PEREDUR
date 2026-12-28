"""Runs the build's drivers and Spot tools for the seeded-corpus scripts.

``seed_corpus.py`` and ``probe_seeded.py`` share this module:

- ``Tools`` resolves the build's own drivers (``<build>/realize`` and so on)
  and the Spot tools of the Spot the build compiled in: ``SPOT_BIN_DIR`` in
  ``<build>/CMakeCache.txt``, or ``$PEREDUR_SPOT_BIN_DIR`` where set, as the
  C++ does. It never falls back to PATH, where a lab host's own Spot (2.14.5
  on av2 and av3) predates ``--satisfiable`` and has known bugs.
- ``CpuPool`` runs jobs on a thread pool, each job holding one CPU and
  launching its tools under ``taskset`` on it. Every driver sizes its thread
  pool by CPU affinity, so concurrent unpinned drivers each start a worker
  per CPU and the host spends its time in the kernel (commit 2ad70c4d).
- ``run`` runs one command with a timeout and optional stdin.
- ``compare_relations``, ``ltlfilt_satisfiable`` and ``RealizeCache`` batch
  the calls the scripts make once per candidate.

A batch helper that cannot read every answer from one run (the run timed
out, failed, or printed an error) asks again one item at a time, so a batch
gives each item the answer its own run gives.
"""

from __future__ import annotations

import hashlib
import os
import queue
import re
import shutil
import subprocess
import tempfile
import threading
from concurrent.futures import Future, ThreadPoolExecutor
from contextlib import contextmanager
from pathlib import Path
from typing import Callable, Iterable, Iterator, Sequence, TypeVar

from common import cmake_cache_entry

T = TypeVar("T")
R = TypeVar("R")

# The relation compare_relations gives a repair when a run of compare over
# it alone outlives its timeout, and when that run fails or prints no line
# for it.
KILLED = "killed"
FAILED = "failed"


class ToolMissing(RuntimeError):
    """A driver or Spot tool the build should hold is absent."""


class Tools:
    """The drivers of the build in @p build and the tools of its Spot."""

    def __init__(self, build: Path):
        self.build = Path(build)

    def driver(self, name: str) -> Path:
        path = self.build / name
        if not (path.is_file() and os.access(path, os.X_OK)):
            raise ToolMissing(
                f"{path} is absent: build it first "
                f"(cmake --build {self.build} --target {name})")
        return path

    def spot_bin_dir(self) -> Path:
        env = os.environ.get("PEREDUR_SPOT_BIN_DIR")
        if env:
            return Path(env)
        cached = cmake_cache_entry(self.build, "SPOT_BIN_DIR")
        if not cached:
            raise ToolMissing(
                f"{self.build}/CMakeCache.txt names no SPOT_BIN_DIR: "
                "configure the build, or set PEREDUR_SPOT_BIN_DIR. The Spot "
                "on PATH is never used.")
        return Path(cached)

    def spot(self, name: str) -> Path:
        path = self.spot_bin_dir() / name
        if not (path.is_file() and os.access(path, os.X_OK)):
            raise ToolMissing(f"{path} is absent: the build's Spot has no "
                              f"{name}. The Spot on PATH is never used.")
        return path


def run(cmd: Sequence[str | Path], timeout: float,
        stdin: str | None = None, pin: Sequence[str] = (),
        env: dict[str, str] | None = None
        ) -> subprocess.CompletedProcess[str] | None:
    """Runs @p cmd under @p pin; None when it outlives @p timeout seconds."""
    try:
        return subprocess.run([*pin, *map(str, cmd)], capture_output=True,
                              text=True, input=stdin, timeout=timeout,
                              env=env, check=False)
    except subprocess.TimeoutExpired:
        return None


class CpuPool:
    """@p jobs workers, each running its job's tools pinned to one CPU of
    this process's affinity. Refuses more jobs than usable CPUs."""

    def __init__(self, jobs: int):
        cpus = sorted(os.sched_getaffinity(0))
        if jobs > len(cpus):
            raise ValueError(f"--jobs {jobs} exceeds the {len(cpus)} CPUs "
                             "this process may use")
        if jobs < 1:
            raise ValueError("--jobs must be at least 1")
        if shutil.which("taskset") is None:
            raise ToolMissing("taskset is not on PATH")
        self.jobs = jobs
        self._free: queue.Queue[int] = queue.Queue()
        for cpu in cpus[:jobs]:
            self._free.put(cpu)

    @contextmanager
    def pinned(self) -> Iterator[list[str]]:
        """The ``taskset`` prefix of a CPU held until the block ends."""
        cpu = self._free.get()
        try:
            yield ["taskset", "-c", str(cpu)]
        finally:
            self._free.put(cpu)

    def map(self, fn: Callable[[T, list[str]], R],
            items: Iterable[T]) -> list[R]:
        """``fn(item, pin)`` for each item, in order."""
        def one(item: T) -> R:
            with self.pinned() as pin:
                return fn(item, pin)
        with ThreadPoolExecutor(max_workers=self.jobs) as pool:
            return list(pool.map(one, items))

    def imap(self, fn: Callable[[T, list[str]], R],
             items: Iterable[T]) -> Iterator[R]:
        """As ``map``, yielding each result in order as it is ready."""
        def one(item: T) -> R:
            with self.pinned() as pin:
                return fn(item, pin)
        with ThreadPoolExecutor(max_workers=self.jobs) as pool:
            yield from pool.map(one, items)


# One line of compare's report: the repair, its strongest relation to any
# ideal, and the fitness when the repair has one.
_COMPARE_LINE = re.compile(
    r"^(\S+)\s+:\s+(.*?)(?:\s+\[fitness: [^\]]*\])?\s*$")
_NAMED = re.compile(
    r"^(equivalent to|strictly stronger than|strictly weaker than) (\S+)$")


def parse_compare(stdout: str) -> dict[str, tuple[str, str | None]]:
    """Each repair line of compare's report as name to (relation, ideal).
    The ideal is None for ``incomparable`` and ``timeout``, which name
    none."""
    out: dict[str, tuple[str, str | None]] = {}
    for ln in stdout.splitlines():
        m = _COMPARE_LINE.match(ln.strip())
        if not m:
            continue
        detail = m.group(2)
        if detail in ("incomparable", "timeout"):
            out[m.group(1)] = (detail, None)
            continue
        named = _NAMED.match(detail)
        if named:
            out[m.group(1)] = (named.group(1), named.group(2))
    return out


def compare_relations(compare: Path, repairs: Sequence[Path], ideal: Path,
                      *, order: str | None, call_timeout: int,
                      timeout: float, pin: Sequence[str] = (),
                      env: dict[str, str] | None = None
                      ) -> list[tuple[str, str | None]]:
    """The relation of each of @p repairs to @p ideal, from one ``compare``
    run with every repair in its repairs directory.

    Each answer is what ``compare`` prints for that repair: (relation,
    ideal name), the name being None for ``incomparable`` and ``timeout``.
    Where a run of ``compare`` over that repair alone, given @p timeout
    seconds, times out the answer is (``KILLED``, None); where it fails or
    prints no line for the repair, (``FAILED``, None).

    The batch gets @p timeout seconds per repair. If it times out, fails or
    leaves a repair out, each repair is asked again alone with @p timeout,
    so every answer is the one a run over that repair alone gives. The
    repairs' file names must be distinct."""
    names = [p.name for p in repairs]
    assert len(set(names)) == len(names), "repair file names must differ"
    if not repairs:
        return []

    def once(batch: Sequence[Path], limit: float):
        with tempfile.TemporaryDirectory(prefix="compare-") as tmp:
            rdir, idir = Path(tmp) / "r", Path(tmp) / "i"
            rdir.mkdir()
            idir.mkdir()
            for p in batch:
                shutil.copy(p, rdir / p.name)
            shutil.copy(ideal, idir / ideal.name)
            cmd: list[str | Path] = [compare]
            if order is not None:
                cmd += ["--order", order]
            cmd += ["--repairs", rdir, "--ideals", idir,
                    "--timeout", str(call_timeout)]
            out = run(cmd, limit, pin=pin, env=env)
        if out is None:
            return KILLED
        return parse_compare(out.stdout) if out.returncode == 0 else FAILED

    found = once(repairs, timeout * len(repairs))
    if isinstance(found, dict) and all(n in found for n in names):
        return [found[n] for n in names]
    answers: list[tuple[str, str | None]] = []
    for p in repairs:
        alone = once([p], timeout)
        if isinstance(alone, str):
            answers.append((alone, None))
        else:
            answers.append(alone.get(p.name, (FAILED, None)))
    return answers


def ltlfilt_satisfiable(ltlfilt: Path, formulas: Sequence[str],
                        timeout: float, pin: Sequence[str] = ()
                        ) -> list[bool | None]:
    """Whether each of @p formulas is satisfiable, from one
    ``ltlfilt --satisfiable`` run that prints the input line number
    (``--format=%L``) of each satisfiable formula.

    None where ``ltlfilt`` over that formula alone, given @p timeout seconds,
    times out or fails. The batch gets @p timeout seconds per formula; if it
    times out or fails (an unparsable line makes ``ltlfilt`` exit 2 and
    drop that line), each formula is asked again alone."""
    if not formulas:
        return []
    for f in formulas:
        assert "\n" not in f, "a formula must fit on one line"

    def once(batch: Sequence[str], limit: float) -> list[bool] | None:
        out = run([ltlfilt, "--satisfiable", "--format=%L", "-F", "-"],
                  limit, stdin="".join(f + "\n" for f in batch), pin=pin)
        if out is None or out.returncode not in (0, 1):
            return None
        sat = {int(ln) for ln in out.stdout.split()}
        assert sat <= set(range(1, len(batch) + 1)), out.stdout
        return [k + 1 in sat for k in range(len(batch))]

    found = once(formulas, timeout * len(formulas))
    if found is not None:
        return list(found)
    answers: list[bool | None] = []
    for f in formulas:
        alone = once([f], timeout)
        answers.append(alone[0] if alone is not None else None)
    return answers


# realize's own ltlsynt budget is off, which is one unbounded attempt with no
# decomposition re-ask: realize's behaviour before 2026-12-05, which the
# seeded corpora were built under. The caller's timeout bounds the call.
REALIZE_FLAGS = ("--timeout", "0")


def realize_verdict(realize: Path, path: Path, timeout: float,
                    pin: Sequence[str] = (),
                    flags: Sequence[str] = REALIZE_FLAGS) -> str:
    """``realize``'s verdict on one file, given @p flags: REALIZABLE,
    UNREALIZABLE, TIMEOUT, or ERROR when it exits non-zero or prints
    nothing."""
    out = run([realize, *flags, path], timeout, pin=pin)
    if out is None:
        return "TIMEOUT"
    words = out.stdout.split()
    return words[-1] if out.returncode == 0 and words else "ERROR"


class RealizeCache:
    """``realize`` verdicts keyed by file content and extension, so a file
    that recurs (most single-guarantee files of a base's candidates are the
    same) is decided once. ``realize``'s multi-file mode is not used: it
    stops at the first undecided file and has no per-file timeout, so a
    batch would read timeouts differently.

    Every verdict is kept, TIMEOUT and ERROR included: the same file given
    the same budget again would only spend it again. Threads asking for the
    same key at once share one run."""

    def __init__(self, realize: Path, flags: Sequence[str] = REALIZE_FLAGS):
        self.realize = realize
        self.flags = tuple(flags)
        self._lock = threading.Lock()
        self._verdicts: dict[tuple[str, str], Future[str]] = {}
        self.hits = 0
        self.runs = 0

    def verdict(self, path: Path, timeout: float,
                pin: Sequence[str] = ()) -> str:
        key = (path.suffix,
               hashlib.sha256(path.read_bytes()).hexdigest())
        with self._lock:
            fut = self._verdicts.get(key)
            owner = fut is None
            if owner:
                fut = self._verdicts[key] = Future()
                self.runs += 1
            else:
                self.hits += 1
        assert fut is not None
        if owner:
            try:
                fut.set_result(
                    realize_verdict(self.realize, path, timeout, pin,
                                    self.flags))
            except BaseException as exc:
                fut.set_exception(exc)
                raise
        return fut.result()
