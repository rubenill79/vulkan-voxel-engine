"""Reads what Tools/sampler.cpp wrote and says where each group of threads was: the busy samples of the main thread and of the workers by module and function, and the
functions of the game that were anywhere in the sampled stacks (a rough inclusive profile: the top of each stack is scanned for return addresses, so a stale one
sometimes counts).

    python -I Tools/profile_report.py samples.txt [path of Game.exe, for its symbols (nm is used: the build is not stripped)]
"""
import bisect
import collections
import glob
import os
import re
import struct
import subprocess
import sys

samples_path = sys.argv[1]
exe_path = sys.argv[2] if len(sys.argv) > 2 else str(__import__('pathlib').Path(__file__).resolve().parent.parent / 'build' / 'Game' / 'Game.exe')


def pe_exports(path):
    """RVA-sorted (rva, name) of a PE file's exports."""
    data = open(path, 'rb').read()
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    magic = struct.unpack_from('<H', data, pe + 24)[0]
    dd = pe + 24 + (112 if magic == 0x20B else 96)
    export_rva, export_size = struct.unpack_from('<II', data, dd)
    if export_rva == 0:
        return []
    nsec = struct.unpack_from('<H', data, pe + 6)[0]
    opt = struct.unpack_from('<H', data, pe + 20)[0]
    sec = pe + 24 + opt
    sections = []
    for i in range(nsec):
        vsize, vaddr, rsize, raddr = struct.unpack_from('<IIII', data, sec + 40 * i + 8)
        sections.append((vaddr, max(vsize, rsize), raddr))

    def off(rva):
        for vaddr, size, raddr in sections:
            if vaddr <= rva < vaddr + size:
                return rva - vaddr + raddr
        return None

    e = off(export_rva)
    n_funcs, n_names, addr_funcs, addr_names, addr_ords = struct.unpack_from('<IIIII', data, e + 20)
    funcs = struct.unpack_from('<%dI' % n_funcs, data, off(addr_funcs))
    names = struct.unpack_from('<%dI' % n_names, data, off(addr_names))
    ords = struct.unpack_from('<%dH' % n_names, data, off(addr_ords))
    result = []
    for i in range(n_names):
        name_off = off(names[i])
        end = data.index(b'\0', name_off)
        rva = funcs[ords[i]]
        if not (export_rva <= rva < export_rva + export_size):  # not a forwarder
            result.append((rva, data[name_off:end].decode('ascii', 'replace')))
    result.sort()
    return result


class Symbols:
    def __init__(self):
        self.tables = {}

    def exe(self, path):
        out = subprocess.run(['nm', '-C', '-n', '--defined-only', path], capture_output=True, text=True).stdout
        base = 0x140000000
        info = subprocess.run(['objdump', '-p', path], capture_output=True, text=True).stdout
        m = re.search(r'ImageBase\s+([0-9a-fA-F]+)', info)
        if m:
            base = int(m.group(1), 16)
        entries = []
        for line in out.splitlines():
            parts = line.split(None, 2)
            if len(parts) == 3 and parts[1] in 'TtWw':
                entries.append((int(parts[0], 16) - base, parts[2]))
        entries.sort()
        self.tables['Game.exe'] = ([e[0] for e in entries], [e[1] for e in entries])

    def dll(self, name):
        if name in self.tables:
            return
        candidates = [p for pattern in ('C:/Windows/System32/' + name, 'C:/Windows/System32/DriverStore/FileRepository/*/' + name, str(__import__('pathlib').Path(exe_path).parent / name))
                      for p in glob.glob(pattern)]
        entries = []
        if candidates:
            try:
                entries = pe_exports(candidates[0])
            except Exception:
                entries = []
        self.tables[name] = ([e[0] for e in entries], [e[1] for e in entries])

    def lookup(self, module, offset):
        if module not in self.tables:
            self.dll(module)
        keys, names = self.tables[module]
        i = bisect.bisect_right(keys, offset) - 1
        if i < 0:
            return module + '+?'
        if offset - keys[i] > 0x4000 and module != 'Game.exe':
            return '%s+0x%x' % (module, offset)
        return names[i]


symbols = Symbols()
symbols.exe(exe_path)

