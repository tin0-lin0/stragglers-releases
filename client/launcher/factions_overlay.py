"""Publish anonymous HUD counters to the local Windows/Proton renderer."""
import ctypes
import mmap
import os
import secrets
import struct
import time

ENV_KEY = 'STRAGGLERS_OVERLAY'
POSITIONS = {'left': 1, 'center': 0, 'right': 2}  # Matches the renderer's Position enum.
UNKNOWN = 0xffff
TRACE_LOSS = 0xfffe  # Positive but below 0.01%. Keep zero unambiguous.
if os.name == 'nt':
    _ticks = ctypes.WinDLL('kernel32').GetTickCount64
    _ticks.restype = ctypes.c_uint64


def _gaps(row):
    """Hundredths of a percent, cumulative over the relay connection."""
    expected, gaps = row.get('sequence_expected'), row.get('sequence_gaps')
    if (type(expected) is int and type(gaps) is int and
            0 <= gaps <= expected and expected > 0):
        if 0 < gaps * 10000 < expected:
            return TRACE_LOSS
        rounded = (gaps * 10000 + expected // 2) // expected
        # Never round a sub-1% reading into the red warning band.
        return min(rounded, 99) if gaps * 100 < expected else rounded
    return UNKNOWN


def loss_text(row):
    value = _gaps(row)
    if value == UNKNOWN:
        return '—'
    if value == TRACE_LOSS:
        return '<0.01%'
    return f'{value // 100}.{value % 100:02}%'


def _recent(stamp, now, limit):
    return type(stamp) in (int, float) and now - limit <= stamp <= now


def counters(online, report, expected_pid, now):
    if type(online) is not int or not 0 <= online <= 512:
        online = UNKNOWN
    empty = (online, UNKNOWN, UNKNOWN, UNKNOWN)
    if (not isinstance(report, dict) or type(report.get('version')) is not int or report['version'] != 1 or
            type(expected_pid) is not int or expected_pid <= 0 or
            type(report.get('pid')) is not int or report['pid'] != expected_pid or
            report.get('phase') != 'running' or not _recent(report.get('updated_at'), now, 5)):
        return empty
    local = report.get('local')
    if not isinstance(local, dict) or local.get('mode') != 'relay':
        return empty

    ping = up = UNKNOWN
    rtt, age = local.get('rtt_ms'), local.get('pong_age_seconds')
    if (local.get('status') == 'healthy' and type(rtt) in (int, float) and
            0 <= rtt < UNKNOWN - 0.5 and type(age) in (int, float) and
            0 <= age <= 6 - (now - report['updated_at'])):
        ping = 0 if rtt < 1 else round(rtt)  # Renderer displays 0 as "<1 ms".
    sample = report.get('server_sample')
    if (isinstance(sample, dict) and sample.get('mode') == 'relay' and
            sample.get('running') is True and _recent(sample.get('received_at'), now, 15)):
        rows = sample.get('players')
        if isinstance(rows, list) and len(rows) == 1 and isinstance(rows[0], dict):
            row = rows[0]
            if (row.get('validated') is True and report.get('player') and
                    row.get('name') == report['player']):
                up = _gaps(row)
    return online, ping, _gaps(local), up


class OverlayPublisher:
    """One random mapping per launch, kept open for live toggling."""
    def __init__(self):
        self._mapping = None

    def open(self):
        self.close()
        if os.name != 'nt':
            return {}
        try:
            name = 'Local\\StragglersOverlay_' + secrets.token_hex(16)
            self._mapping = mmap.mmap(-1, 24, tagname=name)
            return {ENV_KEY: name}
        except (OSError, ValueError, MemoryError):
            return {}

    def update(self, enabled, online, report, expected_pid, position='center'):
        if self._mapping is None:
            return
        try:
            # See stragglers_overlay.h. All four fields fit one aligned x64 store.
            with memoryview(self._mapping).cast('Q') as words:
                if not enabled:
                    words[0] = 0
                    return
                values = counters(online, report, expected_pid, time.time())
                words[2] = POSITIONS.get(position, 0)
                words[1] = int.from_bytes(struct.pack('<4H', *values), 'little')
                words[0] = _ticks()
        except (OSError, ValueError, TypeError, OverflowError, BufferError, struct.error):
            self.close()

    def close(self):
        mapping, self._mapping = self._mapping, None
        if mapping is not None:
            try:
                mapping[:8] = bytes(8)
                mapping.close()
            except (OSError, ValueError, BufferError):
                pass
# Stragglers Online changes on 2026-12-19, 2026-12-20. See CHANGES.md.
