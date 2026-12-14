#!/usr/bin/env python3
"""A stand-in for RecompLauncher's achievements channel (docs/206), for game runs.

  py -3 -I tools/launcher/fake_launcher.py [--tcp] [--log FILE] [--no-quiet] [--drop-after S] [--seconds N]
  py -3 -I tools/launcher/fake_launcher.py [options] -- <command ...>

It listens on a named pipe (Windows), a Unix socket (elsewhere) or 127.0.0.1 (--tcp, Android's form) and prints the
RL_SESSION value to start the game with. Each line the game sends goes to stdout and, as JSON, to the --log file; after
hello it answers {"t":"quiet"} (unless --no-quiet), as the launcher does.

  --drop-after S   close the first connection S seconds after it opened, to see the game find the channel again
  --seconds N      exit after N seconds
  -- command ...   run mode: start the command with RL_SESSION set to this session, and exit when it exits, after one
                   line saying how many lines of each type came and whether hello and native_list arrived

Standard library only. Ctrl-C ends it.
"""
import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time

IS_WINDOWS = os.name == "nt"


class Stats:
    """What came in, for the summary and for the log."""

    def __init__(self, log_path):
        self.lock = threading.Lock()
        self.counts = {}
        self.connections = 0
        self.log = open(log_path, "a", encoding="utf-8") if log_path else None

    def note(self, conn_no, line):
        try:
            msg = json.loads(line)
            kind = str(msg.get("t", "?")) if isinstance(msg, dict) else "?"
            text = json.dumps(msg, ensure_ascii=False)
        except ValueError:
            kind = "?"
            text = json.dumps({"raw": line}, ensure_ascii=False)
        with self.lock:
            self.counts[kind] = self.counts.get(kind, 0) + 1
            print("[%d] %s" % (conn_no, line), flush=True)
            if self.log:
                self.log.write(text + "\n")
                self.log.flush()
        return kind

    def summary(self):
        with self.lock:
            parts = ", ".join("%s %d" % (k, v) for k, v in sorted(self.counts.items())) or "no lines"
            return "fake_launcher: %s; hello %s, native_list %s" % (
                parts,
                "arrived" if self.counts.get("hello") else "DID NOT arrive",
                "arrived" if self.counts.get("native_list") else "DID NOT arrive",
            )


# ---- Connections: read(n) -> bytes (b"" when gone), write(bytes), drop(), close() ----

class SocketConn:
    def __init__(self, sock):
        self.sock = sock

    def read(self, n):
        try:
            return self.sock.recv(n)
        except OSError:
            return b""

    def write(self, data):
        self.sock.sendall(data)

    def drop(self):
        try:
            self.sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


if IS_WINDOWS:
    import ctypes
    from ctypes import wintypes

    _k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    _k32.CreateNamedPipeW.restype = wintypes.HANDLE
    _k32.CreateNamedPipeW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD,
                                      wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p]
    _k32.ConnectNamedPipe.restype = wintypes.BOOL
    _k32.ConnectNamedPipe.argtypes = [wintypes.HANDLE, ctypes.c_void_p]
    _k32.ReadFile.restype = wintypes.BOOL
    _k32.ReadFile.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD),
                              ctypes.c_void_p]
    _k32.WriteFile.restype = wintypes.BOOL
    _k32.WriteFile.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD),
                               ctypes.c_void_p]
    _k32.PeekNamedPipe.restype = wintypes.BOOL
    _k32.PeekNamedPipe.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD, ctypes.c_void_p,
                                   ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p]
    _k32.DisconnectNamedPipe.restype = wintypes.BOOL
    _k32.DisconnectNamedPipe.argtypes = [wintypes.HANDLE]
    _k32.CloseHandle.restype = wintypes.BOOL
    _k32.CloseHandle.argtypes = [wintypes.HANDLE]
    _INVALID = ctypes.c_void_p(-1).value
    _ERROR_PIPE_CONNECTED = 535

    class PipeConn:
        """One instance of the pipe, byte mode. Reads only what is there, so drop() always gets to end them."""

        def __init__(self, handle):
            self.h = handle
            self.dropped = False

        def read(self, n):
            while not self.dropped:
                avail = wintypes.DWORD(0)
                if not _k32.PeekNamedPipe(self.h, None, 0, None, ctypes.byref(avail), None):
                    return b""  # (the client left)
                if avail.value == 0:
                    time.sleep(0.02)
                    continue
                take = min(n, avail.value)
                buf = ctypes.create_string_buffer(take)
                got = wintypes.DWORD(0)
                if not _k32.ReadFile(self.h, buf, take, ctypes.byref(got), None) or got.value == 0:
                    return b""
                return buf.raw[:got.value]
            return b""

        def write(self, data):
            put = wintypes.DWORD(0)
            if not _k32.WriteFile(self.h, data, len(data), ctypes.byref(put), None):
                raise OSError("pipe write failed")

        def drop(self):
            self.dropped = True  # (the read in the other thread sees it within 20 ms)

        def close(self):
            _k32.DisconnectNamedPipe(self.h)
            _k32.CloseHandle(self.h)


