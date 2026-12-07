"""End-to-end HTTP handlers with real RPC and Redis dependencies."""
import http.client
import http.server
import json
from pathlib import Path
import re
import shutil
import socket
import struct
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from regression_platform import SUFFIX, WINDOWS, launch, WslRedis
from test_process_owner import record_process, write_owner
from . import ports
from .web_socket import check_websocket
from .test_websocket_queue import check_websocket_queues
from .config import replace, shift_ports
from .probes import EnvironmentBlocked
from .procs import REPO, cleanup_owned, copy_runtime_libraries, regression_directory
from registry_replacement_check import redis_command
from registry_fault_proxy import read_resp


def check_late_grant(port):
    # Observe SET and compensating DEL on the fixture Redis after HTTP already timed out.
    channel = b"__keyspace@0__:oi:test:late-grant"
    redis_command(ports.REDIS_PORT, b"CONFIG", b"SET", b"notify-keyspace-events", b"K$g")
    with socket.create_connection(("127.0.0.1", ports.REDIS_PORT), timeout=8) as observer:
        observer.sendall(b"SUBSCRIBE " + channel + b"\r\n")
        with observer.makefile("rb") as events:
            assert read_resp(events)[1][:2] == [b"subscribe", channel]
            redis_command(ports.REDIS_PORT, b"CLIENT", b"PAUSE", b"8000", b"WRITE")
            conn = http.client.HTTPConnection("127.0.0.1", port, timeout=3)
            try:
                conn.request("POST", "/test-late-grant")
                reply = conn.getresponse()
                assert (reply.status, reply.read()) == (200, b"-2")
            finally:
                conn.close()
                redis_command(ports.REDIS_PORT, b"CLIENT", b"UNPAUSE")
            assert read_resp(events)[1] == [b"message", channel, b"set"]
            event = read_resp(events)[1]
            if event == [b"message", channel, b"expire"]:
                event = read_resp(events)[1]
            assert event == [b"message", channel, b"del"], event
    assert redis_command(ports.REDIS_PORT, b"GET", b"oi:test:late-grant") is None
    print("web timed-out Redis lock late grant and conditional delete PASS", flush=True)


def check_capped_lease(first, second, entered):
    key = b"oi:test:capped"
    def call(port, path):
        conn = http.client.HTTPConnection("127.0.0.1", port, timeout=75)
        try:
            conn.request("POST", path)
            response = conn.getresponse()
            return response.status, response.read(), time.monotonic()
        finally:
            conn.close()

    def sample():
        # Use one Redis command so the server clock and remaining TTL describe the same instant.
        script = (b"local t=redis.call('TIME'); return {t[1]*1000+math.floor(t[2]/1000),"
                  b"redis.call('PTTL',KEYS[1])}")
        return tuple(map(int, redis_command(ports.REDIS_PORT, b"EVAL", script, b"1", key)))

    with ThreadPoolExecutor(max_workers=2) as pool:
        before, empty = sample()
        assert empty == -2
        start = time.monotonic()
        owner = pool.submit(call, first, "/test-hold-capped")
        entered()
        granted, ttl = sample()
        assert 0 < ttl <= 10000, ttl
        first_expiry = granted + ttl
        assert before + 10000 - 2 <= first_expiry <= granted + 10000 + 2
        waiter = pool.submit(call, second, "/test-wait-capped")
        expiries = {first_expiry}
        while time.monotonic() - start < 6:
            time.sleep(0.15)
            now, ttl = sample()
            assert 0 < ttl <= 10000 and not waiter.done(), (ttl, expiries)
            # Small clock rounding differences do not count as a renewal.
            if now + ttl > max(expiries) + 100:
                expiries.add(now + ttl)
        assert len(expiries) >= 5, expiries

        # The expiry in Redis must stop moving even while the holder keeps running its timers.
        hard_deadline = None
        for elapsed in (24, 27):
            time.sleep(max(0, start + elapsed - time.monotonic()))
            now, ttl = sample()
            assert ttl > 0 and before + 30000 - 2 <= now + ttl <= granted + 30000 + 2, (now, ttl, before, granted)
            if hard_deadline is not None:
                assert abs(now + ttl - hard_deadline) <= 2, (now, ttl, hard_deadline)
            hard_deadline = now + ttl
            assert not waiter.done()
        status, result, handoff = waiter.result(timeout=10)
        assert (status, result) == (200, b"acquired release=0"), (status, result)
        assert 29.99 <= handoff - start <= 35 and not owner.done(), handoff - start
        # A new token stays in Redis through the former owner's wakeup and release.
        assert redis_command(ports.REDIS_PORT, b"SET", key, b"successor", b"NX", b"PX", b"90000") == b"OK"
        status, result, resumed = owner.result(timeout=40)
        assert (status, result) == (200, b"owner resumed"), (status, result)
        assert resumed - start >= 59.99 and redis_command(ports.REDIS_PORT, b"GET", key) == b"successor"
        print(f"web capped lock TTL=10s renew=1s cap=30s wait=60s "
              f"handoff={handoff-start:.3f}s owner_resumed={resumed-start:.3f}s PASS", flush=True)


