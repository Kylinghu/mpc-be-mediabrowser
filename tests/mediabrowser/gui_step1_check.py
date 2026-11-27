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
ID_TOGGLE = 1205      # ID_VIEW_MEDIABROWSER_TOGGLE
ID_ENABLE = 1204      # ID_VIEW_MEDIABROWSER_ENABLE

SMOKE_INI = "[Settings]\r\nMediaBrowserEnabled=1\r\nMediaBrowserWidthDIP=340\r\n"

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
    end = time.time() + timeout
    while time.time() < end:
        if not user32.IsWindowVisible(hwnd):
            return True
        time.sleep(0.03)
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


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    exe_dir = os.path.abspath(os.path.join(here, "..", "..", "_bin", "mpc-be_x64"))
    exe = os.path.join(exe_dir, "mpc-be64.exe")
    ini = os.path.join(exe_dir, "mpc-be64.ini")
    assert os.path.isfile(exe), exe

    original_ini = None
    if os.path.isfile(ini):
        with open(ini, "rb") as f:
            original_ini = f.read()
    proc = None
    try:
        with open(ini, "w", encoding="utf-8", newline="") as f:
            f.write(SMOKE_INI)
        proc = subprocess.Popen([exe], cwd=exe_dir)
        run_checks(proc)
    finally:
        if proc is not None and proc.poll() is None:
            main_hwnd = get_main_frame(proc.pid)
            if main_hwnd:
                user32.PostMessageW(main_hwnd, WM_CLOSE, 0, 0)
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
        if original_ini is not None:
            with open(ini, "wb") as f:
                f.write(original_ini)
        elif os.path.isfile(ini):
            os.remove(ini)

    failed = [r for r in results if not r[1]]
    print("\n%d checks, %d failed" % (len(results), len(failed)))
    for name, ok, detail in failed:
        print("  FAILED:", name, detail)
    sys.exit(1 if failed else 0)


def run_checks(proc):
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
    move_cursor(band_x, band_y)
    t0 = time.monotonic()
    while not user32.IsWindowVisible(dw) and time.monotonic() - t0 < 0.6:
        time.sleep(0.005)
    onset = (time.monotonic() - t0) * 1000
    shown = wait_visible(dw, 0.8)
    settled = (time.monotonic() - t0) * 1000
    check("edge trigger shows drawer", shown, "onset=%.0fms, settled=%.0fms (includes 100ms stability wait)" % (onset, settled))
    check("edge trigger responds promptly", shown and onset <= 150, "onset=%.0fms" % onset)

    # 2. stays visible over the tree (child window)
    drc = rect_of(dw)
    move_cursor((drc.left + drc.right) // 2, (drc.top + drc.bottom) // 2)
    time.sleep(0.3)
    check("stays visible over tree area", user32.IsWindowVisible(dw))

    # 3. auto hide after leaving
    t0 = time.monotonic()
    move_cursor(center_x, band_y)
    hidden = wait_hidden(dw, 0.8)
    hide_ms = (time.monotonic() - t0) * 1000
    check("auto hides after leaving", hidden, "elapsed=%.0fms" % hide_ms)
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

        before = first_visible()
        for _ in range(3):
            user32.mouse_event(WHEEL, 0, 0, -120, 0)
            time.sleep(0.1)
        after = first_visible()
        check("wheel scrolls tree", after != before,
              "first-visible item handle %s -> %s" % (hex(before), hex(after)))
    check("drawer stays visible after wheel", user32.IsWindowVisible(dw))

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

    user32.PostMessageW(main_hwnd, WM_CLOSE, 0, 0)
    time.sleep(2)


if __name__ == "__main__":
    main()
