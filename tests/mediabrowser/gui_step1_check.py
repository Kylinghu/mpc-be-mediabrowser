#!/usr/bin/env python3
"""MPC-BE Media Browser Step 1 - automated interaction smoke check.

Launches the freshly built player with a portable INI (feature enabled),
drives the mouse/keyboard through ctypes and asserts the Step 1 acceptance
behaviours that do not need HDR / Lossless Scaling hardware.

Run:  python -B tests/mediabrowser/gui_step1_check.py
"""
import ctypes
import ctypes.wintypes as wt
import os
import subprocess
import sys
import time
import tempfile
import shutil
import struct
from pathlib import Path

user32 = ctypes.windll.user32
user32.SetProcessDPIAware()  # match the player's physical coordinates on scaled displays
# Full-width signatures: tree item handles are 64-bit pointers, ctypes must not
# truncate them to 32-bit signed ints on return or pass-through.
user32.SendMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
user32.SendMessageW.restype = ctypes.c_longlong
user32.GetDlgItem.argtypes = [wt.HWND, ctypes.c_int]
user32.GetDlgItem.restype = wt.HWND


class SCROLLINFO(ctypes.Structure):
    _fields_ = [
        ("cbSize", wt.UINT), ("fMask", wt.UINT), ("nMin", ctypes.c_int),
        ("nMax", ctypes.c_int), ("nPage", wt.UINT), ("nPos", ctypes.c_int),
        ("nTrackPos", ctypes.c_int),
    ]


GW_OWNER = 4
WM_CLOSE = 0x0010
WM_KEYDOWN = 0x0100
WM_MOUSEWHEEL = 0x020A
TBM_GETPOS = 0x0400
IDC_VOLUME_SLIDER = 10341  # CVolumeCtrl::Create uses IDC_SLIDER1
WM_COMMAND = 0x0111
WM_SYSCOMMAND = 0x0112
SC_MINIMIZE = 0xF020
SC_RESTORE = 0xF120
VK_ESCAPE = 0x1B
LEFTDOWN = 0x0002
LEFTUP = 0x0004
WHEEL = 0x0800
SIF_ALL = 0x17
SB_VERT = 1
TVM_GETNEXTITEM = 0x110A
TVM_EXPAND = 0x1102
TVM_SELECTITEM = 0x110B
TVM_GETITEMSTATE = 0x1127
TVM_GETITEMW = 0x113E
TVE_EXPAND = 2
TVGN_ROOT, TVGN_NEXT, TVGN_CHILD, TVGN_CARET = 0, 1, 4, 9
VK_F5 = 0x74
VK_DELETE = 0x2E
VK_RETURN = 0x0D
WM_SETTEXT = 0x000C
TVM_EDITLABELW = 0x1141
TVM_ENDEDITLABELNOW = 0x1116
TVIS_BOLD = 0x0010
ID_FILE_CLOSEMEDIA = 803
IDC_PLAYLIST = 10602
LVM_GETITEMCOUNT = 0x1004
ID_TOGGLE = 1205      # ID_VIEW_MEDIABROWSER_TOGGLE
ID_ENABLE = 1204      # ID_VIEW_MEDIABROWSER_ENABLE

SMOKE_INI = ("[Settings]\r\nMediaBrowserEnabled=1\r\nMediaBrowserWidthDIP=340\r\n"
             "MediaBrowserRootCount=3\r\n"
             "MediaBrowserRoot0=%s\r\nMediaBrowserRootName0=Primary\r\n"
             "MediaBrowserRoot1=%s\r\nMediaBrowserRootName1=Secondary\r\n"
             "MediaBrowserRoot2=%s\r\nMediaBrowserRootName2=Offline\r\n"
             "[Audio]\r\nVolume=50\r\n")

def make_smoke_fixture(root):
    """Local media-named fixture tree: 40 root files + 3 folders x 12 files."""
    import os as _os
    _os.makedirs(root, exist_ok=True)
    for i in range(1, 41):
        open(_os.path.join(root, "根目录影片 %02d [1080p].mkv" % i), "w").close()
    for name in ("notes.txt", "audio.mp3", "subtitles.srt"):
        open(_os.path.join(root, name), "w").close()
    for sub in ("剧集 A", "剧集 B", "剧场版"):
        d = _os.path.join(root, sub)
        _os.makedirs(d, exist_ok=True)
        for i in range(1, 13):
            open(_os.path.join(d, "%s 第%02d话 测试条目 [1080p].mkv" % (sub, i)), "w").close()

results = []


def check(name, ok, detail=""):
    results.append((name, bool(ok), detail))
    print(("PASS " if ok else "FAIL ") + name + ((" | " + detail) if detail else ""))


def enum_windows(cb):
    user32.EnumWindows(ctypes.WINFUNCTYPE(ctypes.c_bool, wt.HWND, wt.LPARAM)(cb), 0)


def enum_children(hwnd, cb):
    user32.EnumChildWindows(hwnd, ctypes.WINFUNCTYPE(ctypes.c_bool, wt.HWND, wt.LPARAM)(cb), 0)


def get_main_frame(pid):
    """The main frame is the visible top-level window whose class is 'MPC-BE'."""
    found = []

    def cb(hwnd, _):
        owner_pid = wt.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner_pid))
        if owner_pid.value != pid:
            return True
        buf = ctypes.create_unicode_buffer(64)
        user32.GetClassNameW(hwnd, buf, 64)
        if buf.value == "MPC-BE" and user32.IsWindowVisible(hwnd):
            found.append(hwnd)
        return True

    enum_windows(cb)
    return found[0] if found else None


