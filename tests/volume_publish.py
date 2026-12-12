"""A failed publication must not leave a partial loose volume set behind.

Both split creators publish file by file: plain split ascending from .001 and
archive creation descending from the last volume. A concurrent name collision
half way leaves the already published parts in the user's directory unless the
worker removes exactly the files it published. It must never remove the foreign
file that caused the collision.
"""
import json, os, subprocess, sys, tempfile, threading, time
from pathlib import Path

worker = Path(sys.argv[1]).resolve()
MIB = 1 << 20


def request(req, conflict_name, timeout=180):
    """Run the worker and create conflict_name inside dest once staging starts."""
    dest = Path(req["dest"])
    stop = threading.Event()
    created = []

    def watcher():
        deadline = time.monotonic() + 60
        while time.monotonic() < deadline and not stop.is_set():
            staging = [p for p in dest.iterdir() if p.name.startswith(".7zip-")]
            if staging:
                (dest / conflict_name).write_bytes(b"foreign")
                created.append(conflict_name)
                return
            time.sleep(0.002)

    thread = threading.Thread(target=watcher, daemon=True)
    thread.start()
    try:
        proc = subprocess.run([worker], input=json.dumps(req) + "\n",
                              capture_output=True, text=True, timeout=timeout)
    finally:
        stop.set()
        thread.join(5)
    assert created == [conflict_name], "watcher never saw the staging directory"
    result = json.loads(proc.stdout.splitlines()[-1])
    return proc.returncode, result, dest


def volumes(dest, stem):
    return sorted(p.name for p in dest.iterdir() if p.name.startswith(stem + "."))


def new_source(root, name="payload.bin", random=False):
    path = root / name
    block = bytes(range(256)) * 4096
    with path.open("wb") as f:
        for _ in range(64):         # 64 MiB
            f.write(os.urandom(len(block)) if random else block)
    return path


with tempfile.TemporaryDirectory(dir=".") as work:
    root = Path(work).resolve()
    source = new_source(root)

    # 1. Plain split: ascending publication, collision at volume 33.
    dest = root / "split-out"
    dest.mkdir()
    (dest / "keep.txt").write_bytes(b"unrelated")
    code, result, _ = request({"op": "split", "paths": [str(source)], "dest": str(dest),
                               "bytes": MIB}, "payload.bin.033")
    assert code == 1 and result.get("error") == "occupied", (code, result)
    assert (dest / "payload.bin.033").read_bytes() == b"foreign", "foreign file was modified"
    assert (dest / "keep.txt").read_bytes() == b"unrelated", "unrelated file was removed"
    left = volumes(dest, "payload.bin")
    assert left == ["payload.bin.033"], "partial split set left behind: %d files" % len(left)
    print("SPLIT ROLLBACK OK", flush=True)

    # 2. Archive creation with volumes: descending publication, collision in the middle.
    # Its second name check normally rejects the foreign volume before publishing,
    # so this path must leave nothing behind as well.
    source = new_source(root, "random.bin", random=True)
    dest = root / "add-out"
    dest.mkdir()
    (dest / "keep.txt").write_bytes(b"unrelated")
    code, result, _ = request({"op": "add", "paths": [str(source)], "dest": str(dest),
                               "name": "bundle.7z", "volume": MIB, "level": 1,
                               "compression": "lzma2"}, "bundle.7z.033")
    assert code == 1 and result.get("error") == "occupied", (code, result)
    assert (dest / "bundle.7z.033").read_bytes() == b"foreign", "foreign file was modified"
    assert (dest / "keep.txt").read_bytes() == b"unrelated", "unrelated file was removed"
    left = volumes(dest, "bundle.7z")
    assert left == ["bundle.7z.033"], "partial volume set left behind: %d files" % len(left)
    print("ADD ROLLBACK OK", flush=True)