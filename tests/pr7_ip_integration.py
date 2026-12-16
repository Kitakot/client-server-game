"""Real loopback UDP test against pr7_server, using the PR6 C ABI."""
import argparse
from collections import deque
import ctypes as C
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import time


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--server', type=Path)
    p.add_argument('--external', action='store_true')
    p.add_argument('--pin-file', type=Path)
    p.add_argument('--host', default='127.0.0.1')
    p.add_argument('--strategy', action='store_true')
    p.add_argument('--crypto', type=Path, required=True)
    a = p.parse_args()
    if a.external and not a.pin_file:
        p.error('--external requires --pin-file')
    if not a.external and not a.server:
        p.error('provide --server or --external')
    cookie = os.add_dll_directory(str(a.crypto.resolve().parent)) if os.name == 'nt' else None
    lib = C.CDLL(str(a.crypto.resolve()))
    ptr = C.POINTER(C.c_ubyte)
    lib.sg_keygen.argtypes = [ptr, ptr]; lib.sg_keygen.restype = C.c_int
    lib.sg_create.argtypes = [C.c_int, ptr]; lib.sg_create.restype = C.c_void_p
    lib.sg_destroy.argtypes = [C.c_void_p]; lib.sg_destroy.restype = None
    lib.sg_ready.argtypes = [C.c_void_p]; lib.sg_ready.restype = C.c_int
    lib.sg_retry.argtypes = [C.c_void_p, ptr, C.c_int]; lib.sg_retry.restype = C.c_int
    lib.sg_seal.argtypes = [C.c_void_p, ptr, C.c_int, ptr, C.c_int]; lib.sg_seal.restype = C.c_int
    lib.sg_input.argtypes = [C.c_void_p, ptr, C.c_int, ptr, C.c_int, C.POINTER(C.c_int)]
    lib.sg_input.restype = C.c_int
    def check(ok, text):
        if not ok:
            raise AssertionError(text)
    def buf(b):
        return (C.c_ubyte * len(b)).from_buffer_copy(b)
    private, public = (C.c_ubyte * 32)(), (C.c_ubyte * 32)()
    if a.external:
        pin = bytes.fromhex(a.pin_file.read_text().strip())
        check(len(pin) == 32, 'public pin must contain 32 bytes')
        public = (C.c_ubyte * 32).from_buffer_copy(pin)
    else:
        check(lib.sg_keygen(private, public) == 1, 'keygen')
    clients = []
    class Client:
        def __init__(self):
            self.ctx = lib.sg_create(0, public)
            check(self.ctx, 'create client')
            self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            self.sock.bind(('127.0.0.1', 0)); self.sock.setblocking(False)
            self.target = (socket.gethostbyname(a.host), 54000)
            self.snapshot = None; self.retry_at = 0
            self.replies = deque(maxlen=64)
            clients.append(self)
        def pump(self):
            out = (C.c_ubyte * 1069)()
            if not lib.sg_ready(self.ctx) and time.monotonic() >= self.retry_at:
                self.retry_at = time.monotonic() + 0.15
                n = lib.sg_retry(self.ctx, out, len(out))
                check(n >= 0, 'handshake expired')
                if n:
                    self.sock.sendto(bytes(out[:n]), self.target)
            for _ in range(128):
                try:
                    data, source = self.sock.recvfrom(65536)
                except BlockingIOError:
                    break
                if source != self.target:
                    continue
                action = C.c_int()
                n = lib.sg_input(self.ctx, buf(data), len(data), out, len(out), C.byref(action))
                if n < 0:
                    continue
                plain = bytes(out[:n])
                if action.value == 1:
                    self.sock.sendto(plain, self.target)
                if action.value == 2 and len(plain) == 55 and plain[0] == 8:
                    snap = struct.unpack('!IBIBiB8i', plain[8:])
                    if self.snapshot is None or snap[0] > self.snapshot[0]:
                        self.snapshot = snap
                if action.value == 2 and plain.startswith(b'{'):
                    check(len(plain) <= 1024, 'strategy packet size')
                    self.replies.append(json.loads(plain))
        def send(self, plain):
            out = (C.c_ubyte * 1069)()
            n = lib.sg_seal(self.ctx, buf(plain), len(plain), out, len(out))
            check(n > 0, 'seal')
            self.sock.sendto(bytes(out[:n]), self.target)
        def command(self, input_id, turn, action, dx=0, dy=0):
            payload = struct.pack('!IiBii', input_id, turn, action, dx, dy)
            self.send(struct.pack('!BHHHB', 7, input_id & 65535, len(payload), 2, 0) + payload)
        def close(self):
            if self.ctx:
                lib.sg_destroy(self.ctx); self.ctx = None
            self.sock.close()
    hello = struct.pack('!BHHHB', 6, 0, 0, 2, 0)
    def wait(predicate, seconds=4, tick=None):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            for c in clients:
                if c.ctx:
                    c.pump()
            if tick:
                tick()
            if predicate():
                return
            time.sleep(0.01)
        raise AssertionError('condition timeout')
    def join(c):
        wait(lambda: bool(lib.sg_ready(c.ctx)))
        last = [0.0]
        def tick():
            if time.monotonic() - last[0] > 0.15:
                c.send(hello); last[0] = time.monotonic()
        wait(lambda: c.snapshot is not None, tick=tick)

    with tempfile.TemporaryDirectory(prefix='pr7-') as tmp:
        key = Path(tmp) / 'identity.key'; key.write_bytes(bytes(private))
        env = os.environ.copy(); env['GAME_SERVER_KEY'] = str(key)
        log = open(Path(tmp) / 'server.log', 'w+', encoding='utf-8')
        process = None if a.external else subprocess.Popen([str(a.server.resolve()), 'ip'], env=env, stdout=log, stderr=log)
        try:
            time.sleep(0.3)
            check(process is None or process.poll() is None, 'server failed to start (port 54000 in use?)')
            if a.strategy:
                from pr7_strategy_scenario import run
                run(Client, wait, lambda c: bool(lib.sg_ready(c.ctx)))
                return
            first, second = Client(), Client()
            join(first); join(second)
            check(first.snapshot[1] == 0 and second.snapshot[1] == 1, 'two players')
            first.command(1, 1, 1, 1, 0)
            wait(lambda: first.snapshot[2] == 1)
            check(first.snapshot[6] == 1 and first.snapshot[8] == 2, 'movement/AP')
            first.command(1, 1, 1, 1, 0)
            time.sleep(0.15); first.pump()
            check(first.snapshot[8] == 2, 'duplicate spent AP')
            first.command(2, 1, 1, 1, 0)
            wait(lambda: first.snapshot[2] == 2)
            check(first.snapshot[3] == 6 and first.snapshot[6] == 1 and first.snapshot[8] == 2, 'obstacle validation')
            extra = Client(); wait(lambda: bool(lib.sg_ready(extra.ctx)))
            extra.send(hello); time.sleep(0.2); extra.pump()
            check(extra.snapshot is None, 'third player admitted'); extra.close()
            first.send(b'LEAVE'); first.close()
            wait(lambda: second.snapshot[5] == 1 and second.snapshot[4] == 2)
            replacement = Client(); join(replacement)
            check(replacement.snapshot[1] == 0 and replacement.snapshot[2] == 0, 'rejoin slot reset')
            replacement.command(1, 2, 1, 0, 1)
            wait(lambda: replacement.snapshot[2] == 1)
            check(replacement.snapshot[3] == 1, 'wrong turn accepted')
            second.command(1, 2, 3)
            wait(lambda: replacement.snapshot[5] == 0 and replacement.snapshot[4] == 3)
            replacement.command(2, 3, 1, 0, 1)
            wait(lambda: replacement.snapshot[2] == 2)
            check(replacement.snapshot[7] == 1, 'replacement cannot act')
            # Аварийный уход без LEAVE. Сохраняем heartbeat оставшегося игрока.
            second.close(); last = [0.0]
            def heartbeat():
                if time.monotonic() - last[0] > 0.5:
                    replacement.send(b'BEAT'); last[0] = time.monotonic()
            time.sleep(0.1)
            deadline = time.monotonic() + 6.8
            while time.monotonic() < deadline:
                replacement.pump(); heartbeat(); time.sleep(0.02)
            check(process is None or process.poll() is None, 'server stopped when peer left')
            new_second = Client(); join(new_second)
            check(new_second.snapshot[1] == 1, 'timeout did not release slot')
            replacement.send(b'LEAVE'); replacement.close()
            new_second.send(b'LEAVE'); new_second.close()
            time.sleep(0.2)
            fresh = Client(); join(fresh)
            check(fresh.snapshot[4] == 1 and fresh.snapshot[6] == 0, 'empty match reset')
            print('PASS: encrypted UDP, two clients, validation, dedup, full, leave, rejoin, timeout, reset')
        finally:
            for c in clients:
                if c.ctx:
                    c.close()
            if process is not None and process.poll() is None:
                if os.name == 'nt':
                    process.terminate()
                else:
                    process.send_signal(__import__('signal').SIGTERM)
                process.wait(timeout=5)
            log.seek(0)
            text = log.read(); log.close()
            print(text)
            if os.name != 'nt' and process is not None:
                check(process.returncode == 0 and '[STOP]' in text, 'SIGTERM was not graceful')
    if cookie:
        cookie.close()


if __name__ == '__main__':
    main()