WAITS = ('NtWaitFor', 'ZwWaitFor', 'NtDelayExecution', 'NtYieldExecution', 'WaitForSingleObject', 'WaitForMultipleObjects', 'NtRemoveIoCompletion', 'NtWaitForAlertByThreadId',
         'RtlSleepConditionVariable', 'NtReleaseKeyedEvent', 'NtWaitForKeyedEvent', 'ZwDelayExecution', 'NtUserMsgWaitForMultipleObjectsEx', 'NtUserGetMessage',
         'NtUserWaitMessage', 'SleepEx', 'NtTestAlert', 'NtSignalAndWaitForSingleObject', 'GetQueuedCompletionStatus', 'NtUserMsgWait', 'NtWaitHighEventPair', 'ZwWaitForWorkViaWorkerFactory')

by_thread = collections.defaultdict(list)
for line in open(samples_path):
    parts = line.rstrip('\n').split('|')
    if len(parts) < 3 or not parts[2]:
        continue
    tid, name = parts[0], parts[1]
    frames = []
    for item in parts[2:]:
        module, _, off = item.rpartition('+')
        try:
            frames.append((module, int(off, 16)))
        except ValueError:
            pass
    group = 'Worker' if name.startswith('Worker') else name
    by_thread[group].append((tid, frames))

total_time = None


def describe(frames):
    return symbols.lookup(*frames[0]) if frames else '?'


def is_wait(func):
    return any(func.startswith(w) or w in func for w in WAITS)


print('thread groups (samples; busy = not inside a wait):')
groups = sorted(by_thread.items(), key=lambda kv: -len(kv[1]))
for name, samples in groups[:14]:
    busy = sum(1 for _, f in samples if not is_wait(describe(f)))
    threads = len({t for t, _ in samples})
    print('  %-22s threads %2d  samples %6d  busy %6d (%.0f%%)' % (name[:22], threads, len(samples), busy, 100.0 * busy / max(len(samples), 1)))

main_name = next((n for n, _ in groups if n.startswith('Main')), groups[0][0])
for name in [main_name, 'Worker']:
    samples = by_thread.get(name, [])
    if not samples:
        continue
    busy = [(t, f) for t, f in samples if not is_wait(describe(f))]
    print('\n=== %s: %d samples, %d busy' % (name, len(samples), len(busy)))
    leaf = collections.Counter()
    leaf_module = collections.Counter()
    for _, f in busy:
        leaf[describe(f)] += 1
        leaf_module[f[0][0]] += 1
    print(' busy samples by module:', ', '.join('%s %.0f%%' % (m, 100.0 * c / len(busy)) for m, c in leaf_module.most_common(8)))
    print(' busy leaf functions:')
    for func, c in leaf.most_common(18):
        print('   %5.1f%%  %s' % (100.0 * c / len(busy), func[:110]))
    # Inclusive: the functions of Game.exe seen anywhere in the stack scan (once per sample).
    inclusive = collections.Counter()
    for _, f in busy:
        seen = set()
        for module, off in f:
            if module == 'Game.exe':
                seen.add(symbols.lookup(module, off))
        for s in seen:
            inclusive[s] += 1
    print(' inclusive (Game.exe functions anywhere in the sampled stack):')
    for func, c in inclusive.most_common(34):
        print('   %5.1f%%  %s' % (100.0 * c / len(busy), func[:110]))
    # Waits: which wait call, and the nearest function of the game above it. A wait that is a yield or a sleep(0) in a loop (a driver's spin) costs a whole core
    # although the thread is "waiting": the thread's own CPU time (the Threads window, QueryThreadCycleTime) is the check.
    waits = [(t, f) for t, f in samples if is_wait(describe(f))]
    if waits:
        print(' waits: %d samples (%.0f%% of the thread)' % (len(waits), 100.0 * len(waits) / len(samples)))
        wait_leaf = collections.Counter()
        wait_site = collections.Counter()
        for _, f in waits:
            leaf_name = describe(f)
            wait_leaf[leaf_name] += 1
            site = next((symbols.lookup(m, o) for m, o in f if m == 'Game.exe'), '?')
            wait_site[(leaf_name, site)] += 1
        for func, c in wait_leaf.most_common(8):
            print('   %5.1f%%  %s' % (100.0 * c / len(waits), func[:110]))
        print(' waiting where (call, then the nearest function of the game):')
        for (func, site), c in wait_site.most_common(14):
            print('   %5.1f%%  %s  <-  %s' % (100.0 * c / len(waits), func[:36], site[:90]))
