#!/usr/bin/env python3
"""Measure a local Windows x64 VNote Release build on an interactive desktop.

From the repository root (Python 3.11+, psutil, pywin32, Pillow >= 11.2.1):
  python scripts/e2e/benchmark_vnote_memory.py build --tabs 1 5 --close-tabs
  python scripts/e2e/benchmark_vnote_memory.py build --modes read --tabs 10 20 --hold 315

Requires Windows 10/11 with PROCESS_MEMORY_COUNTERS_EX2 support. Each launch uses
its own preseeded portable profile. Do not interact with the benchmark windows.
Desktop storage coordination files outside the profile remain owned by VNote.
CSV contains individual process samples in bytes. JSON uses a complete sample
nearest median total private working set, not independently selected per-PID peaks.
GPU process private RAM is not VRAM; WDDM counters are separate and optional.
"""

import argparse
import csv
import ctypes as ct
import hashlib
import json
import os
import platform
import re
import shutil
import subprocess
import tempfile
import time
import uuid
import winreg
from contextlib import closing
from pathlib import Path

from PIL import ImageGrab
import psutil
import win32api
import win32con
import win32gui
import win32pdh
import win32process


class MemoryCounters(ct.Structure):
    # PROCESS_MEMORY_COUNTERS_EX2 (psapi.h)
    _fields_ = [('cb', ct.c_uint32), ('faults', ct.c_uint32),
                ('peak_ws', ct.c_size_t), ('ws', ct.c_size_t),
                ('pool_quotas', ct.c_size_t * 4), ('pagefile', ct.c_size_t),
                ('peak_pagefile', ct.c_size_t), ('private', ct.c_size_t),
                ('private_ws', ct.c_size_t), ('shared_commit', ct.c_uint64)]


memory_info = ct.WinDLL('kernel32', use_last_error=True).K32GetProcessMemoryInfo
memory_info.argtypes = [ct.c_void_p, ct.POINTER(MemoryCounters), ct.c_uint32]
get_gui_resources = ct.windll.user32.GetGuiResources
get_gui_resources.argtypes = [ct.c_void_p, ct.c_uint32]
MODES = ('idle', 'notebook', 'text', 'edit', 'read', 'preview')
FIELDS = ('case', 'phase', 'elapsed_ms', 'pid', 'role', 'private_ws', 'private', 'ws',
          'peak_ws', 'threads', 'handles', 'gdi')
SIZE = (1600, 900)


def check_startup_registration():
    key = r'Software\Microsoft\Windows\CurrentVersion\Run'
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key) as handle:
            winreg.QueryValueEx(handle, 'VNote')
    except FileNotFoundError:
        return
    raise RuntimeError('VNote startup registration exists; use a disposable Windows account')


def runtime(build):
    cache = (build / 'CMakeCache.txt').read_text(encoding='utf-8')
    if not re.search(r'^CMAKE_BUILD_TYPE:STRING=Release$', cache, re.M):
        raise ValueError('Expected a single-config Release build')
    qt = Path(re.search(r'^Qt6_DIR:PATH=(.+)$', cache, re.M)[1]).parents[2]
    helper = qt / 'bin/QtWebEngineProcess.exe'
    if not helper.is_file():
        raise FileNotFoundError(helper)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('QT_', 'QTWEBENGINE_', 'VNOTE_'))}
    env.update(PATH=os.pathsep.join([str(qt / 'bin'), str(build / 'bin'), env['PATH']]),
               QT_QPA_PLATFORM_PLUGIN_PATH=str(qt / 'plugins/platforms'),
               QTWEBENGINEPROCESS_PATH=str(helper), VNOTE_LOG_RULES='vnote.perf.noteopen.info=true')
    return env


def deploy(source, root):
    for name in ('vnote.exe', 'vnote_extra.rcc', 'qt.conf', 'VTextEdit.dll', 'vtextedit_typst.dll'):
        shutil.copyfile(source / name, root / name)
    (root / 'config/app').mkdir(parents=True)
    (root / 'config/local').mkdir()
    return root / 'vnote.exe'


def write_json(path, data):
    path.write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8')


