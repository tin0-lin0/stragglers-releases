"""Launcher-owned UTC capture of helper stdout/stderr, including descendants.

Timestamps are receipt times, not timings inside the game. The reader owns both
streams until EOF; UI polling must never close a running child's output pipe.
"""
from datetime import datetime, timezone
import io
import os
import subprocess
import threading


class ClientLog:
    def __init__(self, path):
        self._output = path.open('a', encoding='utf-8', newline='\n')
        self._thread = None
        self.error = None

    def _line(self, text):
        if self.error is not None:
            return  # Keep draining the pipe even if the disk is full/unavailable.
        try:
            stamp = datetime.now(timezone.utc).isoformat(timespec='milliseconds').replace('+00:00', 'Z')
            self._output.write(f'[{stamp}] {text.rstrip(chr(10))}\n')
            self._output.flush()
        except OSError as exc:
            self.error = type(exc).__name__

    def start(self, command, *, cwd, env=None):
        """Start once. Avoid logging command arguments or environment secrets."""
        child_env = dict(os.environ if env is None else env)
        child_env.update(PYTHONUNBUFFERED='1', PYTHONIOENCODING='utf-8')
        self._line('Client output capture started (UTC; timestamps mark receipt).')
        ready = threading.Event()
        owned = []

        def consume():
            ready.wait()
            if owned:
                self._drain(owned[0])

        # Establish the reader first: if thread creation fails, no untracked
        # game/helper can be left running with an undrained output pipe.
        worker = threading.Thread(target=consume, name='client-log', daemon=True)
        try:
            worker.start()
        except Exception as exc:
            self._line(f'Client output reader could not start ({type(exc).__name__}).')
            self._output.close()
            raise
        self._thread = worker
        try:
            process = subprocess.Popen(command, cwd=cwd, env=child_env,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                creationflags=subprocess.CREATE_NO_WINDOW if os.name == 'nt' else 0)
            owned.append(process)
        except Exception as exc:
            self._line(f'Client process could not start ({type(exc).__name__}).')
            self._output.close()
            raise
        finally:
            ready.set()
        return process

    def _drain(self, process):
        try:
            with io.TextIOWrapper(process.stdout, encoding='utf-8', errors='replace') as source:
                discarding = False
                while True:
                    # Bound memory even for malformed output without newlines.
                    line = source.readline(16384)
                    if not line:
                        break
                    complete = line.endswith('\n')
                    if not discarding:
                        self._line(line if complete or len(line) < 16384 else
                                   line + ' [overlong line truncated]')
                    # Never turn sensitive-line continuations into separate
                    # records that support redaction cannot associate with it.
                    discarding = not complete and len(line) == 16384
            self._line(f'Client process exited with code {process.wait()}.')
        except (OSError, ValueError) as exc:
            self.error = type(exc).__name__
        finally:
            try:
                self._output.close()
            except OSError as exc:
                self.error = type(exc).__name__

    def close(self, timeout=0.2):
        """Briefly wait for EOF; only the reader may close its active streams."""
        if self._thread is not None:
            self._thread.join(timeout)
        else:
            self._output.close()
# Stragglers Online changes on 2026-11-21. See CHANGES.md.