def get_owned_popups(main_hwnd):
    found = []

    def cb(hwnd, _):
        if user32.GetWindow(hwnd, GW_OWNER) == main_hwnd:
            found.append(hwnd)
        return True

    enum_windows(cb)
    return found


def rect_of(hwnd):
    rc = wt.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(rc))
    return rc


def client_rect_screen(hwnd):
    rc = wt.RECT()
    user32.GetClientRect(hwnd, ctypes.byref(rc))
    tl = wt.POINT(rc.left, rc.top)
    br = wt.POINT(rc.right, rc.bottom)
    user32.ClientToScreen(hwnd, ctypes.byref(tl))
    user32.ClientToScreen(hwnd, ctypes.byref(br))
    return tl.x, tl.y, br.x, br.y


def move_cursor(x, y):
    user32.SetCursorPos(int(x), int(y))


def wait_visible(hwnd, timeout=0.9, frames=None):
    # The popup is stationary. Include the moving child in the stability test.
    tree = find_tree(hwnd)
    results_list = user32.GetDlgItem(hwnd, 3)
    end = time.monotonic() + timeout
    last = None
    stable_since = None
    while time.monotonic() < end:
        if user32.IsWindowVisible(hwnd):
            rc = rect_of(hwnd)
            body = results_list if user32.IsWindowVisible(results_list) else tree
            child = rect_of(body)
            geometry = (rc.left, rc.top, rc.right, rc.bottom, child.left, child.right)
            if frames is not None:
                bounds = wt.RECT()
                region = user32.GetWindowRgnBox(hwnd, ctypes.byref(bounds))
                frames.append(geometry + (region,))
            if geometry != last:
                last, stable_since = geometry, time.monotonic()
            elif time.monotonic() - stable_since >= 0.10:
                return True
        else:
            last, stable_since = None, None
        time.sleep(0.01)
    return False


def wait_hidden(hwnd, timeout=1.2):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if not user32.IsWindowVisible(hwnd):
            return True
        time.sleep(0.01)
    return False


def post_command(hwnd, cmd_id):
    user32.PostMessageW(hwnd, WM_COMMAND, cmd_id, 0)


def find_drawer(main_hwnd):
    """The drawer is the owned popup that hosts a SysTreeView32 child."""
    for hwnd in get_owned_popups(main_hwnd):
        buf = ctypes.create_unicode_buffer(64)
        user32.GetClassNameW(hwnd, buf, 64)
        if not buf.value.startswith("Afx:"):
            continue
        if find_tree(hwnd):
            return hwnd
    return None


def find_tree(drawer_hwnd):
    tree = []

    def cb(hwnd, _):
        buf = ctypes.create_unicode_buffer(64)
        user32.GetClassNameW(hwnd, buf, 64)
        if "SysTreeView32" in buf.value:
            tree.append(hwnd)
        return True

    enum_children(drawer_hwnd, cb)
    return tree[0] if tree else None


def find_volume_slider(main_hwnd):
    """Read MPC-BE's native CVolumeCtrl (CSliderCtrl), not the tree position."""
    matches = []

    def cb(hwnd, _):
        buf = ctypes.create_unicode_buffer(64)
        user32.GetClassNameW(hwnd, buf, 64)
        if (buf.value.lower() == "msctls_trackbar32"
                and user32.GetDlgCtrlID(hwnd) == IDC_VOLUME_SLIDER):
            matches.append(hwnd)
        return True

    enum_children(main_hwnd, cb)
    return matches[0] if len(matches) == 1 else None


def volume_position(hwnd):
    return int(user32.SendMessageW(hwnd, TBM_GETPOS, 0, 0))


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    exe_dir = os.path.abspath(os.path.join(here, "..", "..", "_bin", "mpc-be_x64"))
    exe = os.path.join(exe_dir, "mpc-be64.exe")
    ini = os.path.join(exe_dir, "mpc-be64.ini")
    assert os.path.isfile(exe), exe

    # Do not overwrite a live player's portable settings or send commands to
    # an existing single-instance process. Run this smoke check with MPC-BE closed.
    running = []

    def existing_player(hwnd, _):
        buf = ctypes.create_unicode_buffer(64)
        user32.GetClassNameW(hwnd, buf, 64)
        if buf.value == "MPC-BE":
            running.append(hwnd)
        return True

    enum_windows(existing_player)
    if running:
        raise RuntimeError("Close running MPC-BE instances before the smoke check")

    original_ini = None
    if os.path.isfile(ini):
        with open(ini, "rb") as f:
            original_ini = f.read()
    # Never create test files in a user-selected media library.
    fixture_dir = tempfile.mkdtemp(prefix="mpcbe-browser-smoke-")
    # Native playlist/history files are portable when the test INI exists.
    # Preserve original playlist files before any playback regression test.
    original_playlists = {p.name: p.read_bytes() for p in Path(exe_dir).glob('*.mpcpl')}
    fixture = os.path.join(fixture_dir, "primary")
    secondary = os.path.join(fixture_dir, "secondary")
    missing = os.path.join(fixture_dir, "offline")
    make_smoke_fixture(fixture)
    os.makedirs(secondary)
    for n in (1, 2, 10):
        open(os.path.join(secondary, "Episode%d.mkv" % n), "w").close()
    proc = None
    try:
        with open(ini, "w", encoding="utf-8", newline="") as f:
            f.write(SMOKE_INI % (fixture, secondary, missing))
        proc = subprocess.Popen([exe], cwd=exe_dir)
        run_checks(proc, fixture)
    finally:
        try:
            if proc is not None and proc.poll() is None:
                main_hwnd = get_main_frame(proc.pid)
                if main_hwnd:
                    user32.PostMessageW(main_hwnd, WM_CLOSE, 0, 0)
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
        finally:
            if original_ini is not None:
                with open(ini, "wb") as f:
                    f.write(original_ini)
            elif os.path.isfile(ini):
                os.remove(ini)
            for p in Path(exe_dir).glob('*.mpcpl'):
                if p.name not in original_playlists:
                    p.unlink()
            for name, data in original_playlists.items():
                (Path(exe_dir) / name).write_bytes(data)
            shutil.rmtree(fixture_dir, ignore_errors=True)

    failed = [r for r in results if not r[1]]
    print("\n%d checks, %d failed" % (len(results), len(failed)))
    for name, ok, detail in failed:
        print("  FAILED:", name, detail)
    sys.exit(1 if failed else 0)