def seed(root, version, mode, count):
    # Matching the executable's exact version prevents first-run setup from
    # creating/opening Documents/vnote_notebook. Never launch an unseeded GUI.
    write_json(root / 'config/app/vnotex.json', {
        'metadata': {'version': version},
        'core': {'locale': 'en_US', 'checkForUpdatesOnStart': False, 'toolTipsEnabled': False,
                 'shortcuts': {'CloseAllTabs': 'F8', 'Global_WakeUp': ''}},
        'editor': {'markdown_editor': {'editViewMode': 'editpreview' if mode == 'preview'
                                       else 'editonly'}},
    })
    local = root / 'config/local'
    write_json(local / 'session.json', {
        'core': {'startOnSystemStartup': False, 'minimizeToSystemTray': False,
                 'systemTitleBar': True, 'todoStickerFilePath': (root / 'scratch.todo').as_posix()},
        'editor': {'hasConfirmedMarkdownEditorConcealment': True},
    })
    if mode == 'notebook':
        book = root / 'notes'
        shutil.copytree('src/data/extra/default-notebook', book)
        config = book / 'vx_notebook/config.json'
        data = json.loads(config.read_text(encoding='utf-8'))
        data['id'] = str(uuid.uuid4())
        write_json(config, data)
        write_json(local / 'vxsession.json', {'notebooks': [
            {'id': data['id'], 'type': 'bundled', 'rootFolder': book.as_posix()}]})
    paths = []
    for i in range(count):
        path = root / f'note-{i:03}.{"txt" if mode == "text" else "md"}'
        path.write_text(f'# Memory benchmark {i:03}\n\n' +
                        'A short paragraph with **bold** and `code`.\n\n' * 24,
                        encoding='utf-8', newline='\n')
        paths.append(path)
    return paths


def main_window(pid):
    windows = []

    def collect(hwnd, _):
        if (win32process.GetWindowThreadProcessId(hwnd)[1] == pid and
                win32gui.IsWindowVisible(hwnd) and 'VNote' in win32gui.GetWindowText(hwnd)
                and not win32gui.GetWindow(hwnd, win32con.GW_OWNER)):
            windows.append(hwnd)

    win32gui.EnumWindows(collect, None)
    if len(windows) != 1 or not win32gui.IsWindowEnabled(windows[0]):
        raise RuntimeError(f'Expected one enabled VNote main window for {pid}, got {windows}')
    return windows[0]


def role(process, root):
    if process == root:
        return 'main'
    if process.name().lower() != 'qtwebengineprocess.exe':
        return process.name()
    return next((arg[7:] for arg in process.cmdline() if arg.startswith('--type=')), 'webengine')


def snapshot(root):
    rows = []
    for process in [root, *root.children(recursive=True)]:
        try:
            with process.oneshot(), closing(win32api.OpenProcess(0x1000, False, process.pid)) as handle:
                counters = MemoryCounters()
                counters.cb = ct.sizeof(counters)
                if not memory_info(int(handle), ct.byref(counters), counters.cb):
                    raise ct.WinError(ct.get_last_error())
                if counters.private_ws > counters.ws or (process == root and not counters.private_ws):
                    raise RuntimeError('Invalid private working set; check Windows EX2 support')
                rows.append(dict(pid=process.pid, role=role(process, root),
                                 private_ws=counters.private_ws, private=counters.private,
                                 ws=counters.ws, peak_ws=counters.peak_ws,
                                 threads=process.num_threads(), handles=process.num_handles(),
                                 gdi=get_gui_resources(int(handle), 0)))
        except (psutil.NoSuchProcess, OSError, win32api.error):
            if process == root or process.is_running():
                raise
    return rows


def gpu_memory(pids):
    # WDDM accounts for shared allocations too. Do not add these to private RAM.
    query = win32pdh.OpenQuery()
    try:
        counters = {kind: win32pdh.AddEnglishCounter(
            query, rf'\GPU Process Memory(*)\{kind} Usage') for kind in ('Dedicated', 'Shared')}
        win32pdh.CollectQueryData(query)
        totals = {}
        for kind, counter in counters.items():
            values = win32pdh.GetFormattedCounterArray(counter, win32pdh.PDH_FMT_LARGE)
            matches = [n for instance, n in values.items()
                       if instance.startswith('pid_') and int(instance.split('_')[1]) in pids]
            totals[kind] = sum(matches) if matches else None
        return totals
    except win32pdh.error as error:
        return {'unavailable': str(error)}
    finally:
        win32pdh.CloseQuery(query)


def totals(rows):
    return {k: sum(row[k] for row in rows) for k in ('private_ws', 'private')}