def check_route_groups(port):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
    def check(path, status, body, scopes, authenticated=False, method="GET", payload=None):
        headers = {"Authorization": "Bearer fixture-a"} if authenticated else {}
        conn.request(method, path, body=payload, headers=headers)
        reply = conn.getresponse()
        assert (reply.status, reply.read()) == (status, body), path
        expected = [name + "-in" for name in scopes] + [name + "-out" for name in reversed(scopes)]
        assert reply.headers.get_all("X-Test-Scope") == expected, (path, reply.headers)
        traces = reply.headers.get_all("X-Trace-Id")
        assert traces and len(traces) == 1 and re.fullmatch("[0-9a-f]{32}", traces[0]), (path, traces)
    try:
        global_scope = ["global"]
        v1 = [*global_scope, "v1", "v1-second"]
        admin = [*v1, "admin"]
        check("/health", 200, b"ok", global_scope)
        check("/v10/absent", 404, b"", global_scope)
        check("/v1", 404, b"", v1)
        check("/v1/?q=1", 404, b"", v1)
        check("/v1/administer", 404, b"", v1)
        check("/v1/admin/who", 401, b"", admin)
        check("/v1/admin/missing", 401, b"", admin)
        check("/v1/admin/missing", 404, b"", admin, authenticated=True)
        check("/v1/admin/who", 200, b"a", [*admin, "route"], authenticated=True)
        check("/v1/admin/profile", 200, b"a", admin, authenticated=True)
        check("/test-stream", 400, b"", global_scope, method="POST", payload=b"x")
        check("/health", 200, b"ok", global_scope)
    finally:
        conn.close()
    print("web global and prefix middleware order, boundaries and auth PASS", flush=True)


def check_callback_context(port, log_path):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
    try:
        for mode, status, body, identity in (
            ("accept", 200, b"account", "account"),
            ("empty", 401, b"", "a"),
            ("reject", 401, b"", "a"),
            ("throw", 500, b"", "a"),
        ):
            conn.request("POST", "/v1/admin/account", body=mode,
                         headers={"Authorization": "Bearer fixture-a"})
            reply = conn.getresponse()
            assert (reply.status, reply.read()) == (status, body), mode
            trace = reply.getheader("X-Trace-Id", "")
            assert re.fullmatch("[0-9a-f]{32}", trace), (mode, trace)
            logs = log_path.read_text(encoding="utf-8", errors="replace")
            elapsed = re.findall(rf"(?m)^fixture trace={trace} status={status} handler_us=(\d+) identity={identity}$", logs)
            # The verifier awaits 30 ms before producing its result.
            assert len(elapsed) == 1 and int(elapsed[0]) >= 20000, (mode, trace, elapsed)
    finally:
        conn.close()
    print("web middleware callback context, identity rollback and elapsed time PASS", flush=True)


