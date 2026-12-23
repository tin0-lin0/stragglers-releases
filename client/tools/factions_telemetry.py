"""Bounded transport counters. Rates include encrypted UDP payload, not IP headers."""
from collections import deque
import math
import threading
import time


class Traffic:
    def __init__(self, clock=time.monotonic):
        self.clock = clock
        self.started = clock()
        self.lock = threading.Lock()
        self.buckets = deque(maxlen=6)
        self.totals = dict(tx_bytes=0, rx_bytes=0, tx_packets=0, rx_packets=0,
                           tx_data_packets=0, rx_data_packets=0, rejected_packets=0, send_errors=0)
        self.highest = -1
        self.last_rx = None

    def packet(self, direction, size, kind, sequence=None):
        with self.lock:
            now = self.clock()
            second = int(now)
            if not self.buckets or self.buckets[-1][0] != second:
                self.buckets.append([second, 0, 0])
            self.buckets[-1][1 if direction == 'tx' else 2] += size
            self.totals[direction+'_bytes'] += size
            self.totals[direction+'_packets'] += 1
            if kind == 5: self.totals[direction+'_data_packets'] += 1
            if direction == 'rx':
                self.last_rx = now
                self.highest = max(self.highest, sequence)

    def error(self, key):
        with self.lock: self.totals[key] += 1

    def snapshot(self):
        with self.lock:
            now = self.clock()
            # Completed one-second buckets; rate is stable across independent readers.
            seconds = min(5, max(1, int(now)-int(self.started)))
            recent = [b for b in self.buckets if int(now)-seconds <= b[0] < int(now)]
            expected = self.highest + 1
            gaps = max(0, expected-self.totals['rx_packets'])
            return dict(self.totals, tx_bytes_per_second=sum(b[1] for b in recent)/seconds,
                        rx_bytes_per_second=sum(b[2] for b in recent)/seconds,
                        sequence_gaps=gaps, sequence_expected=expected,
                        loss_estimate_percent=100*gaps/expected if expected else None,
                        last_rx_seconds_ago=None if self.last_rx is None else now-self.last_rx)


def client_report(value):
    """Strict, small, untrusted client measurements; never used for authorization."""
    if not isinstance(value, dict): return None
    result = {}
    for key in ('rtt_ms', 'pong_age_seconds', 'tx_bytes_per_second', 'rx_bytes_per_second',
                'loss_estimate_percent', 'sequence_gaps', 'sequence_expected'):
        number = value.get(key)
        if number is None: result[key] = None
        elif type(number) in (int, float) and 0 <= number <= 1e15 and math.isfinite(number):
            if key == 'loss_estimate_percent' and number > 100: return None
            result[key] = number
        else: return None
    return result
# Stragglers Online changes on 2026-11-16. See CHANGES.md.