class TVITEMW(ctypes.Structure):
    _fields_ = [
        ("mask", wt.UINT), ("hItem", ctypes.c_void_p),
        ("state", wt.UINT), ("stateMask", wt.UINT),
        ("pszText", ctypes.c_void_p), ("cchTextMax", ctypes.c_int),
        ("iImage", ctypes.c_int), ("iSelectedImage", ctypes.c_int),
        ("cChildren", ctypes.c_int), ("lParam", ctypes.c_ssize_t),
    ]


def tree_text(tree, item):
    """Read a native tree label with memory in the target process (TVM_GETITEMW)."""
    k32 = ctypes.windll.kernel32
    k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
    k32.OpenProcess.restype = wt.HANDLE
    k32.VirtualAllocEx.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_size_t, wt.DWORD, wt.DWORD]
    k32.VirtualAllocEx.restype = ctypes.c_void_p
    k32.VirtualFreeEx.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_size_t, wt.DWORD]
    k32.WriteProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]
    k32.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]
    k32.CloseHandle.argtypes = [wt.HANDLE]
    pid = wt.DWORD()
    user32.GetWindowThreadProcessId(tree, ctypes.byref(pid))
    process = k32.OpenProcess(0x0008 | 0x0010 | 0x0020, False, pid.value)
    if not process:
        raise OSError("OpenProcess for tree inspection failed")
    address = None
    try:
        text = ctypes.create_unicode_buffer(2048)
        size = ctypes.sizeof(TVITEMW)
        address = k32.VirtualAllocEx(process, None, size + ctypes.sizeof(text), 0x3000, 4)
        if not address:
            raise OSError("VirtualAllocEx for tree inspection failed")
        data = TVITEMW(mask=1, hItem=item, pszText=address + size, cchTextMax=len(text))
        if not k32.WriteProcessMemory(process, address, ctypes.byref(data), size, None):
            raise OSError("WriteProcessMemory for tree inspection failed")
        if not user32.SendMessageW(tree, TVM_GETITEMW, 0, address):
            return ""
        if not k32.ReadProcessMemory(process, address + size, text, ctypes.sizeof(text), None):
            raise OSError("ReadProcessMemory for tree inspection failed")
        return text.value
    finally:
        if address:
            k32.VirtualFreeEx(process, address, 0, 0x8000)
        k32.CloseHandle(process)


def tree_children(tree, parent=0):
    item = user32.SendMessageW(tree, TVM_GETNEXTITEM, TVGN_CHILD if parent else TVGN_ROOT, parent)
    rows = []
    while item:
        rows.append(item)
        item = user32.SendMessageW(tree, TVM_GETNEXTITEM, TVGN_NEXT, item)
    return rows