def serve(conn, conn_no, stats, args, key):
    """One client: its key line first (tcp), then lines. Returns when it is gone."""
    if args.drop_after and conn_no == 1:
        threading.Timer(args.drop_after, conn.drop).start()
    buf = b""
    first = key is not None
    while True:
        data = conn.read(4096)
        if not data:
            break
        buf += data
        while b"\n" in buf:
            raw, buf = buf.split(b"\n", 1)
            line = raw.decode("utf-8", "replace").rstrip("\r")
            if first:
                first = False
                if line != key:
                    print("[%d] the first line is not the key: closed" % conn_no, flush=True)
                    return
                print("[%d] key ok" % conn_no, flush=True)
                continue
            try:
                kind = stats.note(conn_no, line)
            except Exception as e:  # (a line that cannot be shown: say so and go on)
                print("[%d] could not show a line: %s" % (conn_no, e), flush=True)
                continue
            if kind == "hello" and not args.no_quiet:
                try:
                    conn.write(b'{"t":"quiet"}\n')
                except OSError:
                    return
    print("[%d] connection closed" % conn_no, flush=True)


def accept_loop(accept, stats, args, key):
    while True:
        conn = accept()
        if conn is None:
            return
        with stats.lock:
            stats.connections += 1
            n = stats.connections
        print("[%d] connected" % n, flush=True)
        try:
            serve(conn, n, stats, args, key)
        except Exception as e:  # (this connection only: the listener goes on)
            print("[%d] connection failed: %s" % (n, e), flush=True)
        finally:
            conn.close()


def start_listener(args, stats):
    """Starts the listening thread; returns (RL_SESSION value, cleanup function)."""
    key = None
    if args.tcp:
        key = "fake-" + os.urandom(6).hex()
        srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        srv.bind(("127.0.0.1", 0))
        srv.listen(1)
        session = "tcp:%d:%s" % (srv.getsockname()[1], key)

        def accept():
            try:
                c, _ = srv.accept()
                return SocketConn(c)
            except OSError:
                return None

        def cleanup():
            srv.close()
    elif IS_WINDOWS:
        name = r"\\.\pipe\RecompLauncher-fake-%d" % os.getpid()
        session = name
        spare = []  # the next instance, made as soon as a client is connected (the launcher does the same)

        def make_instance():
            # PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, at most 2 instances
            h = _k32.CreateNamedPipeW(name, 3, 0, 2, 65536, 65536, 0, None)
            return None if h is None or h == _INVALID else h

        def accept():
            h = spare.pop() if spare else make_instance()
            if h is None:
                return None
            if not _k32.ConnectNamedPipe(h, None) and ctypes.get_last_error() != _ERROR_PIPE_CONNECTED:
                _k32.CloseHandle(h)
                return None
            nxt = make_instance()
            if nxt is not None:
                spare.append(nxt)
            return PipeConn(h)

        def cleanup():
            while spare:
                _k32.CloseHandle(spare.pop())
    else:
        path = os.path.join(tempfile.gettempdir(), "RecompLauncher-fake-%d.sock" % os.getpid())
        if os.path.exists(path):
            os.unlink(path)
        srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        srv.bind(path)
        srv.listen(1)
        session = path

        def accept():
            try:
                c, _ = srv.accept()
                return SocketConn(c)
            except OSError:
                return None

        def cleanup():
            srv.close()
            if os.path.exists(path):
                os.unlink(path)

    threading.Thread(target=accept_loop, args=(accept, stats, args, key), daemon=True).start()
    return session, cleanup


def main():
    # A line with letters the console's code page lacks must not stop the listener (py -3 -I ignores PYTHONIOENCODING).
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(encoding="utf-8", errors="replace")
        except (AttributeError, ValueError):
            pass
    argv = sys.argv[1:]
    command = []
    if "--" in argv:
        i = argv.index("--")
        argv, command = argv[:i], argv[i + 1:]
    p = argparse.ArgumentParser(description="A stand-in for RecompLauncher's achievements channel.")
    p.add_argument("--tcp", action="store_true", help="listen on 127.0.0.1 with a key, the Android form")
    p.add_argument("--log", metavar="FILE", help="write each received line to FILE, one JSON per line")
    p.add_argument("--no-quiet", action="store_true", help="do not answer hello with quiet")
    p.add_argument("--drop-after", type=float, metavar="SECONDS", default=0,
                   help="close the first connection this long after it opened")
    p.add_argument("--seconds", type=float, metavar="N", default=0, help="exit after N seconds")
    args = p.parse_args(argv)

    stats = Stats(args.log)
    session, cleanup = start_listener(args, stats)
    print("RL_SESSION=%s" % session, flush=True)

    code = 0
    try:
        deadline = time.time() + args.seconds if args.seconds > 0 else None
        child = None
        if command:
            env = dict(os.environ)
            env["RL_SESSION"] = session
            # (Windows looks in its own folders before PATH, so a bare "bash" would be WSL's: take the one on PATH.)
            found = shutil.which(command[0])
            if found:
                command = [found] + command[1:]
            try:
                child = subprocess.Popen(command, env=env)
            except OSError as e:
                print("fake_launcher: could not start %r: %s" % (command[0], e), flush=True)
                return 2
        while True:
            if child is not None and child.poll() is not None:
                code = child.returncode
                time.sleep(0.3)  # (the last lines)
                break
            if deadline is not None and time.time() >= deadline:
                break
            time.sleep(0.1)
    except KeyboardInterrupt:
        pass
    finally:
        cleanup()
    print(stats.summary(), flush=True)
    return code


if __name__ == "__main__":
    sys.exit(main())
