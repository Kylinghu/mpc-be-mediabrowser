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

user32 = ctypes.windll.user32
user32.SetProcessDPIAware()  # match the player's physical coordinates on scaled displays
# Full-width signatures: tree item handles are 64-bit pointers, ctypes must not
# truncate them to 32-bit signed ints on return or pass-through.
user32.SendMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
user32.SendMessageW.restype = ctypes.c_longlong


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


def wait_visible(hwnd, timeout=0.9):
    end = time.monotonic() + timeout
    last = None
    stable_since = None
    while time.monotonic() < end:
        if user32.IsWindowVisible(hwnd):
            rc = rect_of(hwnd)
            geometry = (rc.left, rc.top, rc.right, rc.bottom)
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
    check("first root lazily enumerated", wait_for(lambda: len(tree_children(tree, first)) == 43 and all(tree_text(tree, x) != "正在加载…" for x in tree_children(tree, first))))
    children = tree_children(tree, first)
    check("unexpanded second root remains placeholder", [tree_text(tree, x) for x in tree_children(tree, second)] == ["展开以加载"])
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
    check("missing root reports access error", wait_for(lambda: any(tree_text(tree, x).startswith("无法访问") for x in tree_children(tree, offline))))
    # Reconcile an actual on-disk change. The root and an existing child must
    # retain their handles; the unrelated second root must not be rebuilt.
    old_children = set(children)
    new_file = os.path.join(fixture, "new episode 99.mkv")
    open(new_file, "w").close()
    user32.SendMessageW(tree, TVM_SELECTITEM, TVGN_CARET, first)
    user32.PostMessageW(tree, WM_KEYDOWN, VK_F5, 0)
    check("F5 discovers new file", wait_for(lambda: len(tree_children(tree, first)) == 44 and "new episode 99.mkv" in [tree_text(tree, x) for x in tree_children(tree, first)] and all(tree_text(tree, x) != "正在加载…" for x in tree_children(tree, first))))
    check("refresh retains existing handles", old_children.issubset(set(tree_children(tree, first))))
    check("refresh retains other roots", tree_children(tree) == roots)
    os.remove(new_file)
    user32.PostMessageW(tree, WM_KEYDOWN, VK_F5, 0)
    check("F5 removes deleted file", wait_for(lambda: len(tree_children(tree, first)) == 43 and set(tree_children(tree, first)) == old_children))
    check("refresh retains expanded child directory", len(tree_children(tree, folder)) == 12)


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

    # Give the drawer room and the tree a scrollbar: with a small window the
    # 60%-width clamp makes the drawer cover the window center (breaking the
    # test geometry) and with a huge window all tree items fit (nothing to
    # scroll). 1400x820 satisfies both.
    user32.MoveWindow(main_hwnd, 80, 60, 1400, 820, True)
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
    shown = wait_visible(dw, 0.8)
    settled = (time.monotonic() - t0) * 1000
    check("edge trigger shows drawer", shown, "onset=%.0fms, settled=%.0fms (includes 100ms stability wait)" % (onset, settled))
    check("edge trigger responds promptly", shown and onset <= 150, "onset=%.0fms" % onset)
    check("opening transition settles promptly", shown and settled <= 500,
          "includes 100ms stability observation: %.0fms" % settled)

    # 2. stays visible over the tree (child window)
    drc = rect_of(dw)
    move_cursor((drc.left + drc.right) // 2, (drc.top + drc.bottom) // 2)
    time.sleep(0.3)
    check("stays visible over tree area", user32.IsWindowVisible(dw))

    # 3. auto hide after leaving
    t0 = time.monotonic()
    move_cursor(center_x, band_y)
    initial_left = drc.left
    deadline = t0 + 0.8
    close_onset = None
    while time.monotonic() < deadline:
        visible = user32.IsWindowVisible(dw)
        if close_onset is None and (not visible or rect_of(dw).left != initial_left):
            close_onset = (time.monotonic() - t0) * 1000
        if not visible:
            break
        time.sleep(0.005)
    hidden = not user32.IsWindowVisible(dw)
    hide_ms = (time.monotonic() - t0) * 1000
    check("auto hides after leaving", hidden, "elapsed=%.0fms" % hide_ms)
    check("auto-hide starts promptly", close_onset is not None and close_onset <= 180,
          "onset=%s" % ("not observed" if close_onset is None else "%.0fms" % close_onset))
    check("auto-hide finishes promptly", hidden and hide_ms <= 400, "elapsed=%.0fms" % hide_ms)

    # 4. Esc close + re-trigger suppression
    move_cursor(band_x, band_y)
    check("re-trigger after leave", wait_visible(dw, 0.8))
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

    # Close with the pointer inside the drawer but outside the 8-DIP band.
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

    user32.PostMessageW(main_hwnd, WM_CLOSE, 0, 0)
    time.sleep(2)


if __name__ == "__main__":
    main()
