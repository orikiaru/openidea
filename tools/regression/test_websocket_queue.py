"""Exercise the message, byte and count limits via the real WebSocket listener."""
import struct

from registry_replacement_check import redis_command
from . import ports
from .web_socket import connect, frame, masked, payload


QUEUE_PATH = "/v1/admin/socket-queue"


def messages(large):
    if large:
        for index in range(4):
            yield payload(index)
    else:
        for index in range(128):
            yield f"item-{index}".encode()


def expect_close(sock, reader, code):
    expected = struct.pack("!H", code)
    reply = frame(reader)
    assert reply == (8, expected), (code, reply)
    sock.sendall(masked(8, expected))
    assert reader.read(1) == b""


def check_send_queue(port, large, wait_marker):
    case, count = ("send-bytes", 4) if large else ("send-count", 128)
    with connect(port, path=QUEUE_PATH) as (sock, reader, _):
        sock.sendall(masked(1, case.encode()))
        # Wait before reading. One extra byte must be refused by the application send API.
        wait_marker(f"websocket {case} accepted={count} extra=-5")
        for index, expected in enumerate(messages(large)):
            assert frame(reader) == (2, expected), (case, index)
        sock.sendall(masked(1, b"retry"))
        assert frame(reader) == (2, b"R"), case
        # An incorrectly accepted first attempt or a duplicated retry would appear before Close.
        expect_close(sock, reader, 1000)


def check_receive_queue(port, large, overflow, wait_marker):
    limit = "bytes" if large else "count"
    case = f"in-{limit}-{'over' if overflow else 'exact'}"
    gate = ("oi:test:ws:" + case).encode()
    redis_command(ports.REDIS_PORT, b"DEL", gate)
    try:
        with connect(port, path=QUEUE_PATH) as (sock, reader, _):
            sock.sendall(masked(1, case.encode()))
            assert frame(reader) == (1, b"armed")
            for item in messages(large):
                sock.sendall(masked(2, item))
            # Until the gate opens the handler cannot consume any messages.
            # Pong proves the parser has already seen every preceding frame on this socket.
            sock.sendall(masked(9, b"at-limit"))
            assert frame(reader) == (10, b"at-limit"), case
            if overflow:
                sock.sendall(masked(2, b"R"))
                expect_close(sock, reader, 1009)
            else:
                assert redis_command(ports.REDIS_PORT, b"SET", gate, b"1") == b"OK"
                count = 4 if large else 128
                assert frame(reader) == (1, f"received:{count}".encode()), case
                expect_close(sock, reader, 1000)
    finally:
        redis_command(ports.REDIS_PORT, b"DEL", gate)
    if overflow:
        wait_marker(f"websocket {case} ended receive=-3")


def check_websocket_queues(port, wait_marker):
    for large in (True, False):
        check_send_queue(port, large, wait_marker)
        for overflow in (False, True):
            check_receive_queue(port, large, overflow, wait_marker)
    with connect(port) as (sock, reader, _):
        sock.sendall(masked(2, payload(0), final=False) + masked(9, b"message-limit"))
        assert frame(reader) == (10, b"message-limit")
        sock.sendall(masked(0, b"R"))
        reply = frame(reader)
        assert reply == (8, struct.pack("!H", 1009)), reply
        assert reader.read(1) == b""
    print("websocket queue PASS: 1 MiB message, 4 MiB and 128-message boundaries, "
          "BUSY then one retry, intact FIFO, over-limit Close 1009", flush=True)