def measure(process, log, case, mode, count, writer, output, args, started):
    root = psutil.Process(process.pid)
    peaks = {'private_ws': 0, 'private': 0}

    def sample(phase):
        if process.poll() is not None:
            raise RuntimeError(f'VNote exited during {case}: {process.returncode}')
        elapsed = round((time.monotonic() - started) * 1000)
        rows = snapshot(root)
        for row in rows:
            writer.writerow(dict(case=case, phase=phase, elapsed_ms=elapsed, **row))
        total = totals(rows)
        for key in peaks:
            peaks[key] = max(peaks[key], total[key])
        return dict(elapsed_ms=elapsed, processes=rows, **total)

    def monitor(phase, seconds):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            sample(phase)
            time.sleep(0.2)

    def plateau(phase):
        samples = []
        for _ in range(5):
            samples.append(sample(phase))
            time.sleep(0.2)
        selected = sorted(samples, key=lambda s: s['private_ws'])[len(samples) // 2]
        selected['gpu_bytes'] = gpu_memory({r['pid'] for r in selected['processes']})
        selected['private_ws_range'] = [f(s['private_ws'] for s in samples) for f in (min, max)]
        hwnd = main_window(root.pid)
        x, y, right, bottom = win32gui.GetWindowRect(hwnd)
        if (right - x, bottom - y) != SIZE or win32gui.IsIconic(hwnd):
            raise RuntimeError('Benchmark window resized or minimized')
        if args.capture and phase == 'loaded':
            ImageGrab.grab(window=hwnd).save(output / f'{case}-{phase}.png')
        print(f"{case} {phase}: {selected['private_ws']/2**20:.1f} MiB private WS, "
              f"{selected['private']/2**20:.1f} MiB commit, {len(selected['processes'])} processes",
              flush=True)
        return selected

    readers = count if mode in ('read', 'preview') else 0
    positioned = False
    while True:
        sample('startup')
        text = log.read_text(encoding='utf-8', errors='replace')
        if '[startup] stage=post_init_finished' in text and not positioned:
            win32gui.MoveWindow(main_window(root.pid), 40, 40, *SIZE, True)
            positioned = True
        if positioned and text.count('markdown.document_ready') >= readers:
            break
        if time.monotonic() - started > 45:
            raise TimeoutError(f'Startup or rendering incomplete: {log}')
        time.sleep(0.1)
    monitor('settling', args.settle)
    text = log.read_text(encoding='utf-8', errors='replace')
    opened = re.findall(r'trace=(\d+) .*scope=view.create_window stage=open_settings_done', text)
    rendered = re.findall(r'trace=(\d+) .*event=async stage=markdown.document_ready', text)
    if (len(opened) != count or len(set(opened)) != count or
            sorted(rendered) != (sorted(opened) if readers else []) or
            'Application version changed from' in text or 'FirstRunController:' in text):
        raise RuntimeError(f'Unexpected tab count, mode or first-run setup: {log}')
    modules = {Path(m.path).name.lower() for m in root.memory_maps()}
    if not {'vtextedit.dll', 'vtextedit_typst.dll', 'qt6webenginecore.dll'} <= modules:
        raise RuntimeError('Missing Qt/editor runtime modules')
    result = {'mode': mode, 'tabs': count, 'ready_readers': readers, 'loaded': plateau('loaded')}
    if not any(r['role'] == 'renderer' for r in result['loaded']['processes']):
        raise RuntimeError('No WebEngine renderer after warm-up')
    if args.hold:
        monitor('hold', args.hold)
        result['held'] = plateau('held')
    if count and args.close_tabs:
        # Private fixture shortcut; never send desktop-wide keyboard input.
        hwnd = main_window(root.pid)
        start = log.stat().st_size
        scan = win32api.MapVirtualKey(win32con.VK_F8, 0) << 16
        win32gui.PostMessage(hwnd, win32con.WM_KEYDOWN, win32con.VK_F8, scan | 1)
        win32gui.PostMessage(hwnd, win32con.WM_KEYUP, win32con.VK_F8, scan | 0xC0000001)
        monitor('closing', args.settle)
        # Shutdown also removes buffers. Require removal while the UI is still
        # running, before measuring recovery. Home can add a virtual buffer.
        with log.open('rb') as stream:
            stream.seek(start)
            removed = set(re.findall(rb'Removed buffer from workspace: .*buf_id=([\w-]+)',
                                     stream.read()))
        if len(removed) < count:
            raise RuntimeError(f'Close All Tabs did not finish: {log}')
        result['closed'] = plateau('closed')
    result['sampled_peak'] = peaks
    return result


def run_case(source, env, output, writer, case, mode, count, args, version):
    root = Path(tempfile.mkdtemp(prefix='mem-', dir=source.parent))
    exe = deploy(source, root)
    paths = seed(root, version, mode, count)
    log = output / f'{case}.log'
    flag = '--read-mode' if mode == 'read' else '--edit-mode'
    check_startup_registration()
    with log.open('wb') as stderr:
        started = time.monotonic()
        process = subprocess.Popen([exe, '--no-single-instance', '--log-stderr', flag, *paths],
                                   cwd=root, env=env, stdout=subprocess.DEVNULL, stderr=stderr)
        try:
            result = measure(process, log, case, mode, count, writer, output, args, started)
        finally:
            try:
                # Sampling can fail before the main window exists. Allow the
                # owned application to finish starting so it can quit normally.
                deadline = time.monotonic() + 45
                while process.poll() is None and time.monotonic() < deadline:
                    if b'[startup] stage=post_init_finished' in log.read_bytes():
                        break
                    time.sleep(0.2)
                if process.poll() is None:
                    win32gui.PostMessage(main_window(process.pid), win32con.WM_CLOSE, 0, 0)
                    process.wait(timeout=30)
            finally:
                check_startup_registration()
    if process.returncode:
        raise RuntimeError(f'VNote exited with {process.returncode}: {log}')
    session = json.loads((root / 'config/local/vxsession.json').read_text(encoding='utf-8'))
    expected = set() if args.close_tabs else {p.name for p in paths}
    if {Path(b['filePath']).name for b in session.get('buffers', [])} != expected:
        raise RuntimeError(f'Unexpected persisted open buffers: {root}')
    if len(session.get('notebooks', [])) != int(mode == 'notebook'):
        raise RuntimeError(f'Unexpected notebook registration: {root}')
    shutil.rmtree(root)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('build', type=Path)
    parser.add_argument('--modes', nargs='+', choices=MODES, default=MODES)
    parser.add_argument('--tabs', nargs='+', type=int, default=[1, 5])
    parser.add_argument('--repeat', type=int, default=1)
    parser.add_argument('--settle', type=int, default=3, help='Seconds before each sampling window')
    parser.add_argument('--hold', type=int, default=0, help='Seconds before an additional sample window')
    parser.add_argument('--close-tabs', action='store_true', help='Measure recovery via Close All Tabs')
    parser.add_argument('--capture', action='store_true', help='Capture each loaded window')
    args = parser.parse_args()
    if min(args.tabs) < 1 or args.repeat < 1 or args.settle < 2 or args.hold < 0:
        parser.error('Require positive tabs/repeat, settle >= 2 and hold >= 0')
    if len(set(args.tabs)) != len(args.tabs) or len(set(args.modes)) != len(args.modes):
        parser.error('Duplicate scenarios; use --repeat instead')
    if not ct.windll.user32.SetThreadDpiAwarenessContext(ct.c_void_p(-4)):
        raise RuntimeError('Cannot measure window size in physical pixels')
    build = args.build.resolve(strict=True)
    env = runtime(build)
    check_startup_registration()
    with tempfile.TemporaryDirectory(prefix='release-', dir=build) as tmp:
        source = Path(tmp)
        exe = deploy(build / 'src', source)
        info = subprocess.check_output([exe, '--version'], env=env, cwd=tmp, timeout=15, text=True)
        version = re.fullmatch(r'\S+ (\d+\.\d+\.\d+)', info.strip())[1]
        check_startup_registration()
        with exe.open('rb') as binary:
            digest = hashlib.file_digest(binary, 'sha256').hexdigest()
        benchmark(source, env, args, version, digest)


def benchmark(source, env, args, version, digest):
    output = Path(tempfile.mkdtemp(prefix='memory-', dir=args.build))
    print(f'VNote {version}: {output}', flush=True)
    report = {'version': version, 'sha256': digest, 'windows': platform.version(),
              'window_px': SIZE, 'settle_seconds': args.settle, 'hold_seconds': args.hold,
              'cases': {}}
    with (output / 'samples.csv').open('w', encoding='utf-8', newline='') as file:
        writer = csv.DictWriter(file, fieldnames=FIELDS)
        writer.writeheader()
        for repeat in range(1, args.repeat + 1):
            for mode in args.modes:
                for count in ([0] if mode in ('idle', 'notebook') else args.tabs):
                    key = f'{mode}-{count}-{repeat}'
                    report['cases'][key] = run_case(source, env, output, writer, key, mode, count,
                                                    args, version)
                    file.flush()
                    write_json(output / 'summary.json', report)


if __name__ == '__main__':
    main()