def check_middleware(first, second, first_entered, second_entered, first_lost):
    def login(port, identity, body="", path="/test-login"):
        conn = http.client.HTTPConnection("127.0.0.1", port, timeout=15)
        try:
            headers = {"Authorization": "Bearer fixture-" + identity} if identity else {}
            conn.request("POST", path, body=body, headers=headers)
            reply = conn.getresponse()
            trace = reply.getheader("X-Trace-Id", "")
            assert re.fullmatch(r"[0-9a-f]{32}", trace), (reply.status, trace)
            return reply.status, reply.read().decode(), trace
        finally:
            conn.close()

    traces = {}

    def check(result, status, identity=None):
        actual, body, trace = result
        assert actual == status and trace not in traces, result
        traces[trace] = status
        assert body == (identity + ":" + trace if identity else ""), result

    check(login(first, ""), 401)
    check(login(first, "unavailable"), 503)
    with ThreadPoolExecutor(max_workers=2) as executor:
        owner = executor.submit(login, first, "a", "hold-a")
        try:
            first_entered()
            check(login(second, "a"), 409)
            check(login(second, "b", path="/test-login-fixed"), 409)
            check(login(second, "b"), 200, "b")
            key = b"oi:test:login:a"
            token = redis_command(ports.REDIS_PORT, b"GET", key)
            assert token and len(token) == 16
            previous_ttl = int(redis_command(ports.REDIS_PORT, b"PTTL", key))
            renewals = 0
            start = time.monotonic()
            while time.monotonic() - start < 3.3:
                time.sleep(0.08)
                ttl = int(redis_command(ports.REDIS_PORT, b"PTTL", key))
                assert 0 < ttl <= 1500, ttl
                renewals += ttl > previous_ttl
                previous_ttl = ttl
            assert renewals >= 2 and redis_command(ports.REDIS_PORT, b"GET", key) == token, renewals
            check(login(second, "a"), 409)
            # Expire the actual first lease while its handler is still suspended.
            redis_command(ports.REDIS_PORT, b"PEXPIREAT", b"oi:test:login:a", b"1")
            successor = executor.submit(login, second, "a", "hold-b")
            second_entered()
            first_lost()
            redis_command(ports.REDIS_PORT, b"SET", b"oi:test:gate:hold-a", b"1")
            check(owner.result(timeout=10), 200, "a")
            check(login(first, "a"), 409)
        finally:
            for gate in (b"oi:test:gate:hold-a", b"oi:test:gate:hold-b"):
                redis_command(ports.REDIS_PORT, b"SET", gate, b"1")
        check(successor.result(timeout=10), 200, "a")
    check(login(first, "a", "throw"), 500)
    check(login(second, "a"), 200, "a")
    check(login(second, "b", path="/test-login-fixed"), 200, "b")
    return traces


