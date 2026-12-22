# SPDX-License-Identifier: GPL-3.0-only
"""Interrupt, corrupt, migrate and reopen disposable projects in two formats.

journal  versioned JSON manifest, previous generation and checksummed journal
sqlite   one WAL database with the same commands and a portable JSON export

Every file operation of the journal store passes through one hook, so the test
stops at each boundary in turn. A stop leaves the bytes that a killed process
leaves. It does not model lost write caches, controller faults or power loss.
"""
import copy
import errno
import hashlib
import json
import os
from pathlib import Path
import random
import shutil
import sqlite3
import statistics
import subprocess
import sys
import tempfile
import time
import zlib

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build" / "recovery"
SCHEMA = 2


class ProjectError(Exception):
    """The project cannot be opened or written. Source files stay unchanged."""


class Crash(BaseException):
    """Simulated process stop."""


def canonical(state):
    return json.dumps(state, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode()


def semantic(state):
    """Identity of the edit. Media locations are excluded, fingerprints are not."""
    view = {k: v for k, v in state.items() if k != "media"}
    view["media"] = [{k: v for k, v in m.items() if k != "path"} for m in state["media"]]
    return hashlib.sha256(canonical(view)).hexdigest()


def sample(count):
    return {
        "uuid": "00000000-0000-4000-8000-000000000001",
        "media": [{"id": 0, "path": "media/a.bin", "sha256": hashlib.sha256(b"camera").hexdigest(), "bytes": 6}],
        "clips": [{"id": i, "group": i // 2, "track": i % 12, "start": i // 12 * 240, "length": 240,
                   "offset": 1000, "media": 0} for i in range(count)],
        "markers": [{"at": 48, "name": "Début ✂"}],
        # A newer or missing plugin. Its payload must survive every round trip.
        "effects": [{"clip": 1, "type": "org.example.unknown", "version": 7, "payload": {"k": [1, None, "é"]}}],
    }


def apply(state, command):
    """Move both members of one linked pair, or reject without mutation."""
    first, delta = command["pair"] * 2, command["delta"]
    pair = state["clips"][first:first + 2]
    if len(pair) != 2 or first < 0 or any(c["offset"] + delta < 0 for c in pair):
        raise ProjectError("Rejected linked edit")
    for clip in pair:
        clip["offset"] += delta


def command_for(revision, count):
    return {"pair": revision * 137 % (count // 2), "delta": revision}


class Files:
    """The only writer used by JournalStore. Stops or fails at one chosen step."""

    def __init__(self, stop=None, full=None):
        self.stop, self.full, self.steps, self.names = stop, full, 0, []

    def step(self, name, partial=None):
        index, self.steps = self.steps, self.steps + 1
        self.names.append(name)
        if index == self.stop:
            if partial:
                partial()
            raise Crash(name)
        if index == self.full:
            if partial:
                partial()
            raise OSError(errno.ENOSPC, "Simulated full disk")

    def write(self, handle, data, name):
        self.step(name, lambda: handle.write(data[:len(data) // 2]))
        handle.write(data)

    def sync(self, handle, name):
        self.step(name)
        os.fsync(handle.fileno())

    def replace(self, a, b, name):
        self.step(name)
        os.replace(a, b)

    def unlink(self, path, name):
        self.step(name)
        path.unlink(missing_ok=True)


def migrate(document):
    """Return current state and applied steps. Never write to the source."""
    schema, steps = document.get("schema"), []
    if type(schema) is not int or schema < 0:
        raise ProjectError("Unknown project format")
    if schema > SCHEMA:
        raise ProjectError(f"Project schema {schema} is newer than supported schema {SCHEMA}")
    document = copy.deepcopy(document)
    if schema == 0:
        # v0 stored seconds and no link groups. Its frame rate is explicit.
        rate = document.pop("fps")
        for clip in document["state"]["clips"]:
            for key in ("start", "length", "offset"):
                value = clip[key] * rate
                if abs(value - round(value)) > 1e-6:
                    raise ProjectError("v0 position is not on a frame")
                clip[key] = round(value)
            clip["group"] = clip["id"] // 2
        steps.append("0->1")
        schema = 1
    if schema == 1:
        document["state"].setdefault("markers", [])
        document["state"].setdefault("effects", [])
        steps.append("1->2")
    return document["state"], steps


class JournalStore:
    """journal-N holds the commands after revision N, so compaction needs only
    one atomic manifest replacement. The previous generation and its journal
    stay until the next compaction."""

    def __init__(self, folder, files=None):
        self.folder, self.files = Path(folder), files or Files()
        self.state = self.revision = self.base = self.log = None
        self.report = []
        self.chain = 0
        self.valid = 0

    def main(self):
        return self.folder / "project.json"

    def previous(self):
        return self.folder / "project.prev.json"

    def journal(self, base):
        return self.folder / f"journal-{base}.log"

    def encode(self):
        body = {"schema": SCHEMA, "revision": self.revision, "state": self.state}
        return json.dumps({**body, "digest": hashlib.sha256(canonical(body)).hexdigest()},
                          separators=(",", ":"), ensure_ascii=False).encode()

    @staticmethod
    def read_manifest(path):
        document = json.loads(path.read_bytes().decode("utf-8"))
        if document.get("schema", 0) > SCHEMA:
            migrate(document)  # raises with a precise message
        if document.get("schema") == SCHEMA:
            digest = document.pop("digest", None)
            if digest != hashlib.sha256(canonical(document)).hexdigest():
                raise ValueError("Manifest digest mismatch")
        return document

    def create(self, state):
        if self.main().exists():
            raise ProjectError("Project exists")
        self.state, self.revision = state, 0
        self.save_manifest()

    def save_manifest(self):
        data, temp = self.encode(), self.folder / "project.tmp"
        with temp.open("wb", buffering=0) as handle:
            self.files.write(handle, data, "manifest-write")
            self.files.sync(handle, "manifest-sync")
        old = self.base
        if self.main().exists():
            self.files.replace(self.main(), self.previous(), "keep-previous")
        self.files.replace(temp, self.main(), "publish")
        if self.log:
            self.log.close()
            self.log = None
        self.base, self.chain, self.valid = self.revision, 0, 0
        for path in self.folder.glob("journal-*.log"):
            if int(path.stem.split("-")[1]) not in (old, self.revision):
                self.files.unlink(path, "drop-journal")

    def compact(self):
        self.save_manifest()

    def commit(self, command):
        trial = {"clips": [dict(c) for c in self.state["clips"][command["pair"]*2:command["pair"]*2+2]]}
        apply(trial, {"pair": 0, "delta": command["delta"]})
        payload = canonical({"rev": self.revision + 1, **command})
        chain = zlib.crc32(payload, self.chain)
        line = payload + b" " + str(chain).encode() + b"\n"
        if self.log is None:
            path = self.journal(self.base)
            self.log = path.open("r+b" if path.exists() else "x+b", buffering=0)
        # Discard any torn tail from an earlier failure before appending.
        self.log.seek(self.valid)
        self.log.truncate()
        self.files.write(self.log, line, "journal-write")
        self.files.sync(self.log, "journal-sync")
        self.valid += len(line)
        self.chain = chain
        self.revision += 1
        apply(self.state, command)

    def replay(self, base):
        """Apply the valid prefix. Report whether bytes after it look committed."""
        path, chain, offset = self.journal(base), 0, 0
        if not path.exists():
            return False
        data = path.read_bytes()
        while offset < len(data):
            end = data.find(b"\n", offset)
            try:
                if end < 0:
                    raise ValueError("torn")
                payload, crc = data[offset:end].rsplit(b" ", 1)
                following = zlib.crc32(payload, chain)
                record = json.loads(payload)
                if following != int(crc) or record["rev"] != self.revision + 1:
                    raise ValueError("checksum")
                apply(self.state, record)
            except (ValueError, KeyError, TypeError, ProjectError):
                damaged = end >= 0
                self.report.append("damaged-journal" if damaged else "torn-tail")
                self.valid, self.chain = offset, chain
                return damaged
            self.revision += 1
            chain, offset = following, end + 1
        self.valid, self.chain = offset, chain
        return False

    def open(self):
        failures = []
        for path in (self.main(), self.previous()):
            try:
                document = self.read_manifest(path)
            except (OSError, ValueError, AttributeError, TypeError) as error:
                failures.append(f"{path.name}: {type(error).__name__}")
                continue
            self.state, steps = migrate(document)
            self.report += steps
            self.revision = document.get("revision", 0)
            if path != self.main():
                self.report.append("previous-generation")
            damaged = False
            while not damaged:
                self.base = self.revision
                damaged = self.replay(self.base)
                # A later generation continues from this revision.
                if damaged or self.revision == self.base or not self.journal(self.revision).exists():
                    break
            self.readonly = damaged or bool(steps)
            return self
        raise ProjectError("No valid generation. " + ", ".join(failures))

    def close(self):
        if self.log:
            self.log.close()
            self.log = None


class SqliteStore:
    def __init__(self, folder):
        self.folder, self.report = Path(folder), []

    def path(self):
        return self.folder / "project.db"

    def connect(self):
        self.db = sqlite3.connect(self.path(), isolation_level=None)
        self.db.execute("PRAGMA journal_mode=WAL")
        self.db.execute("PRAGMA synchronous=FULL")

    def create(self, state):
        self.connect()
        self.db.execute("BEGIN IMMEDIATE")
        self.db.execute(f"PRAGMA user_version={SCHEMA}")
        self.db.execute("CREATE TABLE document(id INTEGER PRIMARY KEY CHECK(id=0), revision INTEGER, body TEXT)")
        self.db.execute('CREATE TABLE clip(id INTEGER PRIMARY KEY,"group",track,start,length,"offset",media)')
        rest = {k: v for k, v in state.items() if k != "clips"}
        self.db.execute("INSERT INTO document VALUES(0,0,?)", (canonical(rest).decode(),))
        self.db.executemany("INSERT INTO clip VALUES(:id,:group,:track,:start,:length,:offset,:media)", state["clips"])
        self.db.execute("COMMIT")
        self.state, self.revision = state, 0

    def commit(self, command, stop=None):
        first = command["pair"] * 2
        self.db.execute("BEGIN IMMEDIATE")
        try:
            for i in (first, first + 1):
                self.db.execute('UPDATE clip SET "offset"="offset"+? WHERE id=?', (command["delta"], i))
                if stop == "partial":
                    raise Crash("partial")
            self.db.execute("UPDATE document SET revision=revision+1")
            if stop == "before-commit":
                raise Crash("before-commit")
            self.db.execute("COMMIT")
        except sqlite3.Error:
            if self.db.in_transaction:
                self.db.execute("ROLLBACK")
            raise
        self.revision += 1
        apply(self.state, command)

    def open(self):
        if not self.path().exists():
            raise ProjectError("Missing database")
        try:
            self.connect()
            schema = self.db.execute("PRAGMA user_version").fetchone()[0]
            if schema > SCHEMA:
                raise ProjectError("Newer schema")
            if self.db.execute("PRAGMA integrity_check").fetchone()[0] != "ok":
                raise ProjectError("Integrity check failed")
            self.revision, body = self.db.execute("SELECT revision,body FROM document").fetchone()
            keys = ("id", "group", "track", "start", "length", "offset", "media")
            self.state = json.loads(body)
            self.state["clips"] = [dict(zip(keys, row)) for row in self.db.execute("SELECT * FROM clip ORDER BY id")]
        except (sqlite3.Error, ValueError, TypeError, UnicodeError) as error:
            self.close()
            raise ProjectError(f"Unreadable database: {type(error).__name__}") from error
        except ProjectError:
            self.close()
            raise
        return self

    def compact(self):
        self.db.execute("PRAGMA wal_checkpoint(TRUNCATE)")

    def close(self):
        self.db.close()


def expected(count, revisions):
    state = sample(count)
    history = [semantic(state)]
    for revision in range(1, revisions + 1):
        apply(state, command_for(revision, count))
        history.append(semantic(state))
    return history


def need(condition, message):
    if not condition:
        raise AssertionError(message)


def session(store, count, commits, compact_at):
    """Return durable revisions as the caller could have observed them."""
    store.create(sample(count))
    yield 0
    for revision in range(1, commits + 1):
        store.commit(command_for(revision, count))
        yield revision
        if revision in compact_at:
            store.compact()


def interrupted_writes(folder):
    count, commits, compact_at = 40, 12, (4, 9)
    history = expected(count, commits)
    probe = Files()
    root = folder / "probe"
    root.mkdir()
    store = JournalStore(root, probe)
    list(session(store, count, commits, compact_at))
    store.close()
    kinds = {}
    for stop in range(probe.steps):
        root = folder / f"stop-{stop}"
        root.mkdir()
        store, durable = JournalStore(root, Files(stop=stop)), None
        try:
            for durable in session(store, count, commits, compact_at):
                pass
            raise AssertionError("Did not stop")
        except Crash as crash:
            kinds[str(crash)] = kinds.get(str(crash), 0) + 1
        store.close()
        if durable is None and not (root / "project.json").exists():
            continue  # creation never completed and nothing was acknowledged
        again = JournalStore(root).open()
        # A complete record whose sync did not return may legitimately survive.
        need(again.revision in (durable or 0, (durable or 0) + 1), f"Lost acknowledged revision at {stop}")
        need(semantic(again.state) == history[again.revision], f"Wrong state at {stop}")
        again.commit(command_for(again.revision + 1, count))
        again.close()
        final = JournalStore(root).open()
        need(semantic(final.state) == history[final.revision] if final.revision < len(history) else True, "Bad append")
    return {"boundaries": probe.steps, "stops": kinds}


def full_disk(folder):
    count, commits, compact_at = 40, 12, (4, 9)
    history = expected(count, commits)
    probe = Files()
    root = folder / "full-probe"
    root.mkdir()
    store = JournalStore(root, probe)
    list(session(store, count, commits, compact_at))
    store.close()
    survived = 0
    for full in range(4, probe.steps):  # after creation
        root = folder / f"full-{full}"
        root.mkdir()
        store = JournalStore(root, Files(full=full))
        store.create(sample(count))
        failures = 0
        while store.revision < commits:
            before = semantic(store.state), store.revision
            try:
                store.commit(command_for(store.revision + 1, count))
            except OSError:
                failures += 1
                need(before == (semantic(store.state), store.revision), "Session changed on failure")
                other = JournalStore(root).open()
                need(other.revision in (store.revision, store.revision + 1), "Disk diverged on failure")
                continue
            if store.revision in compact_at:
                before = semantic(store.state)
                try:
                    store.compact()
                except OSError:
                    failures += 1
                    need(before == semantic(store.state), "Compaction changed the session")
                    other = JournalStore(root).open()
                    need(semantic(other.state) == before, "Compaction lost the project")
                    store.compact()
        store.close()
        again = JournalStore(root).open()
        need(again.revision == commits and semantic(again.state) == history[commits], "Retry did not converge")
        survived += failures
    # SQLite reports a full database through its page limit.
    root = folder / "full-sqlite"
    root.mkdir()
    db = SqliteStore(root)
    db.create(sample(count))
    db.db.execute("CREATE TABLE filler(x)")
    db.db.execute(f"PRAGMA max_page_count={db.db.execute('PRAGMA page_count').fetchone()[0]}")
    before = semantic(db.state)
    try:
        db.db.execute("INSERT INTO filler VALUES(zeroblob(100000))")
        raise AssertionError("Expected a full database")
    except sqlite3.OperationalError as error:
        need("full" in str(error), "Unexpected SQLite failure")
    db.close()
    need(semantic(SqliteStore(root).open().state) == before, "SQLite lost data when full")
    return {"journal_failures_survived": survived, "sqlite_full_reported": True}


def truncation(folder):
    """Reopen after a tail of any length is missing."""
    count, commits = 40, 10
    history = expected(count, commits)
    result = {}
    for kind, name in ((JournalStore, "journal-0.log"), (SqliteStore, "project.db-wal")):
        root = folder / f"cut-{kind.__name__}"
        root.mkdir()
        store = kind(root)
        for _ in session(store, count, commits, ()):
            pass
        # Copy while open: SQLite folds its WAL into the database on close.
        live = folder / f"cut-{kind.__name__}-live"
        shutil.copytree(root, live)
        store.close()
        data = (live / name).read_bytes()
        offsets = range(len(data) + 1) if kind is JournalStore else range(0, len(data) + 1, 997)
        reached, checked, unreadable = set(), 0, 0
        for cut in offsets:
            trial = folder / "trial"
            shutil.rmtree(trial, ignore_errors=True)
            shutil.copytree(live, trial, ignore=shutil.ignore_patterns("*-shm"))
            (trial / name).write_bytes(data[:cut])
            checked += 1
            try:
                again = kind(trial).open()
            except ProjectError:
                unreadable += 1  # the WAL holds the schema until its first checkpoint
                continue
            need(semantic(again.state) == history[again.revision], "Truncation produced a mixed state")
            reached.add(again.revision)
            again.close()
        result[kind.__name__] = dict(cuts=checked, revisions=sorted(reached), unreadable=unreadable)
    return result


def corruption(folder):
    """Flip one byte in each project file and classify what open() returns."""
    count, commits = 400, 10
    history = expected(count, commits)
    result = {}
    for kind in (JournalStore, SqliteStore):
        root = folder / f"flip-{kind.__name__}"
        root.mkdir()
        store = kind(root)
        for _ in session(store, count, commits, (5,)):
            pass
        store.close()
        seeds = random.Random(3)
        tally = {}
        for name in sorted(p.name for p in root.iterdir() if p.is_file()):
            original = (root / name).read_bytes()
            for _ in range(150):
                trial = folder / "trial"
                shutil.rmtree(trial, ignore_errors=True)
                shutil.copytree(root, trial)
                data = bytearray(original)
                data[seeds.randrange(len(data))] ^= 1 << seeds.randrange(8)
                (trial / name).write_bytes(data)
                before = {p.name: p.read_bytes() for p in trial.iterdir()} if kind is JournalStore else {}
                try:
                    again = kind(trial).open()
                    if again.revision == commits and semantic(again.state) == history[commits]:
                        verdict = "intact" if not again.report else "recovered-all"
                    elif again.report and semantic(again.state) == history[again.revision]:
                        verdict = "reported-prefix"
                    else:
                        verdict = "SILENT-WRONG"
                    again.close()
                except ProjectError:
                    verdict = "refused"
                if before:
                    need(before == {p.name: p.read_bytes() for p in trial.iterdir()}, "Opening modified the project")
                tally.setdefault(name, {}).setdefault(verdict, 0)
                tally[name][verdict] += 1
        result[kind.__name__] = tally
    need(not any("SILENT-WRONG" in v for v in result["JournalStore"].values()), "Journal accepted wrong data")
    return result


def versions(folder):
    current = sample(40)
    v0 = copy.deepcopy(current)
    del v0["markers"], v0["effects"]
    for clip in v0["clips"]:
        del clip["group"]
        for key in ("start", "length", "offset"):
            clip[key] /= 30
    v1 = {k: v for k, v in copy.deepcopy(current).items() if k not in ("markers", "effects")}
    bare = {**copy.deepcopy(current), "markers": [], "effects": []}
    for schema, document in ((0, {"schema": 0, "fps": 30, "state": v0}), (1, {"schema": 1, "state": v1})):
        root = folder / f"v{schema}"
        root.mkdir()
        raw = json.dumps(document).encode()
        (root / "project.json").write_bytes(raw)
        store = JournalStore(root).open()
        need(semantic(store.state) == semantic(bare) and store.readonly, f"v{schema} migration")
        need((root / "project.json").read_bytes() == raw and len(list(root.iterdir())) == 1, "Migration touched source")
        target = folder / f"v{schema}-saved"
        target.mkdir()
        copy_ = JournalStore(target)
        copy_.create(store.state)
        need(semantic(JournalStore(target).open().state) == semantic(bare), "Migrated copy")
    # A session stays usable after refusing a future file.
    active = folder / "active"
    active.mkdir()
    session_ = JournalStore(active)
    session_.create(sample(40))
    session_.commit(command_for(1, 40))
    before = semantic(session_.state)
    for name, raw in (("future", json.dumps({"schema": 3, "state": {}}).encode()), ("text", b"not json"),
                      ("empty", b""), ("list", b"[]"), ("type", b'{"schema":"2"}')):
        root = folder / name
        root.mkdir()
        (root / "project.json").write_bytes(raw)
        try:
            JournalStore(root).open()
            raise AssertionError(f"{name} accepted")
        except ProjectError:
            pass
        need((root / "project.json").read_bytes() == raw, "Refusal touched source")
    session_.commit(command_for(2, 40))
    need(semantic(session_.state) != before, "Active session stopped")
    session_.close()
    reopened = JournalStore(active).open()
    need(reopened.state["effects"] == current["effects"], "Unknown effect payload changed")
    return {"migrated": [0, 1], "refused": 5}


def relink(folder):
    root = folder / "relink"
    (root / "media").mkdir(parents=True)
    (root / "media" / "a.bin").write_bytes(b"camera")
    store = JournalStore(root)
    store.create(sample(40))
    before = semantic(store.state)

    def status(state):
        item = state["media"][0]
        path = root / item["path"]
        if not path.exists():
            return "offline"
        return "online" if hashlib.sha256(path.read_bytes()).hexdigest() == item["sha256"] else "changed"
    need(status(store.state) == "online", "Media not found")
    (root / "moved").mkdir()
    os.replace(root / "media" / "a.bin", root / "moved" / "a.bin")
    again = JournalStore(root).open()
    need(status(again.state) == "offline" and semantic(again.state) == before, "Offline media changed the edit")
    (root / "media" / "a.bin").write_bytes(b"other!")
    need(status(again.state) == "changed", "Replaced media accepted")
    again.state["media"][0]["path"] = "moved/a.bin"
    again.compact()
    final = JournalStore(root).open()
    need(status(final.state) == "online" and semantic(final.state) == before, "Relink changed the edit")
    return {"states": ["online", "offline", "changed", "relinked"]}


def killed(folder, kind, rounds=12):
    """Terminate a real writer at arbitrary times and check acknowledged work."""
    seeds, reached = random.Random(11), []
    for index in range(rounds):
        root = folder / f"kill-{kind}-{index}"
        root.mkdir()
        child = subprocess.Popen([sys.executable, "-B", __file__, "--child", kind, str(root)],
                                 stdout=subprocess.PIPE, text=True)
        child.stdout.readline()
        time.sleep(seeds.uniform(.02, .4))
        child.kill()
        acknowledged = [int(line) for line in child.stdout.read().split("\n") if line.strip().isdigit()]
        child.wait()
        last = max(acknowledged, default=0)
        store = (JournalStore if kind == "journal" else SqliteStore)(root).open()
        need(last <= store.revision <= last + 1, f"{kind} lost revision {last}, found {store.revision}")
        state = sample(400)
        for revision in range(1, store.revision + 1):
            apply(state, command_for(revision, 400))
        need(semantic(state) == semantic(store.state), "Mixed state after termination")
        store.close()
        reached.append(store.revision)
    return reached


def child(kind, root):
    store = (JournalStore if kind == "journal" else SqliteStore)(root)
    store.create(sample(400))
    print("ready", flush=True)
    for revision in range(1, 100000):
        store.commit(command_for(revision, 400))
        # The parent may read a truncated last line. It counts digits only.
        sys.stdout.write(f"{revision}\n")
        sys.stdout.flush()
        if revision % 25 == 0:
            store.compact()


def cost(folder, count=10000, commits=100, rounds=7):
    rows = {}
    history = expected(count, commits)[-1]
    for index in range(rounds + 1):
        order = [JournalStore, SqliteStore][::-1 if index % 2 else 1]
        for kind in order:
            root = folder / f"cost-{kind.__name__}-{index}"
            root.mkdir()
            store = kind(root)
            store.create(sample(count))
            saves = []
            for revision in range(1, commits + 1):
                start = time.perf_counter_ns()
                store.commit(command_for(revision, count))
                saves.append((time.perf_counter_ns() - start) / 1e6)
            start = time.perf_counter_ns()
            store.compact()
            compact = (time.perf_counter_ns() - start) / 1e6
            store.close()
            start = time.perf_counter_ns()
            again = kind(root).open()
            opened = (time.perf_counter_ns() - start) / 1e6
            need(semantic(again.state) == history, "Cost run mismatch")
            again.close()
            if index:
                row = rows.setdefault(kind.__name__, {"commit": [], "compact": [], "open": [], "bytes": []})
                row["commit"] += saves
                row["compact"].append(compact)
                row["open"].append(opened)
                row["bytes"].append(sum(p.stat().st_size for p in root.iterdir()))
    result = {}
    for kind, row in rows.items():
        ordered = sorted(row["commit"])
        result[kind] = dict(commit_ms_p50=statistics.median(ordered), commit_ms_p95=ordered[int(len(ordered)*.95)-1],
                            compact_ms=statistics.median(row["compact"]), open_ms=statistics.median(row["open"]),
                            bytes=int(statistics.median(row["bytes"])))
    return result


def main():
    if not __debug__:
        raise SystemExit("Run without -O")
    OUT.mkdir(parents=True, exist_ok=True)
    results = {"sqlite": sqlite3.sqlite_version, "python": sys.version.split()[0]}
    with tempfile.TemporaryDirectory(dir=OUT, ignore_cleanup_errors=True) as folder:
        folder = Path(folder)
        for test in (interrupted_writes, full_disk, truncation, corruption, versions, relink):
            results[test.__name__] = test(folder)
            print(test.__name__, json.dumps(results[test.__name__]), flush=True)
        results["killed"] = {kind: killed(folder, kind) for kind in ("journal", "sqlite")}
        print("killed", json.dumps(results["killed"]), flush=True)
        results["cost"] = cost(folder)
        print("cost", json.dumps(results["cost"], indent=1), flush=True)
    (OUT / "results.json").write_text(json.dumps(results, indent=1), encoding="utf-8")
    print("verdict=pass")


if __name__ == "__main__":
    if sys.argv[1:2] == ["--child"]:
        child(*sys.argv[2:])
    else:
        main()
