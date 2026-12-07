"""Real TCP peer for WebSocket server regression. Frames are independent of Wslay."""
import base64
from contextlib import contextmanager
from email.parser import BytesHeaderParser
import hashlib
import http.client
import os
import socket
import struct
import sys


def masked(opcode, data, final=True):
    size = len(data)
    if size < 126:
        length = bytes([0x80 | size])
    elif size < 65536:
        length = b"\xfe" + struct.pack("!H", size)
    else:
        length = b"\xff" + struct.pack("!Q", size)
    mask = os.urandom(4)
    return bytes([opcode | (0x80 if final else 0)]) + length + mask + bytes(
        value ^ mask[index % 4] for index, value in enumerate(data))


def exact(reader, size):
    data = reader.read(size)
    assert len(data) == size, (len(data), size)
    return data


def frame_header(reader):
    opcode, size = exact(reader, 2)
    assert opcode & 0xf0 == 0x80 and not size & 0x80, (opcode, size)
    if size == 126:
        size = struct.unpack("!H", exact(reader, 2))[0]
    elif size == 127:
        size = struct.unpack("!Q", exact(reader, 8))[0]
    assert size <= 1024 * 1024, size
    return opcode & 15, size


def frame(reader):
    opcode, size = frame_header(reader)
    return opcode, exact(reader, size)


@contextmanager
def connect(port, *, path="/v1/admin/socket", authenticated=True, version="13", early=b"", status=101):
    key = base64.b64encode(os.urandom(16))
    handshake = (b"GET " + path.encode("ascii") + b" HTTP/1.1\r\nHost: localhost\r\n"
                 b"Upgrade: WebSocket\r\nConnection: keep-alive, Upgrade\r\n"
                 b"Sec-WebSocket-Key: " + key + b"\r\nSec-WebSocket-Version: " + version.encode() + b"\r\n")
    if authenticated:
        handshake += b"Authorization: Bearer fixture-a\r\n"
    with socket.socket() as sock:
        sock.settimeout(15)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 65536)
        sock.connect(("127.0.0.1", port))
        sock.sendall(handshake + b"\r\n" + early)
        with sock.makefile("rb") as reader:
            line = reader.readline(256).rstrip(b"\r\n")
            assert int(line.split()[1]) == status, line
            lines = []
            while True:
                header = reader.readline(8192)
                assert header and len(lines) < 64
                if header == b"\r\n":
                    break
                lines.append(header)
            headers = BytesHeaderParser().parsebytes(b"".join(lines))
            scopes = ["global", "v1", "v1-second", "admin"]
            if authenticated:
                scopes.append("socket")
            assert headers.get_all("X-Test-Scope") == (
                [s + "-in" for s in scopes] + [s + "-out" for s in reversed(scopes)])
            assert len(headers.get_all("X-Trace-Id")) == 1
            if status == 101:
                accept = hashlib.sha1(key + b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest()
                assert line == b"HTTP/1.1 101 Switching Protocols"
                assert headers.get_all("Sec-WebSocket-Accept") == [base64.b64encode(accept).decode()]
                assert headers.get("Upgrade").lower() == "websocket"
                assert headers.get("Connection").lower() == "upgrade"
                assert not headers.get("Content-Length") and not headers.get("Transfer-Encoding")
                assert frame(reader) == (1, b"ready:a")
            else:
                assert not headers.get("Sec-WebSocket-Accept") and headers.get("Content-Length") == "0"
            yield sock, reader, headers


def reset(sock):
    layout = "HH" if sys.platform == "win32" else "ii"
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack(layout, 1, 0))


def payload(index):
    pattern = bytes((n + index) % 251 for n in range(251))
    return (pattern * (1024 * 1024 // len(pattern) + 1))[:1024 * 1024]


def check_websocket(port, wait_marker):
    http_client = http.client.HTTPConnection("127.0.0.1", port, timeout=4)
    try:
        for body, status, reason in (("created", 201, "Created"), ("limited", 429, "Too Many Requests"), ("custom", 499, "")):
            http_client.request("POST", "/test-http-status", body=body)
            response = http_client.getresponse()
            actual = response.status, response.reason, response.read()
            assert actual == (status, reason, b""), (body, actual)
    finally:
        http_client.close()
    with connect(port, authenticated=False, status=401):
        pass
    with connect(port, version="12", status=400) as (_, reader, headers):
        assert headers["Sec-WebSocket-Version"] == "13" and reader.read(1) == b""

    with connect(port, early=masked(1, b"first")) as (sock, reader, _):
        assert frame(reader) == (1, b"first")
        sock.sendall(masked(1, b"frag", False) + masked(9, b"ping"))
        assert frame(reader) == (10, b"ping")
        sock.sendall(masked(0, b"ment") + masked(2, b"") + masked(1, b"") + masked(2, bytes(range(256))))
        for expected in [(1, b"fragment"), (2, b""), (1, b""), (2, bytes(range(256)))]:
            assert frame(reader) == expected
        sock.sendall(masked(1, b"slow"))
        wait_marker("websocket queued slow")
        # The peer has read none of the burst. Confirm the same listener still serves other work.
        health = http.client.HTTPConnection("127.0.0.1", port, timeout=3)
        try:
            health.request("GET", "/health")
            response = health.getresponse()
            assert (response.status, response.read()) == (200, b"ok")
        finally:
            health.close()
        for index in range(3):
            assert frame(reader) == (2, payload(index)), index
        assert frame(reader) == (1, b"burst-end")
        sock.sendall(masked(8, b"\x03\xe8"))
        assert frame(reader) == (8, b"\x03\xe8") and reader.read(1) == b""
    wait_marker("websocket ended slow receive=-3 send=-3")

    with connect(port) as (sock, reader, _):
        sock.sendall(masked(1, b"reset-output"))
        wait_marker("websocket queued reset-output")
        assert frame_header(reader) == (2, 1024 * 1024)
        assert exact(reader, 2048) == payload(0)[:2048]
        reset(sock)
    wait_marker("websocket ended reset-output receive=-3 send=-3")
    with connect(port) as (sock, reader, _):
        sock.sendall(masked(1, b"reset-input"))
        assert frame(reader) == (1, b"reset-input")
        # Pong proves the server decoded the first fragment before this exact connection resets.
        sock.sendall(masked(2, bytes(8192), False) + masked(9, b"first-fragment-seen"))
        assert frame(reader) == (10, b"first-fragment-seen")
        sock.sendall(masked(0, bytes(8192))[:512])
        reset(sock)
    wait_marker("websocket ended reset-input receive=-3 send=-3")
    close = masked(8, b"\x03\xe8")
    with connect(port) as (sock, reader, _):
        sock.sendall(masked(1, b"last-before-close"))
        assert frame(reader) == (1, b"armed")
        sock.sendall(masked(1, b"last-message") + close)
        assert frame(reader) == (8, b"\x03\xe8") and reader.read(1) == b""
    wait_marker("websocket last complete message before close end=-3")
    with connect(port) as (sock, reader, _):
        sock.sendall(masked(1, b"server-close"))
        assert frame(reader) == (1, b"goodbye")
        assert frame(reader) == (8, b"\x03\xe8")
        sock.sendall(close)
        assert reader.read(1) == b""
    with connect(port, early=masked(1, b"fresh")) as (_, reader, _):
        assert frame(reader) == (1, b"fresh")
    print("websocket PASS: middleware, first-frame handoff, fragments, ping, 3 x 1 MiB on 4 KiB queue, close and bidirectional reset", flush=True)
