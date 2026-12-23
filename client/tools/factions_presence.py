"""Optional Discord name/logo presence, isolated from gameplay in a child process.

Only local Discord IPC is used. No OAuth token, account identity, game statistics,
network inventory or gameplay environment is passed to the child. Native game
handles are observed, never modified. Discord failure must never prevent play.
"""
import argparse
import asyncio
import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import secrets
import struct
import subprocess
import sys
import threading
import time


APPLICATION_ID = '1571936775948079225'
DISPLAY_NAME = 'Stragglers Online'
LOGO_URL = ('https://cdn.discordapp.com/app-icons/1571936775948079225/'
            '29362643126072d59e195bb3be617729.png?size=512')
MAX_FRAME = 65536
RPC_TIMEOUT = 2.0
REFRESH_SECONDS = 20.0
RETRY_DELAYS = (2.0, 5.0, 10.0, 30.0)


class PresenceError(Exception):
    """Intentionally contains no Discord/user payload."""


def activity():
    # No timer, state, party, buttons, secrets, IDs or other player information.
    return {'type': 0, 'name': DISPLAY_NAME,
            'assets': {'large_image': LOGO_URL, 'large_text': DISPLAY_NAME}}


def _kernel():
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel.CloseHandle.restype = wintypes.BOOL
    kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel.WaitForSingleObject.restype = wintypes.DWORD
    kernel.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4
    kernel.GetProcessTimes.restype = wintypes.BOOL
    return kernel


def _created(kernel, handle):
    times = [wintypes.FILETIME() for _ in range(4)]
    if not kernel.GetProcessTimes(handle, *(ctypes.byref(value) for value in times)):
        raise PresenceError()
    return (times[0].dwHighDateTime << 32) | times[0].dwLowDateTime


class ProcessLifetime:
    """Keep a handle to the original game; creation time rejects a reused PID."""
    def __init__(self, pid, created, kernel=None):
        self.kernel = kernel or _kernel()
        self.handle = self.kernel.OpenProcess(0x100000 | 0x1000, False, pid)
        if not self.handle:
            raise PresenceError()
        try:
            if _created(self.kernel, self.handle) != created:
                raise PresenceError()
        except Exception:
            self.close()
            raise

    def alive(self):
        return bool(self.handle and self.kernel.WaitForSingleObject(self.handle, 0) == 258)

    def close(self):
        if self.handle:
            self.kernel.CloseHandle(self.handle)
            self.handle = None


def start_presence(process, enabled=True):
    """Start after the actual native Popen. Never blocks on Discord or raises."""
    if not enabled or os.name != 'nt':
        return None
    try:
        if process.poll() is not None:
            return None
        # Popen owns this original handle, including after exit; do not reopen the
        # numeric PID here, which could already belong to an unrelated process.
        created = _created(_kernel(), int(process._handle))
        python = Path(sys.executable).with_name('python.exe')
        clean_env = {key: value for key, value in os.environ.items()
                     if key.upper() in ('SYSTEMROOT', 'WINDIR', 'TEMP', 'TMP')}
        return subprocess.Popen([str(python), '-B', '-E', '-s', str(Path(__file__).resolve()),
                                 '--pid', str(process.pid), '--created', str(created)],
                                stdin=subprocess.PIPE, stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL, env=clean_env,
                                creationflags=subprocess.CREATE_NO_WINDOW)
    except Exception:
        return None


def stop_presence(worker):
    """EOF requests a graceful clear; a stuck sidecar gets at most 1.2 seconds."""
    if worker is None:
        return
    try:
        if worker.stdin:
            worker.stdin.close()
        worker.wait(timeout=.8)
    except Exception:
        try:
            worker.kill()
            worker.wait(timeout=.4)
        except Exception:
            pass


def encode_frame(opcode, payload):
    raw = json.dumps(payload, separators=(',', ':'), ensure_ascii=True).encode('utf-8')
    if len(raw) > MAX_FRAME:
        raise PresenceError()
    return struct.pack('<II', opcode, len(raw)) + raw


async def read_frame(reader):
    header = await reader.readexactly(8)
    opcode, length = struct.unpack('<II', header)
    if opcode not in (1, 2, 3, 4) or length > MAX_FRAME:
        raise PresenceError()
    raw = await asyncio.wait_for(reader.readexactly(length), RPC_TIMEOUT)
    try:
        body = json.loads(raw)
    except (ValueError, UnicodeError):
        raise PresenceError() from None
    if not isinstance(body, dict):
        raise PresenceError()
    return opcode, body


