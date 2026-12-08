"""Exercise the application's normal logger in a separate process and check actual destinations."""
import json
import os
import re
import shutil
import socket
import struct
import sys
import time
from pathlib import Path

from regression_platform import SUFFIX, WINDOWS
from . import ports
from .config import replace, shift_ports
from .procs import Context, REPO, cleanup_owned, regression_directory


LEVELS = ("debug", "info", "warning", "error")


def markers(text):
    return re.findall(r"test-log-level (\d+|alias|raw-info)(?=\r?$)", text, re.MULTILINE)


def check_stream(text, debug):
    warning = "test-log-stream 002a/source-23/custom\n"
    assert text.count(warning) == 1 and warning + "\n" not in text, "stream formatting or duplicate record"
    assert text.count("test-log-stream debug custom\n") == int(debug)
    assert text.count("test-log-bytes a\x00b\n") == 1
    for line in ("test-log-percent 100% %% %s", "test-log-source 17", "test-log-printf value 17 %"):
        assert text.count(line + "\n") == 1, line
    assert "test-log-abandoned" not in text


def run_log_output(args):
    from .cases import get_case
    with regression_directory(prefix=f"oi-regression-p{ports.PORT_OFFSET}-log-output-") as root:
        ctx = Context(args, get_case("log-output"), Path(root))
        ctx.claim()
        ctx.prepare_paths()
        for name in ("ipcclient", "logd"):
            shutil.copy2(args.bin_dir / (name + SUFFIX), ctx.work / (name + SUFFIX))
        client_config = shift_ports((REPO / "deploy/config/ipcclient.toml").read_text(encoding="utf-8-sig"))
        server_config = shift_ports((REPO / "deploy/config/logd.toml").read_text(encoding="utf-8-sig"))
        client = ctx.work / ("ipcclient" + SUFFIX)

        def start_client(settings, name, probe="--test-log-output"):
            config = ctx.cfg / "ipcclient.toml"
            config.write_text(client_config + "\n[Log]\n" + settings, encoding="utf-8")
            return ctx.start(name, [str(client), probe])

        def finish(proc, output):
            ctx.stop(proc)
            assert proc.wait(timeout=10) == 0, output.read_text(errors="replace")

        def check_local(name, settings, folder, expected):
            file = folder / "local.log.txt"
            previous = file.read_bytes() if file.exists() else b""
            proc, output = start_client('mode = "local"\n' + settings, name)
            ctx.ready(proc, output, "log level sample accepted")
            finish(proc, output)
            assert not markers(output.read_text(errors="replace")), output.read_text(errors="replace")
            data = file.read_bytes()
            assert data.startswith(previous), file
            text = data[len(previous):].decode()
            assert markers(text) == expected, text
            check_stream(text, "0" in expected)
            assert f"log stream formats={2 if '0' in expected else 1}" in output.read_text(errors="replace")
            for level in LEVELS:
                if str(LEVELS.index(level)) in expected:
                    assert f"[{level}] ipcclient-1:test-log-level {LEVELS.index(level)}" in text, text
            assert list(folder.glob("*.log.txt")) == [file], list(folder.glob("*.log.txt"))

        def check_remote(name, sender, receiver):
            directory = ctx.logs / name
            config = server_config.replace("[Log]", f'[Log]\nmin_level = "{receiver}"')
            config = replace(config, "root_path", json.dumps(directory.as_posix()))
            (ctx.cfg / "logd.toml").write_text(config, encoding="utf-8")
            ctx.start_logd()
            # Frames from the previous release carried 0/1 for TRACE/DEBUG and 2..4 for higher levels.
            with socket.create_connection(("127.0.0.1", ports.LOGD_PORT), timeout=5) as peer:
                for wire_level in range(5):
                    line = f"legacy-log-level {wire_level}\n".encode()
                    body = struct.pack("<QIIiII", 0, 0, 4, wire_level, 1, len(line)) + line
                    peer.sendall(struct.pack("<iI", -1001, len(body)) + body)
            def error_bytes():
                return sum(p.stat().st_size for p in directory.glob("error_*.log.txt"))
            before = error_bytes()
            proc, output = start_client(f'min_level = "{sender}"\n', name)
            ctx.ready(proc, output, "log level sample accepted")
            deadline = time.monotonic() + 12
            effective = max(LEVELS.index(sender), LEVELS.index(receiver))
            # Windows can deny a second open of the live log. Wait for the final 8 KiB marker,
            # then close sender and receiver before checking the actual records in all four files.
            while error_bytes() < before + 8192:
                if time.monotonic() >= deadline or ctx.logd.poll() is not None:
                    raise AssertionError(f"{name}: remote warning and error did not reach their files")
                time.sleep(0.05)
            finish(proc, output)
            finish(ctx.logd, ctx.logpath)
            expected_stdout = [str(i) for i in range(LEVELS.index(sender), len(LEVELS))]
            if sender == "debug":
                expected_stdout.append("alias")
            assert markers(output.read_text(errors="replace")) == expected_stdout
            assert f"log stream formats={2 if sender == 'debug' else 1}" in output.read_text(errors="replace")
            files = sorted(directory.glob("*.log.txt"))
            assert files and all(p.name.split("_")[0] in LEVELS for p in files), files
            barrier = "test-log-barrier " + "B" * 8192
            assert sum(p.read_text(errors="replace").count(barrier) for p in files) == 1
            received = "".join(p.read_text(errors="replace") for p in files)
            assert "test-log-before-init" not in received and "test-log-override" not in received
            assert received.count("test-log-restored\n") == 1
            check_stream(received, effective == 0)
            for i, level in enumerate(LEVELS):
                observed = [mark for path in sorted(directory.glob(f"{level}_*.log.txt"))
                            for mark in markers(path.read_text(errors="replace"))]
                expected = [str(i)] if i >= effective else []
                if effective == 0 and level == "debug":
                    expected.append("alias")
                if effective <= 1 and level == "info":
                    expected.append("raw-info")
                assert observed == expected, (level, observed)
                historical = [int(mark) for path in sorted(directory.glob(f"{level}_*.log.txt"))
                              for mark in re.findall(r"legacy-log-level (\d+)$", path.read_text(errors="replace"), re.MULTILINE)]
                expected_wire = [0, 1] if level == "debug" else [i + 1]
                assert historical == (expected_wire if i >= LEVELS.index(receiver) else []), (level, historical)

        allowed = []
        try:
            check_local("default-dir", "", ctx.work, ["0", "1", "2", "3", "alias", "raw-info"])
            check_local("trace-alias", 'min_level = "TRACE"', ctx.work, ["0", "1", "2", "3", "alias", "raw-info"])
            folder = ctx.root / "custom" / "nested"
            settings = 'min_level = "WARNING"\nroot_path = ' + json.dumps(folder.as_posix())
            for name in ("warning", "append"):
                check_local(name, settings, folder, ["2", "3"])
            for name, settings, reason in (
                ("bad-level", 'min_level = "invalid"', "invalid Log.min_level"),
                ("bad-dir", "root_path = " + json.dumps((ctx.work / "local.log.txt").as_posix()), "MakeDirs failed"),
            ):
                proc, output = start_client('mode = "local"\n' + settings, name)
                allowed.append(proc)
                assert proc.wait(timeout=10) != 0 and reason in output.read_text(errors="replace"), name
            if not WINDOWS:
                folder = ctx.root / "slow"
                folder.mkdir()
                fifo = folder / "local.log.txt"
                os.mkfifo(fifo)
                reader = os.open(fifo, os.O_RDONLY | os.O_NONBLOCK)
                try:
                    settings = f'mode = "local"\nmin_level = "warning"\nmax_pending_bytes = {3 * 1024 * 1024}\n'
                    proc, output = start_client(settings + "root_path = " + json.dumps(folder.as_posix()),
                                                "bounded-local", "--test-log-backpressure")
                    # Keep the writer blocked on the 2 MiB first record until the producer reports the full queue.
                    ctx.ready(proc, output, "log pressure first=0 second=")
                    mark = output.read_text(errors="replace")
                    assert re.search(r"log pressure first=0 second=-\d+ filtered=0", mark), mark
                    ctx.stop(proc)
                    body = bytearray()
                    deadline = time.monotonic() + 15
                    while time.monotonic() < deadline:
                        try:
                            data = os.read(reader, 65536)
                        except BlockingIOError:
                            time.sleep(0.002)
                            continue
                        if not data:
                            break
                        body.extend(data)
                    assert proc.wait(timeout=5) == 0
                    assert body.endswith(b"test-log-first " + b"X" * (2 * 1024 * 1024) + b"\n")
                    assert b"test-log-second" not in body and b"test-log-filtered" not in body
                finally:
                    os.close(reader)
                folder = ctx.root / "full"
                folder.mkdir()
                (folder / "local.log.txt").symlink_to("/dev/full")
                proc, output = start_client('mode = "local"\nroot_path = ' + json.dumps(folder.as_posix()), "disk-full-local")
                allowed.append(proc)
                deadline = time.monotonic() + 10
                while "local log write failed" not in output.read_text(errors="replace"):
                    assert time.monotonic() < deadline, output.read_text(errors="replace")
                    time.sleep(0.05)
                ctx.stop(proc)
                assert proc.wait(timeout=10) != 0, "disk error lost on shutdown"
            check_remote("sender-filter", "warning", "debug")
            check_remote("receiver-filter", "debug", "warning")
            check_remote("all-levels", "debug", "debug")
            print("log-output PASS: local append, default directory, level order, sender and receiver files", flush=True)
        finally:
            cleanup_owned(ctx.procs, ctx.handles, ctx.root, args, "log-output", primary=sys.exc_info()[1],
                          allow_nonzero=allowed)