def wait_for(predicate, timeout=3.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if predicate():
            return True
        time.sleep(0.025)
    return False


def check_async_tree(tree, fixture):
    roots = tree_children(tree)
    check("three persisted roots loaded without enumerating all", len(roots) == 3)
    if len(roots) != 3:
        return
    first, second, offline = roots
    check("root display names and order preserved", [tree_text(tree, r) for r in roots] == ["Primary", "Secondary", "Offline"])
    check("first root lazily enumerated", wait_for(lambda: len(tree_children(tree, first)) == 43 and all(tree_text(tree, x) not in ("正在加载…", "Loading…") for x in tree_children(tree, first))))
    children = tree_children(tree, first)
    check("unexpanded second root remains placeholder", [tree_text(tree, x) for x in tree_children(tree, second)] in (["展开以加载"], ["Expand to load"]))
    if len(children) != 43:
        return
    names = [tree_text(tree, item) for item in children]
    check("non-video files filtered", not any(name in names for name in ("notes.txt", "audio.mp3", "subtitles.srt")))
    check("directories listed before media files", all(not name.endswith(".mkv") for name in names[:3]) and all(name.endswith(".mkv") for name in names[3:]))
    folder = children[0]
    user32.SendMessageW(tree, TVM_EXPAND, TVE_EXPAND, folder)
    check("folder expands asynchronously", wait_for(lambda: len(tree_children(tree, folder)) == 12 and all(tree_text(tree, x).endswith(".mkv") for x in tree_children(tree, folder))))
    user32.SendMessageW(tree, TVM_EXPAND, TVE_EXPAND, second)
    check("independent root expands asynchronously", wait_for(lambda: [tree_text(tree, x) for x in tree_children(tree, second)] == ["Episode1.mkv", "Episode2.mkv", "Episode10.mkv"]))
    user32.SendMessageW(tree, TVM_EXPAND, TVE_EXPAND, offline)
    check("missing root reports access error", wait_for(lambda: any(tree_text(tree, x).startswith(("无法访问", "Cannot access")) for x in tree_children(tree, offline))))
    # Reconcile an actual on-disk change. The root and an existing child must
    # retain their handles; the unrelated second root must not be rebuilt.
    old_children = set(children)
    new_file = os.path.join(fixture, "new episode 99.mkv")
    open(new_file, "w").close()
    user32.SendMessageW(tree, TVM_SELECTITEM, TVGN_CARET, first)
    user32.PostMessageW(tree, WM_KEYDOWN, VK_F5, 0)
    check("F5 discovers new file", wait_for(lambda: len(tree_children(tree, first)) == 44 and "new episode 99.mkv" in [tree_text(tree, x) for x in tree_children(tree, first)] and all(tree_text(tree, x) not in ("正在加载…", "Loading…") for x in tree_children(tree, first))))
    check("refresh retains existing handles", old_children.issubset(set(tree_children(tree, first))))
    check("refresh retains other roots", tree_children(tree) == roots)
    os.remove(new_file)
    user32.PostMessageW(tree, WM_KEYDOWN, VK_F5, 0)
    check("F5 removes deleted file", wait_for(lambda: len(tree_children(tree, first)) == 43 and set(tree_children(tree, first)) == old_children))
    check("refresh retains expanded child directory", len(tree_children(tree, folder)) == 12)

    # Continuous appends must not indefinitely defer notification of another file.
    incoming = Path(fixture) / "in progress.part"
    added = Path(fixture) / "incoming episode.mkv"
    with incoming.open("wb") as stream:
        added.touch()
        def discovered():
            stream.write(b"x")
            stream.flush()
            return child_named(tree, first, added.name)
        check("new video appears during ongoing writes without F5", wait_for(discovered))
    added.unlink()
    incoming.unlink()
    check("watch removes a vanished video", wait_for(lambda: not child_named(tree, first, added.name)))


def child_named(tree, parent, name):
    for item in tree_children(tree, parent):
        if tree_text(tree, item) == name:
            return item
    return None


def rename_item(tree, item, name):
    user32.SendMessageW(tree, TVM_SELECTITEM, TVGN_CARET, item)
    edit = user32.SendMessageW(tree, TVM_EDITLABELW, 0, item)
    if not edit:
        return False
    text = ctypes.create_unicode_buffer(name)
    user32.SendMessageW(edit, WM_SETTEXT, 0, ctypes.addressof(text))
    user32.SendMessageW(tree, TVM_ENDEDITLABELNOW, 0, 0)
    return True


def cancel_delete_dialog(pid):
    found = []
    def cb(hwnd, _):
        owner_pid = wt.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner_pid))
        if owner_pid.value != pid:
            return True
        buf = ctypes.create_unicode_buffer(64)
        user32.GetClassNameW(hwnd, buf, 64)
        if buf.value != "#32770":
            return True
        title = ctypes.create_unicode_buffer(128)
        user32.GetWindowTextW(hwnd, title, 128)
        if title.value in ("媒体浏览器", "Media Browser") and user32.GetDlgItem(hwnd, 7):
            found.append(hwnd)
        return True
    enum_windows(cb)
    if found:
        user32.PostMessageW(found[0], WM_COMMAND, 7, 0)  # IDNO
        return True
    return False


def check_file_operations(proc, tree, fixture):
    root = tree_children(tree)[0]
    old_name = "根目录影片 01 [1080p].mkv"
    new_name = "renamed episode 01.mkv"
    old = child_named(tree, root, old_name)
    check("rename target found", bool(old))
    if not old:
        return
    old_sub = os.path.join(fixture, os.path.splitext(old_name)[0] + ".en.srt")
    new_sub = os.path.join(fixture, os.path.splitext(new_name)[0] + ".en.srt")
    unrelated = os.path.join(fixture, os.path.splitext(old_name)[0] + "-unrelated.srt")
    extra = [(Path(fixture) / (Path(old_name).stem + suffix), Path(fixture) / (Path(new_name).stem + suffix))
             for suffix in (".zh-Hans-CN.ass", ".big5.srt")]
    for sidecar in (old_sub, unrelated, *(a for a, _ in extra)):
        with open(sidecar, "w", encoding="utf-8") as stream:
            stream.write("1\n00:00:00,000 --> 00:00:01,000\nTest\n")
    check("native file rename editor opens", rename_item(tree, old, new_name))
    check("associated subtitle renamed", wait_for(lambda: os.path.isfile(new_sub) and not os.path.exists(old_sub)))
    check("qualified Chinese subtitles follow rename", all(b.is_file() and not a.exists() for a, b in extra))
    check("unrelated subtitle preserved", os.path.isfile(unrelated))
    check("rename changes actual disk filename",
          wait_for(lambda: os.path.isfile(os.path.join(fixture, new_name))
                   and not os.path.exists(os.path.join(fixture, old_name))))
    check("rename refresh removes old tree node",
          wait_for(lambda: child_named(tree, root, new_name) and not child_named(tree, root, old_name)))
    renamed = child_named(tree, root, new_name)
    if not renamed:
        return
    user32.SendMessageW(tree, TVM_SELECTITEM, TVGN_CARET, renamed)
    user32.PostMessageW(tree, WM_KEYDOWN, VK_DELETE, 0)
    check("Delete offers explicit recycle confirmation", wait_for(lambda: cancel_delete_dialog(proc.pid)))
    time.sleep(0.2)
    check("cancelled recycle preserves actual file and node",
          os.path.isfile(os.path.join(fixture, new_name)) and bool(child_named(tree, root, new_name)))