def run_web_coro(args):
    # 独立后端和配置，禁止发现已有注册表；所有请求由真实网络路径完成。
    names = ("ipcserver", "redisserver", "webserver")
    missing = [str(args.bin_dir / (name + SUFFIX)) for name in names
               if not (args.bin_dir / (name + SUFFIX)).is_file()]
    if missing:
        raise EnvironmentBlocked("missing executables: " + ", ".join(missing))
    if args.redis_wsl:
        try:
            check = subprocess.run(["wsl", "-u", args.wsl_user, "--exec", "test", "-x", str(args.redis_binary)],
                                   capture_output=True, timeout=10)
        except (OSError, subprocess.TimeoutExpired) as error:
            raise EnvironmentBlocked("WSL Redis preflight failed: " + str(error)) from error
        if check.returncode:
            raise EnvironmentBlocked("WSL Redis executable unavailable: " + str(args.redis_binary))
    elif not args.redis_binary.is_file():
        raise EnvironmentBlocked("missing Redis executable: " + str(args.redis_binary))
    with regression_directory(prefix="oi-regression-web-coro-p%d-" % ports.PORT_OFFSET) as tmp:
        root = Path(tmp)
        write_owner(root, REPO, ports.PORT_OFFSET)
        work, cfg = root / "bin", root / "config"
        work.mkdir()
        cfg.mkdir()
        copy_runtime_libraries(args.bin_dir, work)
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            web_port = probe.getsockname()[1]
        for name in names:
            shutil.copy2(args.bin_dir / (name + SUFFIX), work / (name + SUFFIX))
            config = shift_ports((REPO / "deploy/config" / (name + ".toml")).read_text(encoding="utf-8-sig"))
            config = re.sub(r"(?ms)^\[Registry\]\s*\n.*?(?=^\[|\Z)", "", config)
            if name == "redisserver":
                config = config.replace('port = "6379"', 'port = "%d"' % ports.REDIS_PORT)
            if name == "webserver":
                config = replace(config, "port", str(web_port))
                config += "\nform_regression = true\nmiddleware_regression = true\n"
                config += "max_send_queue_bytes = 4096\n"
                config += ('\n[WebRpc]\nip = "127.0.0.1"\nport = "%d"\ntype = "tcp"\ndelay_ms = 1200\n'
                           '\n[RedisClient]\nip = "127.0.0.1"\nport = "%d"\ntype = "tcp"\ntimeout_ms = 5000\n' % (ports.IPC_PORT, ports.REDIS_SERVER_PORT))
            (cfg / (name + ".toml")).write_text(config, encoding="utf-8")
        redis_conf = root / "redis.conf"
        redis_conf.write_text('bind 127.0.0.1\nport %d\nsave ""\nappendonly no\nmaxmemory 1536mb\n'
                              'maxmemory-policy allkeys-lru\ndir %s\n' % (ports.REDIS_PORT, str(root) if args.redis_wsl else '..'))
        procs, handles = [], []
        db = None
        def start(name, command=None):
            path = root / (name + ".out")
            handle = path.open("w", encoding="utf-8")
            handles.append(handle)
            if name == "redis" and args.redis_wsl:
                proc = WslRedis(command[0], redis_conf, args.wsl_user, cwd=work, stdout=handle, stderr=subprocess.STDOUT)
            else:
                proc = launch(command or [str(work / (name + SUFFIX))], cwd=work, stdout=handle, stderr=subprocess.STDOUT)
            procs.append(proc)
            record_process(root, proc)
            return proc, path
        def wait_marker(proc, path, marker, count=1):
            deadline = time.monotonic() + 15
            while time.monotonic() < deadline:
                text = path.read_text(encoding="utf-8", errors="replace")
                if proc.poll() is not None:
                    raise RuntimeError("%s exited: %s" % (path.name, text))
                if text.count(marker) >= count:
                    return
                time.sleep(0.02)
            raise RuntimeError("missing %s count=%d: %s" % (marker, count, text))
        def request(text):
            return ("GET /query?text=%s HTTP/1.1\r\nHost: localhost\r\nConnection: keep-alive\r\n\r\n" % text).encode()
        def response(reader, expected):
            status = reader.readline().decode("ascii").strip()
            headers = {}
            while True:
                line = reader.readline()
                if line == b"\r\n":
                    break
                if not line:
                    raise RuntimeError("truncated HTTP headers")
                key, value = line.decode("ascii").split(":", 1)
                headers[key.lower()] = value.strip()
            body = reader.read(int(headers["content-length"]))
            assert status.startswith("HTTP/1.1 200 ") and json.loads(body)["text"] == expected, (status, body, expected)
        try:
            db, dbpath = start("redis", [str(args.redis_binary), str(redis_conf) if args.redis_wsl else "../redis.conf"])
            wait_marker(db, dbpath, "Ready to accept connections")
            redis, redispath = start("redisserver")
            wait_marker(redis, redispath, "redis server listen")
            ipc, ipcpath = start("ipcserver")
            wait_marker(ipc, ipcpath, "ipc server listen")
            web, webpath = start("webserver")
            deadline = time.monotonic() + 15
            while True:
                try:
                    with socket.create_connection(("127.0.0.1", web_port), timeout=0.2):
                        break
                except OSError:
                    if web.poll() is not None or time.monotonic() > deadline:
                        raise RuntimeError(webpath.read_text(encoding="utf-8", errors="replace"))
                    time.sleep(0.05)
            def wait_web_marker(marker):
                wait_marker(web, webpath, marker)
            check_websocket(web_port, wait_web_marker)
            check_websocket_queues(web_port, wait_web_marker)
            with socket.create_connection(("127.0.0.1", web_port), timeout=5) as slow:
                slow.sendall(request("slow"))
                wait_marker(web, webpath, "web rpc begin")
                health = http.client.HTTPConnection("127.0.0.1", web_port, timeout=0.8)
                try:
                    health.request("GET", "/health")
                    res = health.getresponse()
                    assert res.status == 200 and res.read() == b"ok"
                    assert "web handler complete" not in webpath.read_text(encoding="utf-8", errors="replace")
                finally:
                    health.close()
                response(slow.makefile("rb"), "slow")
            with socket.create_connection(("127.0.0.1", web_port), timeout=8) as pipe:
                pipe.sendall(request("first") + request("second"))
                pipe.shutdown(socket.SHUT_WR)
                reader = pipe.makefile("rb")
                response(reader, "first")
                response(reader, "second")
                reader.close()
            wait_marker(web, webpath, "web handler complete", 3)
            with socket.create_connection(("127.0.0.1", web_port), timeout=5) as abandoned:
                abandoned.sendall(request("abandoned"))
                wait_marker(web, webpath, "web rpc begin", 4)
            with socket.create_connection(("127.0.0.1", web_port), timeout=8) as fresh:
                fresh.sendall(request("fresh"))
                response(fresh.makefile("rb"), "fresh")
            wait_marker(web, webpath, "web handler complete", 5)
            assert webpath.read_text(encoding="utf-8", errors="replace").count("web rpc begin") == 5
            with socket.create_connection(("127.0.0.1", web_port), timeout=5) as abandoned:
                abandoned.sendall(b"GET /test-late-stream HTTP/1.1\r\nHost: localhost\r\n\r\n")
                wait_marker(web, webpath, "web late stream begin")
                abandoned.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("HH" if WINDOWS else "ii", 1, 0))
            health = http.client.HTTPConnection("127.0.0.1", web_port, timeout=2)
            try:
                health.request("GET", "/health")
                res = health.getresponse()
                assert res.status == 200 and res.read() == b"ok"
            finally:
                health.close()
            wait_marker(web, webpath, "web late source created")
            wait_marker(web, webpath, "web late source released cancelled=1")
            with socket.socket() as probe:
                probe.bind(("127.0.0.1", 0))
                peer_port = probe.getsockname()[1]
            peer_config = cfg / "web-peer.toml"
            peer_text = (cfg / "webserver.toml").read_text(encoding="utf-8")
            peer_text = peer_text.replace("middleware_regression = true\n",
                                          "middleware_regression = true\ntest_custom_trace = true\n")
            peer_config.write_text(peer_text.replace(f"port = {web_port}\n", f"port = {peer_port}\n", 1),
                                   encoding="utf-8")
            peer, peer_path = start("peer", [str(work / ("webserver" + SUFFIX)), "--config", str(peer_config)])
            wait_marker(peer, peer_path, "web server listen")
            check_route_groups(web_port)
            check_callback_context(peer_port, peer_path)
            traces = check_middleware(web_port, peer_port,
                                      lambda: wait_marker(web, webpath, "middleware entered hold-a"),
                                      lambda: wait_marker(peer, peer_path, "middleware entered hold-b"),
                                      lambda: wait_marker(web, webpath, "redis lock renewal stopped code=-7"))
            logs = "\n".join(path.read_text(encoding="utf-8", errors="replace") for path in (webpath, peer_path))
            for trace, status in traces.items():
                matches = re.findall(r"(?m)^(?:http|fixture) trace=" + trace + r" status=(\d+) handler_us=(\d+)(?: identity=\w*)?$", logs)
                assert len(matches) == 1 and int(matches[0][0]) == status, (trace, status, matches)
            print("web middleware PASS: auth, trace, cross-process lock, expired owner and exception release", flush=True)
            check_late_grant(web_port)
            check_capped_lease(web_port, peer_port, lambda: wait_marker(web, webpath, "middleware capped owner entered"))
            print("web-coro PASS: health, RPC, Redis, pipeline, disconnected handler and late source", flush=True)
        finally:
            cleanup_owned(procs, handles, root, args, "web-coro", db=db, primary=sys.exc_info()[1])
