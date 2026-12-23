"""Opt-in helper timings. Only fixed event names and bounded numeric fields leave the writer."""
from collections import deque
import json
import threading
import time


TRACE_FILE = 'helper-timing.jsonl'
TRACE_LIMIT = 2 * 1024 * 1024
QUEUE_LIMIT = 256
OPERATIONS = frozenset(('request', 'heartbeat', 'profile_get', 'profile_put', 'tunnel',
                        'roster_write', 'telemetry_write'))
INTERVAL_FIELDS = ('loop_gap_max_ns', 'peer_arrival_gap_max_ns', 'partial_peak',
                   'expired', 'capacity_drops', 'count_conflicts', 'invalid_fragments')
TRAFFIC_FIELDS = ('rx_packets', 'tx_packets', 'send_errors', 'sequence_gaps')
RELAY_FIELDS = INTERVAL_FIELDS + TRAFFIC_FIELDS + ('rtt_us', 'pong_age_ms')
FIELDS = {kind: ('duration_ns', 'success') for kind in OPERATIONS}
FIELDS.update(anchor=('utc_ns',), relay=RELAY_FIELDS, queue=('depth', 'dropped'), limit=())


def valid_record(record):
    """Used by manual export too, even if the local file was edited or partially written."""
    if type(record) is not dict or type(record.get('kind')) is not str:
        return False
    fields = FIELDS.get(record['kind'])
    if fields is None or set(record) != {'kind', 'mono_ns', *fields}:
        return False
    if not all(type(record[k]) is int and 0 <= record[k] < 2**63
               for k in ('mono_ns', *fields) if not (k in ('rtt_us', 'pong_age_ms') and record[k] is None)):
        return False
    return record.get('success', 1) in (0, 1)


def timed(trace, operation, function, *args):
    if trace is None:
        return function(*args)
    start = time.perf_counter_ns()
    success = 0
    try:
        result = function(*args)
        success = 1
        return result
    finally:
        end = time.perf_counter_ns()
        try:
            trace.offer(operation, end, duration_ns=end-start, success=success)
        except Exception:
            pass  # Preserve the control operation's result or original exception.


def start_trace(folder):
    try:
        return HelperTrace(folder)
    except (RuntimeError, OSError):
        print('Helper timing capture could not start.', flush=True)
        return None


class HelperTrace:
    def __init__(self, folder):
        self.path = folder / TRACE_FILE
        self.lock = threading.Lock()
        self.pending = deque()
        self.dropped = 0
        self.stop = threading.Event()
        self.thread = threading.Thread(target=self._write, name='helper timing writer', daemon=True)
        self.thread.start()

    def offer(self, kind, mono_ns, **values):
        with self.lock:
            if self.stop.is_set():
                return
            if len(self.pending) >= QUEUE_LIMIT:
                self.dropped += 1
            else:
                self.pending.append(dict(kind=kind, mono_ns=mono_ns, **values))

    def close(self):
        self.stop.set()
        self.thread.join(2)

    def _write(self):
        try:
            with self.path.open('xb') as stream:
                last_anchor = None
                while True:
                    # Sample stop before swapping so an offer immediately before close is drained.
                    with self.lock:
                        closing = self.stop.is_set()
                        records, self.pending = self.pending, deque()
                        dropped, self.dropped = self.dropped, 0
                    now = time.perf_counter_ns()
                    if records or dropped:
                        records.append(dict(kind='queue', mono_ns=now, depth=len(records), dropped=dropped))
                    if last_anchor is None or now-last_anchor >= 60_000_000_000:
                        records.appendleft(dict(kind='anchor', mono_ns=now, utc_ns=time.time_ns()))
                        last_anchor = now
                    for record in records:
                        if not valid_record(record):
                            continue
                        line = (json.dumps(record, separators=(',', ':'))+'\n').encode('ascii')
                        # Reserve enough room for a final marker, including its clock.
                        if stream.tell()+len(line)+64 > TRACE_LIMIT:
                            stream.write(('{"kind":"limit","mono_ns":%d}\n' % now).encode('ascii'))
                            return
                        stream.write(line)
                    stream.flush()
                    if closing:
                        return
                    self.stop.wait(1)
        except OSError:
            print('Helper timing capture could not be written.', flush=True)
        finally:
            self.stop.set()


class RelayTiming:
    """Single relay-thread accumulator. The periodic sample includes normal select waits."""
    def __init__(self, trace):
        self.trace = trace
        self.last_loop = self.interval_start = time.perf_counter_ns()
        self.reset()

    def reset(self):
        self.loop_gap_max_ns = self.peer_arrival_gap_max_ns = self.partial_peak = 0
        self.expired = self.capacity_drops = self.count_conflicts = self.invalid_fragments = 0

    def tick(self, client):
        now = time.perf_counter_ns()
        self.loop_gap_max_ns = max(self.loop_gap_max_ns, now-self.last_loop)
        self.last_loop = now
        if now-self.interval_start < 1_000_000_000:
            return
        sample = client.telemetry()
        metrics = {k: getattr(self, k) for k in INTERVAL_FIELDS}
        metrics.update((k, sample[k]) for k in TRAFFIC_FIELDS)
        rtt, age = sample['rtt_ms'], sample['pong_age_seconds']
        metrics['rtt_us'] = int(rtt*1000) if rtt is not None and 0 <= rtt < 1e12 else None
        metrics['pong_age_ms'] = int(age*1000) if age is not None else None
        self.trace.offer('relay', now, **metrics)
        self.interval_start = now
        self.reset()
# Stragglers Online changes on 2026-11-22. See CHANGES.md.