def write_test_avi(path):
    """A valid 30-second uncompressed RGB AVI, no external encoder required."""
    w, h, fps, frames = 64, 48, 2, 60
    pixels = bytes((80, 110, 140)) * (w * h)
    def chunk(tag, data):
        return tag + struct.pack("<I", len(data)) + data + (b"\0" if len(data) % 2 else b"")
    def listing(tag, payload):
        return chunk(b"LIST", tag + payload)
    avih = struct.pack("<14I", 1000000 // fps, len(pixels) * fps, 0, 0x10,
                       frames, 0, 1, len(pixels), w, h, 0, 0, 0, 0)
    strh = struct.pack("<4s4sIHH8I4h", b"vids", b"DIB ", 0, 0, 0,
                       0, 1, fps, 0, frames, len(pixels), 0xffffffff, 0, 0, 0, w, h)
    strf = struct.pack("<IiiHHIIiiII", 40, w, h, 1, 24, 0, len(pixels), 0, 0, 0, 0)
    hdrl = listing(b"hdrl", chunk(b"avih", avih) + listing(b"strl", chunk(b"strh", strh) + chunk(b"strf", strf)))
    frame = chunk(b"00db", pixels)
    movi = listing(b"movi", frame * frames)
    idx = b"".join(struct.pack("<4sIII", b"00db", 0x10, 4 + i * len(frame), len(pixels)) for i in range(frames))
    data = b"AVI " + hdrl + movi + chunk(b"idx1", idx)
    Path(path).write_bytes(b"RIFF" + struct.pack("<I", len(data)) + data)


def check_real_playback(main_hwnd, drawer, tree, fixture):
    root = tree_children(tree)[0]
    name = "Smoke actual video.avi"
    write_test_avi(os.path.join(fixture, name))
    user32.SendMessageW(tree, TVM_SELECTITEM, TVGN_CARET, root)
    user32.PostMessageW(tree, WM_KEYDOWN, VK_F5, 0)
    check("real video appears after refresh", wait_for(lambda: child_named(tree, root, name)))
    item = child_named(tree, root, name)
    if not item:
        return
    user32.SendMessageW(tree, TVM_SELECTITEM, TVGN_CARET, item)
    user32.PostMessageW(tree, WM_KEYDOWN, VK_RETURN, 0)
    check("native playback loads generated AVI and highlights it",
          wait_for(lambda: bool(user32.SendMessageW(tree, TVM_GETITEMSTATE, item, TVIS_BOLD) & TVIS_BOLD), 8.0))
    lists = []
    def cb(hwnd, _):
        buf = ctypes.create_unicode_buffer(64)
        user32.GetClassNameW(hwnd, buf, 64)
        if buf.value == "SysListView32" and user32.GetDlgCtrlID(hwnd) == IDC_PLAYLIST:
            lists.append(hwnd)
        return True
    enum_children(main_hwnd, cb)
    check("single-file play uses native queue",
          len(lists) == 1 and user32.SendMessageW(lists[0], LVM_GETITEMCOUNT, 0, 0) == 1)
    post_command(main_hwnd, ID_FILE_CLOSEMEDIA)
    check("closing actual media clears playing highlight",
          wait_for(lambda: not (user32.SendMessageW(tree, TVM_GETITEMSTATE, item, TVIS_BOLD) & TVIS_BOLD), 5.0))


def check_large_folder(tree, drawer, fixture):
    root = tree_children(tree)[0]
    directory = Path(fixture) / "Large directory stress"
    directory.mkdir(exist_ok=True)
    for i in range(10000):
        (directory / ("Episode%d.mkv" % i)).touch()
    user32.SendMessageW(tree, TVM_SELECTITEM, TVGN_CARET, root)
    user32.PostMessageW(tree, WM_KEYDOWN, VK_F5, 0)
    check("stress directory discovered", wait_for(lambda: child_named(tree, root, directory.name), 5))
    folder = child_named(tree, root, directory.name)
    if not folder:
        return
    start = time.monotonic()
    user32.PostMessageW(tree, TVM_EXPAND, TVE_EXPAND, folder)
    # Observe completion by count without sending 10,000 per-row label reads.
    deadline = start + 30
    complete = False
    while time.monotonic() < deadline:
        total = user32.SendMessageW(tree, 0x1105, 0, 0)  # TVM_GETCOUNT
        if total >= 10000:
            rows = tree_children(tree, folder)
            if len(rows) == 10000 and tree_text(tree, rows[-1]) == "Episode9999.mkv":
                complete = True
                break
        time.sleep(0.1)
    check("10,000-entry scan and batched insertion", complete,
          "%.0fms, drawer visible=%s" % ((time.monotonic() - start) * 1000, bool(user32.IsWindowVisible(drawer))))
    if complete:
        check("large directory natural sort", tree_text(tree, rows[2]) == "Episode2.mkv")


def check_repeat_transitions(main_hwnd, drawer):
    # Shortcut transitions avoid mouse-motion variability. Keep the cursor
    # outside the drawer and report the worst complete-cycle time.
    worst = 0.0
    count = 0
    if user32.IsWindowVisible(drawer):
        post_command(main_hwnd, ID_TOGGLE)
        if not wait_hidden(drawer):
            check("repeat transition initial hide", False)
            return
    for _ in range(20):
        start = time.monotonic()
        post_command(main_hwnd, ID_TOGGLE)
        if not wait_visible(drawer, 0.8):
            break
        post_command(main_hwnd, ID_TOGGLE)
        if not wait_hidden(drawer, 0.8):
            break
        worst = max(worst, (time.monotonic() - start) * 1000)
        count += 1
    check("20 consecutive transitions", count == 20,
          "%d/20, worst complete cycle %.0fms (includes stability wait)" % (count, worst))