class Connection:
    def __init__(self, reader, writer):
        self.reader, self.writer = reader, writer
        self.messages = asyncio.Queue(maxsize=16)
        self.pump = asyncio.create_task(self._pump())

    async def send(self, opcode, payload):
        self.writer.write(encode_frame(opcode, payload))
        await asyncio.wait_for(self.writer.drain(), RPC_TIMEOUT)

    async def _pump(self):
        while True:
            opcode, payload = await read_frame(self.reader)
            if opcode == 2:
                raise PresenceError()
            if opcode == 3:
                await self.send(4, payload)
            elif opcode == 1:
                self.messages.put_nowait(payload)

    async def receive(self):
        message = asyncio.create_task(self.messages.get())
        try:
            done, _ = await asyncio.wait((message, self.pump), return_when=asyncio.FIRST_COMPLETED)
            if self.pump in done:
                raise PresenceError()
            return message.result()
        finally:
            if not message.done():
                message.cancel()
                await asyncio.gather(message, return_exceptions=True)

    async def handshake(self):
        await self.send(0, {'v': 1, 'client_id': APPLICATION_ID})
        reply = await self.receive()
        if reply.get('evt') != 'READY':
            raise PresenceError()

    async def publish(self, pid, value):
        nonce = secrets.token_hex(12)
        await self.send(1, {'cmd': 'SET_ACTIVITY', 'args': {'pid': pid, 'activity': value}, 'nonce': nonce})
        # Accept only the matching acknowledgement; do not log or retain READY's
        # user metadata, error messages, or unrelated local-client events.
        for _ in range(16):
            reply = await self.receive()
            if reply.get('nonce') == nonce:
                if reply.get('cmd') != 'SET_ACTIVITY' or reply.get('evt') == 'ERROR':
                    raise PresenceError()
                return
        raise PresenceError()

    def alive(self):
        return not self.pump.done()

    async def close(self):
        self.pump.cancel()
        await asyncio.gather(self.pump, return_exceptions=True)
        self.writer.close()


async def connect(pid):
    """Local Windows named pipes only; the caller bounds the complete attempt."""
    loop = asyncio.get_running_loop()
    for number in range(10):
        connection = None
        writer = None
        try:
            reader = asyncio.StreamReader(limit=MAX_FRAME + 8)
            protocol = asyncio.StreamReaderProtocol(reader)
            transport, _ = await asyncio.wait_for(loop.create_pipe_connection(
                lambda: protocol, rf'\\?\pipe\discord-ipc-{number}'), .2)
            writer = asyncio.StreamWriter(transport, protocol, reader, loop)
            connection = Connection(reader, writer)
            await connection.handshake()
            return connection
        except (OSError, asyncio.TimeoutError, PresenceError, ValueError):
            if connection:
                await connection.close()
            elif writer:
                writer.close()
        except BaseException:
            if connection:
                await connection.close()
            elif writer:
                writer.close()
            raise
    raise PresenceError()


async def run_presence(game, stopped, pid, factory=connect, clock=time.monotonic, sleep=asyncio.sleep):
    connection = None
    retry = 0
    next_attempt = 0.0
    try:
        while game.alive() and not stopped.is_set():
            now = clock()
            if connection is not None and not connection.alive():
                await connection.close()
                connection = None
                next_attempt = now + RETRY_DELAYS[0]
            if now >= next_attempt:
                try:
                    if connection is None:
                        connection = await asyncio.wait_for(factory(pid), RPC_TIMEOUT)
                    if not game.alive() or stopped.is_set():
                        break
                    await asyncio.wait_for(connection.publish(pid, activity()), RPC_TIMEOUT)
                    retry = 0
                    next_attempt = now + REFRESH_SECONDS
                except Exception:
                    if connection is not None:
                        await connection.close()
                        connection = None
                    next_attempt = now + RETRY_DELAYS[min(retry, len(RETRY_DELAYS) - 1)]
                    retry += 1
            if game.alive() and not stopped.is_set():
                await sleep(.5)
    finally:
        if connection is not None:
            try:
                await asyncio.wait_for(connection.publish(pid, None), .3)
            except Exception:
                pass
            await connection.close()


async def _main(pid, created):
    game = ProcessLifetime(pid, created)
    stopped = asyncio.Event()
    loop = asyncio.get_running_loop()
    def watch_parent():
        try:
            # A daemon blocked in BufferedReader.read holds its Python IO lock
            # and can crash interpreter finalization after the game exits.
            # Read the raw descriptor instead; EOF is the only control message.
            os.read(sys.stdin.fileno(), 1)
        except Exception:
            pass
        try:
            loop.call_soon_threadsafe(stopped.set)
        except RuntimeError:
            pass
    threading.Thread(target=watch_parent, daemon=True).start()
    try:
        await run_presence(game, stopped, pid)
    finally:
        game.close()


def main():
    try:
        parser = argparse.ArgumentParser()
        parser.add_argument('--pid', type=int, required=True)
        parser.add_argument('--created', type=int, required=True)
        args = parser.parse_args()
        if os.name == 'nt' and args.pid > 0 and args.created > 0:
            asyncio.run(_main(args.pid, args.created))
    except Exception:
        pass


if __name__ == '__main__':
    main()
# Stragglers Online changes on 2026-11-18. See CHANGES.md.
