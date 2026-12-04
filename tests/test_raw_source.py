import socket
import subprocess
import threading
import time

import pytest
from test_source import free_port, make_clip, needs

from cymedia import RawSource


def read_all(src, n=65536, timeout=30):
    out = bytearray()
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        chunk = src.read1(n)
        if not chunk:
            return bytes(out)
        out += chunk
    raise AssertionError("input did not end")


def test_a_file_is_read_unchanged(tmp_path):
    path = tmp_path / "data.bin"
    data = bytes(range(256)) * 40_000  # over the 4 MiB buffer
    path.write_bytes(data)
    with RawSource(str(path)) as src:
        assert read_all(src, n=1000) == data
        assert src.ended and src.error is None
        assert src.read1() == b""


def test_a_bad_input_ends_with_an_error(tmp_path):
    with RawSource(str(tmp_path / "missing.ts")) as src:
        assert src.read1() == b""
        assert src.ended and "No such file" in src.error
    path = tmp_path / "data.bin"
    path.write_bytes(b"x")
    with RawSource(str(path), {"no_such_option": "1"}) as src:
        assert src.read1() == b"" and src.error == "unknown option no_such_option"
    assert src.ended and src.error == "unknown option no_such_option"


def test_udp_datagrams_arrive_whole_and_in_order():
    needs("udp")
    port = free_port(socket.SOCK_DGRAM)
    stop = threading.Event()

    def send():
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            i = 0
            while not stop.is_set() and i < 50_000:
                s.sendto(i.to_bytes(4, "big") * 329, ("127.0.0.1", port))  # 1316 bytes
                i += 1
                time.sleep(0.0005)

    with RawSource(f"udp://127.0.0.1:{port}") as src:
        sender = threading.Thread(target=send)
        sender.start()
        data = b""
        try:
            while len(data) < 200 * 1316:
                chunk = src.read1()
                assert chunk
                data += chunk
        finally:
            stop.set()
            sender.join()
    data = data[:len(data) - len(data) % 1316]
    seq = [int.from_bytes(data[i:i + 4], "big") for i in range(0, len(data), 1316)]
    assert all(data[i:i + 1316] == data[i:i + 4] * 329 for i in range(0, len(data), 1316))
    assert seq == list(range(seq[0], seq[0] + len(seq)))


@pytest.mark.parametrize("mode", ["listener", "caller"])
def test_srt_carries_the_ts_bytes_unchanged(tmp_path, mode):
    needs("srt")
    clip = make_clip(tmp_path, "ts", seconds=4)
    port = free_port(socket.SOCK_DGRAM)
    peer = "caller" if mode == "listener" else "listener"
    ref = tmp_path / "sent.ts"
    url = f"srt://127.0.0.1:{port}?mode={mode}"
    src = RawSource(url, timeout=20) if mode == "listener" else None
    if src:
        time.sleep(0.3)
    # tee writes the same mux to SRT and to a file; linger holds the close for the tail.
    proc = subprocess.Popen(
        ["ffmpeg", "-v", "error", "-y", "-re", "-i", str(clip), "-map", "0", "-c", "copy",
         "-f", "tee", f"[f=mpegts]srt://127.0.0.1:{port}?mode={peer}&linger=5|[f=mpegts]{ref}"],
        stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    try:
        if src is None:
            time.sleep(0.5)
            src = RawSource(url, timeout=20)
        with src:
            data = read_all(src)
            assert src.ended
    finally:
        _, err = proc.communicate(timeout=30)
    if proc.returncode:
        pytest.skip(f"ffmpeg cannot send SRT: {err.decode()[-200:]}")
    sent = ref.read_bytes()
    # SRT may drop what the sender still holds when it closes: the input is an
    # exact prefix of the mux, missing at most its last 10%.
    diff = next((i for i, (a, b) in enumerate(zip(data, sent)) if a != b), None)
    assert diff is None and len(data) <= len(sent), \
        f"received {len(data)} of {len(sent)} bytes, first difference at {diff}"
    assert len(data) >= len(sent) * 0.9, f"received {len(data)} of {len(sent)} bytes"
    assert all(data[i] == 0x47 for i in range(0, len(data), 188))


def test_opening_a_listener_times_out():
    needs("srt")
    with RawSource(f"srt://127.0.0.1:{free_port(socket.SOCK_DGRAM)}?mode=listener",
                   timeout=0.5) as src:
        t = time.monotonic()
        assert src.read1() == b""
        assert time.monotonic() - t < 5
        assert src.error == "open timed out"


@pytest.mark.parametrize("opened", [False, True])
def test_close_interrupts_a_blocked_read(opened):
    needs("udp")
    url = (f"udp://127.0.0.1:{free_port(socket.SOCK_DGRAM)}" if opened
           else f"srt://127.0.0.1:{free_port(socket.SOCK_DGRAM)}?mode=listener")
    if not opened:
        needs("srt")
    src = RawSource(url)
    got = []
    reader = threading.Thread(target=lambda: got.append(src.read1()))
    reader.start()
    time.sleep(0.5)
    t = time.monotonic()
    src.close()
    reader.join(5)
    assert not reader.is_alive() and got == [b""]
    assert time.monotonic() - t < 3
    assert src.ended and src.read1() == b""