def run_checks(proc, fixture):
    time.sleep(6)
    main_hwnd = None
    for _ in range(50):
        main_hwnd = get_main_frame(proc.pid)
        if main_hwnd:
            break
        time.sleep(0.2)
    check("player started", main_hwnd is not None and user32.IsWindowVisible(main_hwnd))
    if not main_hwnd:
        return

    dw = find_drawer(main_hwnd)
    check("drawer window created at startup", dw is not None and user32.IsWindow(dw))
    if not dw:
        return

    # Leave a strip of desktop outside the view for real edge-crossing checks.
    sw, sh = user32.GetSystemMetrics(0), user32.GetSystemMetrics(1)
    print("Test desktop %d x %d" % (sw, sh))
    user32.MoveWindow(main_hwnd, 40, 30, min(1400, sw - 160), min(820, sh - 120), True)
    user32.SetForegroundWindow(main_hwnd)
    time.sleep(0.6)

    cl, ct, cr, cb = client_rect_screen(main_hwnd)
    band_x, band_y = cr - 3, (ct + cb) // 2 + 40
    # A point clearly OUTSIDE the drawer: the drawer spans at most the right
    # 60% of the view, so the 25% column is always safe.
    center_x = cl + (cr - cl) // 4

    # 1. edge trigger
    move_cursor(center_x, band_y)
    time.sleep(0.5)
    t0 = time.monotonic()
    move_cursor(band_x, band_y)
    while not user32.IsWindowVisible(dw) and time.monotonic() - t0 < 0.6:
        time.sleep(0.005)
    onset = (time.monotonic() - t0) * 1000
    opening = []
    shown = wait_visible(dw, 0.8, opening)
    settled = (time.monotonic() - t0) * 1000
    check("edge trigger shows drawer", shown, "onset=%.0fms, settled=%.0fms (includes 100ms stability wait)" % (onset, settled))
    check("edge trigger responds promptly", shown and onset <= 150, "onset=%.0fms" % onset)
    check("opening transition settles promptly", shown and settled <= 500,
          "includes 100ms stability observation: %.0fms" % settled)

    check("popup remains fixed while opening", shown and len({f[:4] for f in opening}) == 1)
    check("opening does not install a window region", shown and all(f[6] == 0 for f in opening))
    animating = wt.BOOL()
    if not user32.SystemParametersInfoW(0x1042, 0, ctypes.byref(animating), 0):
        raise ctypes.WinError()
    print("Client area animations:", bool(animating.value))
    if "--require-animation" in sys.argv:
        check("animated run has system animation enabled", animating.value)
    if animating.value:
        check("list slides into a stationary popup", shown and opening[0][4] > opening[-1][4])

    # 2. stays visible over the tree (child window)
    drc = rect_of(dw)
    tree = find_tree(dw)
    check("list is inside the popup at rest", tree and rect_of(tree).right == drc.right)
    move_cursor((drc.left + drc.right) // 2, (drc.top + drc.bottom) // 2)
    time.sleep(0.3)
    check("stays visible over tree area", user32.IsWindowVisible(dw))

    # 3. auto hide after leaving
    t0 = time.monotonic()
    move_cursor(center_x, band_y)
    initial_left = rect_of(tree).left
    popup_fixed = True
    body_moved = False
    deadline = t0 + 0.8
    close_onset = None
    while time.monotonic() < deadline:
        visible = user32.IsWindowVisible(dw)
        if visible:
            rc = rect_of(dw)
            popup_fixed &= (rc.left, rc.top, rc.right, rc.bottom) == (drc.left, drc.top, drc.right, drc.bottom)
            body_moved |= rect_of(tree).left > initial_left
        if close_onset is None and (not visible or body_moved):
            close_onset = (time.monotonic() - t0) * 1000
        if not visible:
            break
        time.sleep(0.005)
    hidden = not user32.IsWindowVisible(dw)
    hide_ms = (time.monotonic() - t0) * 1000
    check("auto hides after leaving", hidden, "elapsed=%.0fms" % hide_ms)
    check("popup remains fixed while closing", popup_fixed)
    if animating.value:
        check("list slides out before popup hides", body_moved)
    check("auto-hide starts promptly", close_onset is not None and close_onset <= 180,
          "onset=%s" % ("not observed" if close_onset is None else "%.0fms" % close_onset))
    check("auto-hide finishes promptly", hidden and hide_ms <= 400, "elapsed=%.0fms" % hide_ms)

    # Exercise timer quantization across consecutive real edge entries. Each
    # cycle must meet the same onset bound as the first, with no retries.
    starts = []
    for _ in range(5):
        move_cursor(band_x, band_y)
        if not wait_visible(dw):
            break
        left = rect_of(tree).left
        t0 = time.monotonic()
        move_cursor(center_x, band_y)
        if not wait_for(lambda: not user32.IsWindowVisible(dw) or rect_of(tree).left > left, .4):
            break
        starts.append((time.monotonic() - t0) * 1000)
        if not wait_hidden(dw):
            break
    check("all five repeated hover exits start within 180ms", hidden and len(starts) == 5
          and not user32.IsWindowVisible(dw) and max(starts) <= 180,
          "onsets (ms): " + ", ".join("%.0f" % start for start in starts))

    # 4. Use the settled drawer edge, not the desktop edge. A normal
    # window and a maximized window must both open from inside the video.
    get_dpi = getattr(user32, "GetDpiForWindow", None)
    if get_dpi:
        get_dpi.argtypes = [wt.HWND]
        dpi = get_dpi(main_hwnd) or 96
        move_cursor(drc.right - (40 * dpi + 48) // 96, band_y)
        time.sleep(0.22)
        check("40 DIP outside activation band", not user32.IsWindowVisible(dw))
        # Skip the hot band entirely, then return from just outside the view.
        # A normal window has room to overshoot on the test monitor.
        overshoot = drc.right + (8 * dpi + 48) // 96
        far = drc.right + (36 * dpi + 48) // 96
        check("room to cross the right edge", far < sw)
        move_cursor(overshoot, band_y)
        check("rightward swipe crossing the edge opens", wait_for(lambda: user32.IsWindowVisible(dw), .5))
        # Longer than a complete open + hide cycle. The list must not blink shut.
        time.sleep(.7)
        check("drawer stays open while parked in the grace zone", user32.IsWindowVisible(dw))
        move_cursor(drc.right - (60 * dpi + 48) // 96, band_y)
        check("swipe remains open on entering drawer", wait_visible(dw))
        move_cursor(center_x, band_y)
        check("swipe hides normally after leaving", wait_hidden(dw))
        move_cursor(drc.right - (40 * dpi + 48) // 96, band_y)
        time.sleep(.1)
        move_cursor(overshoot, band_y)
        check("second swipe opens", wait_visible(dw))
        move_cursor(far, band_y)
        check("moving farther away outside the player closes it", wait_hidden(dw))
        move_cursor(overshoot, band_y)
        time.sleep(.2)
        check("approaching from outside does not reopen", not user32.IsWindowVisible(dw))
        move_cursor(drc.right - (24 * dpi + 48) // 96, band_y)
        check("24 DIP inside activation band", wait_visible(dw, 0.8))
    else:
        move_cursor(band_x, band_y)
        check("re-trigger after leave", wait_visible(dw, 0.8))

    # Esc suppresses reopening across both the extended and fast bands.
    user32.PostMessageW(main_hwnd, WM_KEYDOWN, VK_ESCAPE, 0)
    check("Esc closes drawer", wait_hidden(dw, 0.8))
    time.sleep(0.15)
    move_cursor(band_x, band_y)
    time.sleep(0.35)
    check("suppressed while inside band after Esc", not user32.IsWindowVisible(dw))
    move_cursor(center_x, band_y)
    time.sleep(0.15)
    move_cursor(band_x, band_y)
    check("re-shows after leaving band", wait_visible(dw, 0.8))

    # Close with the pointer inside the drawer but outside the entire activation band.
    # A stationary cursor must not reopen it; the next direct edge entry must.
    drc = rect_of(dw)
    move_cursor((drc.left + drc.right) // 2, band_y)
    time.sleep(0.1)
    user32.PostMessageW(main_hwnd, WM_KEYDOWN, VK_ESCAPE, 0)
    check("Esc closes outside trigger band", wait_hidden(dw, 0.8))
    time.sleep(0.15)
    check("stationary pointer after close stays hidden", not user32.IsWindowVisible(dw))
    move_cursor(band_x, band_y)
    check("direct edge entry after outside-band close", wait_visible(dw, 0.8))

    # 5. width drag, right edge anchored
    drc = rect_of(dw)
    right_before, w_before = drc.right, drc.right - drc.left
    mid_y = (drc.top + drc.bottom) // 2
    move_cursor(drc.left + 2, mid_y)
    time.sleep(0.15)
    user32.mouse_event(LEFTDOWN, 0, 0, 0, 0)
    for step in range(12):
        move_cursor(drc.left + 2 - step * 6, mid_y)
        time.sleep(0.02)
    time.sleep(0.2)
    user32.mouse_event(LEFTUP, 0, 0, 0, 0)
    time.sleep(0.3)
    drc2 = rect_of(dw)
    check("width drag widens drawer", (drc2.right - drc2.left) > w_before + 30,
          "%d -> %d" % (w_before, drc2.right - drc2.left))
    check("right edge anchored during drag", abs(drc2.right - right_before) <= 2)

    # 6. wheel over drawer scrolls the tree only
    drc = rect_of(dw)
    move_cursor((drc.left + drc.right) // 2, (drc.top + drc.bottom) // 2)
    time.sleep(0.2)
    tree = find_tree(dw)
    check("tree control found", tree is not None)
    if tree:
        print("  tree style WS_VSCROLL:", bool(user32.GetWindowLongW(tree, -16) & 0x200000))
        root = user32.SendMessageW(tree, TVM_GETNEXTITEM, 0, 0)
        n_roots, h_it = 0, root
        while h_it:
            n_roots += 1
            h_it = user32.SendMessageW(tree, TVM_GETNEXTITEM, 1, h_it)
        def count_all(h):
            n, c = 1, user32.SendMessageW(tree, TVM_GETNEXTITEM, 4, h)
            while c:
                n += count_all(c)
                c = user32.SendMessageW(tree, TVM_GETNEXTITEM, 1, c)
            return n
        total = count_all(root) if root else 0
        print("  tree roots: %d, total items: %d" % (n_roots, total))
    if tree:
        TVGN_FIRSTVISIBLE = 5

        def first_visible():
            return user32.SendMessageW(tree, TVM_GETNEXTITEM, TVGN_FIRSTVISIBLE, 0)

        # how many rows are currently visible (walk the visible chain)
        n_vis, h_row = 0, first_visible()
        while h_row:
            n_vis += 1
            h_row = user32.SendMessageW(tree, TVM_GETNEXTITEM, 6, h_row)  # TVGN_NEXTVISIBLE
        print("  tree visible rows: %d (first=%s)" % (n_vis, hex(h_first := user32.SendMessageW(tree, TVM_GETNEXTITEM, 5, 0))))

        slider = find_volume_slider(main_hwnd)
        check("native player volume slider found", slider is not None)
        volume_before = volume_position(slider) if slider else None
        # A midpoint ensures an accidental volume increase OR decrease is observable.
        check("volume baseline is not saturated", volume_before is not None and 0 < volume_before < 100,
              "volume=%s" % volume_before)

        before = first_visible()
        for _ in range(3):
            user32.mouse_event(WHEEL, 0, 0, -120, 0)
            time.sleep(0.1)
        after = first_visible()
        check("wheel scrolls tree", after != before,
              "first-visible item handle %s -> %s" % (hex(before), hex(after)))
        volume_after = volume_position(slider) if slider else None
        check("physical wheel does not change player volume",
              slider is not None and volume_before == volume_after,
              "%s -> %s" % (volume_before, volume_after))

        # Also exercise the fallback route when Windows sends the wheel to the
        # main frame rather than the non-activated drawer.
        drc = rect_of(dw)
        x, y = (drc.left + drc.right) // 2, (drc.top + drc.bottom) // 2
        move_cursor(x, y)
        before = first_visible()
        wheel_lparam = (x & 0xffff) | ((y & 0xffff) << 16)
        user32.SendMessageW(main_hwnd, WM_MOUSEWHEEL, (120 & 0xffff) << 16, wheel_lparam)
        time.sleep(0.15)
        check("host-routed wheel scrolls tree", first_visible() != before)
        volume_after = volume_position(slider) if slider else None
        check("host-routed wheel does not change player volume",
              slider is not None and volume_before == volume_after,
              "%s -> %s" % (volume_before, volume_after))
    check("drawer stays visible after wheel", user32.IsWindowVisible(dw))
    if tree:
        check_async_tree(tree, fixture)
        check_file_operations(proc, tree, fixture)
        if "--playback" in sys.argv:
            check_real_playback(main_hwnd, dw, tree, fixture)
        if "--stress" in sys.argv:
            check_large_folder(tree, dw, fixture)

    # 7. shortcut-open stays open; toggle closes
    move_cursor(center_x, band_y)
    time.sleep(0.7)  # ensure hidden
    post_command(main_hwnd, ID_TOGGLE)
    time.sleep(0.4)
    check("toggle command opens drawer", user32.IsWindowVisible(dw))
    move_cursor(center_x, band_y)
    time.sleep(0.35)
    check("shortcut-open stays while mouse outside", user32.IsWindowVisible(dw))
    post_command(main_hwnd, ID_TOGGLE)
    time.sleep(0.4)
    check("toggle command closes drawer", not user32.IsWindowVisible(dw))

    # Reverse a closing transition without waiting for the endpoint.
    post_command(main_hwnd, ID_TOGGLE)
    check("opens before reversal", wait_visible(dw, 0.8))
    post_command(main_hwnd, ID_TOGGLE)
    time.sleep(0.06)
    post_command(main_hwnd, ID_TOGGLE)
    check("toggle reverses closing transition", wait_visible(dw, 0.8))
    post_command(main_hwnd, ID_TOGGLE)
    check("reversed drawer closes normally", wait_hidden(dw, 0.8))

    # 8. minimize force-hides, restore works
    # The toggle-close suppresses auto-show like Esc does: the suppression is
    # cleared by leaving the band, which needs a real position change first.
    move_cursor(cl + 60, ct + 60)
    time.sleep(0.2)
    move_cursor(band_x, band_y)
    check("visible before minimize", wait_visible(dw, 0.8))
    user32.PostMessageW(main_hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0)
    time.sleep(0.5)
    check("minimize hides drawer", not user32.IsWindowVisible(dw))
    user32.PostMessageW(main_hwnd, WM_SYSCOMMAND, SC_RESTORE, 0)
    time.sleep(0.6)

    # 9. disable destroys, enable recreates
    post_command(main_hwnd, ID_ENABLE)
    time.sleep(0.6)
    dw_off = find_drawer(main_hwnd)
    check("disable destroys drawer window", dw_off is None or not user32.IsWindow(dw_off))
    post_command(main_hwnd, ID_ENABLE)
    time.sleep(0.6)
    dw2 = find_drawer(main_hwnd)
    check("enable recreates drawer window", dw2 is not None and user32.IsWindow(dw2))
    if dw2:
        move_cursor(center_x, band_y)
        time.sleep(0.2)
        move_cursor(band_x, band_y)
        check("drawer works after re-enable", wait_visible(dw2, 0.8))
        recreated_tree = find_tree(dw2)
        check("multi-root settings survive drawer recreation", bool(recreated_tree) and len(tree_children(recreated_tree)) == 3)

    if dw2:
        move_cursor(center_x, band_y)
        time.sleep(0.4)
        check_repeat_transitions(main_hwnd, dw2)

    user32.PostMessageW(main_hwnd, WM_CLOSE, 0, 0)
    time.sleep(2)


if __name__ == "__main__":
    main()
