#!/usr/bin/env python3
"""Windows x64 regression: the drawer's dark-theme context menu must not be blank.

Run beside gui_step1_check.py in a built checkout, with other MPC-BE instances
closed. Default: inspect and dismiss the native menu with targeted messages;
verify selection through Delete + cancel. --click-fixture enables actual mouse
input in the temporary player, including right-clicking B while A's popup
is still open. --light tests the other theme. --recycle-fixture explicitly adds a locked-file refusal and
a playing-file recycle on temporary synthetic AVIs only. Do not approve any
permanent-delete prompt. No Windows Shell prompt is auto-accepted.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

import gui_step1_check as g

u = g.user32
u.GetMenuItemCount.argtypes = [w.HMENU]
u.GetMenuItemID.argtypes = [w.HMENU, c.c_int]
u.GetMenuItemID.restype = w.UINT
u.GetSubMenu.argtypes = [w.HMENU, c.c_int]
u.GetSubMenu.restype = w.HMENU
u.GetMenuState.argtypes = [w.HMENU, w.UINT, w.UINT]
u.GetMenuState.restype = w.UINT
u.GetMenuStringW.argtypes = [w.HMENU, w.UINT, w.LPWSTR, c.c_int, w.UINT]
u.GetMenuItemRect.argtypes = [w.HWND, w.HMENU, w.UINT, c.POINTER(w.RECT)]
u.WindowFromPoint.argtypes = [w.POINT]
u.WindowFromPoint.restype = w.HWND
u.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
MN_GETHMENU, WM_CANCELMODE, WM_GETTEXT = 0x01E1, 0x001F, 0x000D
TVM_GETITEMHEIGHT, LB_GETITEMHEIGHT, LB_GETCOUNT = 0x111C, 0x01A1, 0x018B
MF_OWNERDRAW, MF_DISABLED, MF_GRAYED = 0x100, 2, 1
MF_BYPOSITION, MF_SEPARATOR = 0x400, 0x800
IDYES, IDNO, IDOK = 6, 7, 1
# The drawer returns dedicated native command IDs from TrackPopupMenu.
PLAY, FROM_HERE, FOLDER, NEXT, APPEND, EXPLORER, RENAME, RECYCLE, RECYCLE_NEXT = range(0xE10A, 0xE113)


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def wait(fn, label, timeout=6, poll=.04):
    stop = time.monotonic() + timeout
    while time.monotonic() < stop:
        value = fn()
        if value:
            return value
        time.sleep(poll)
    raise RuntimeError("Timeout: " + label)


def windows(cls, pid=None):
    hits = []
    def visit(h, _):
        owner = w.DWORD()
        u.GetWindowThreadProcessId(h, c.byref(owner))
        buf = c.create_unicode_buffer(128)
        u.GetClassNameW(h, buf, len(buf))
        if buf.value == cls and (pid is None or (pid == owner.value and u.IsWindowVisible(h))):
            hits.append(h)
        return True
    g.enum_windows(visit)
    return hits


# Default mode uses messages addressed only to controls in the temporary
# player. Physical input is opt-in; refuse mismatched targets or cursor drift.
class MouseInput(c.Structure):
    _fields_ = [("dx", w.LONG), ("dy", w.LONG), ("data", w.DWORD),
                ("flags", w.DWORD), ("time", w.DWORD), ("extra", c.c_size_t)]


class Input(c.Structure):
    # INPUT's mouse member is the largest member of its union on Windows x64.
    _fields_ = [("type", w.DWORD), ("mi", MouseInput)]


u.SendInput.argtypes = [w.UINT, c.POINTER(Input), c.c_int]
u.SendInput.restype = w.UINT
u.GetForegroundWindow.restype = w.HWND
u.GetWindowThreadProcessId.argtypes = [w.HWND, c.POINTER(w.DWORD)]
u.GetCursorPos.argtypes = [c.POINTER(w.POINT)]
u.GetAsyncKeyState.restype = c.c_short


def owned(hwnd, pid):
    actual = w.DWORD()
    return bool(hwnd and u.GetWindowThreadProcessId(hwnd, c.byref(actual)) and actual.value == pid)


def click(pid, hwnd, x, y, right=False):
    require(owned(hwnd, pid) and u.WindowFromPoint(w.POINT(x, y)) == hwnd,
            "Original test target is no longer visible")
    require(u.SetCursorPos(x, y), "Cannot place pointer")
    time.sleep(.08)
    vx, vy, width, height = (u.GetSystemMetrics(i) for i in (76, 77, 78, 79))
    require(vx <= x < vx + width and vy <= y < vy + height and width <= 65536 and height <= 65536,
            "Unexpected virtual desktop coordinates")
    dx = ((x - vx) * 65536 + 32768) // width
    dy = ((y - vy) * 65536 + 32768) // height
    events = (Input * 3)(Input(0, MouseInput(dx, dy, 0, 0xC001, 0, 0)),
                         Input(0, MouseInput(0, 0, 0, 8 if right else 2, 0, 0)),
                         Input(0, MouseInput(0, 0, 0, 16 if right else 4, 0, 0)))
    point = w.POINT()
    require(owned(u.GetForegroundWindow(), pid) and owned(hwnd, pid)
            and not any(u.GetAsyncKeyState(k) & 0x8000 for k in (1, 2, 4, 16, 17, 18))
            and u.GetCursorPos(c.byref(point)) and (point.x, point.y) == (x, y)
            and u.WindowFromPoint(point) == hwnd, "Pointer or foreground changed; abort")
    sent = time.monotonic()
    require(u.SendInput(3, events, c.sizeof(Input)) == 3, "Input refused by Windows")
    return sent


def entries(handle):
    keys = []
    for i in range(u.GetMenuItemCount(handle)):
        flags = u.GetMenuState(handle, i, MF_BYPOSITION)
        require(flags != 0xFFFFFFFF, "Cannot inspect menu state")
        submenu = u.GetSubMenu(handle, i)
        # For submenus the high byte is the item count, not MF_OWNERDRAW.
        if submenu:
            flags &= 0xFF
        if flags & MF_SEPARATOR:
            continue
        label = c.create_unicode_buffer(256)
        u.GetMenuStringW(handle, i, label, len(label), MF_BYPOSITION)
        require(label.value.strip() and not flags & (MF_OWNERDRAW | MF_DISABLED | MF_GRAYED),
                f"Entry {i}: blank, owner-drawn or disabled")
        key = "playlist" if submenu else u.GetMenuItemID(handle, i)
        keys.append((key, i, label.value, submenu))
    return keys


def menu(pid, drawer, control, row, command=None, *, interactive=False, switch_to=None):
    tree = control == g.find_tree(drawer)
    a, b, r, bottom = g.client_rect_screen(control)
    height = u.SendMessageW(control, TVM_GETITEMHEIGHT if tree else LB_GETITEMHEIGHT, 0, 0)
    x = r - 18  # Hit the row outside the filename.

    def row_y(index):
        y = b + index * height + height // 2
        require(height > 0 and y < bottom, "Fixture row not visible")
        return y

    y = row_y(row)

    def popup_ready():
        for popup in windows("#32768", pid):
            handle = u.SendMessageW(popup, MN_GETHMENU, 0, 0)
            rect = w.RECT()
            if (handle and u.GetMenuItemRect(None, handle, 0, c.byref(rect))
                    and rect.right > rect.left and rect.bottom > rect.top):
                return popup, handle

    if interactive:
        click(pid, control, x, y, True)
    else:
        # Exercise our native right-button route without touching the system
        # pointer. The popup is inspected and dismissed, never clicked.
        require(owned(control, pid), "Unexpected control owner")
        lp = ((y - b) << 16) | ((x - a) & 0xFFFF)
        require(u.PostMessageW(control, 0x0204, 2, lp), "Cannot post right button down")
    popup, handle = wait(popup_ready, "native context menu on mouse-down")
    if not interactive:
        require(u.PostMessageW(control, 0x0205, 0, lp), "Cannot post right button up")
    if switch_to:
        # Actual input only. Do not close A, inject a command or retry the
        # click: the system popup must release the next right-click itself.
        require(interactive and command == RECYCLE, "Unsafe switch test")
        def current():
            if not tree:
                return u.SendMessageW(control, 0x0188, 0, 0)  # LB_GETCURSEL
            return u.SendMessageW(control, g.TVM_GETNEXTITEM, g.TVGN_CARET, 0)
        initial, second_row, expected = switch_to
        require(initial != expected and current() == initial and u.IsWindowVisible(popup),
                "Expected A before switching")
        sent = click(pid, control, x, row_y(second_row), True)
        popup, handle = wait(lambda: current() == expected and popup_ready(),
                             "one right-click transfers popup from A to B", poll=.005)
        print(f"PASS A to B: input to observed selection and menu bounds {(time.monotonic() - sent)*1000:.0f} ms")

    top = entries(handle)
    expected = [PLAY, "playlist", EXPLORER] + ([RENAME] if tree else []) + [RECYCLE] + ([RECYCLE_NEXT] if command == RECYCLE_NEXT else [])
    require([e[0] for e in top] == expected, f"Unexpected file menu: {[e[0] for e in top]}")
    require([e[0] for e in entries(top[1][3])] == [NEXT, APPEND, FROM_HERE, FOLDER], "Missing playlist actions")
    rects = {}
    for item, position, label, _ in top:
        rect = w.RECT()
        require(u.GetMenuItemRect(None, handle, position, c.byref(rect)), "No menu bounds")
        width, height = rect.right - rect.left, rect.bottom - rect.top
        require(width >= 100 and height >= 14, f"Action {item} too small: {width}x{height}")
        print(f"PASS native action {item}: {label} ({width}x{height})")
        rects[item] = rect
    if command is None or not interactive:
        require(owned(drawer, pid), "Unexpected popup owner")
        u.SendMessageW(drawer, WM_CANCELMODE, 0, 0)
    else:
        rr = rects[command]
        click(pid, popup, (rr.left + rr.right) // 2, (rr.top + rr.bottom) // 2)
    wait(lambda: not windows("#32768", pid), "context menu closes")
    if command is not None and not interactive:
        # Verify the selection chosen by right-click via the same confirmation
        # used by Delete. The caller checks the exact test path and answers No.
        require(command == RECYCLE and owned(control, pid) and u.PostMessageW(control, g.WM_KEYDOWN, g.VK_DELETE, 0),
                "Cannot verify selected test item")

    return {key: label for key, _, label, _ in top}


def answer(pid, target, button):
    def find():
        for h in windows("#32770", pid):
            title = c.create_unicode_buffer(128)
            u.GetWindowTextW(h, title, len(title))
            if title.value not in ("Media Browser", "媒体浏览器") or not u.GetDlgItem(h, button):
                continue
            match = []
            def child(k, _):
                buf = c.create_unicode_buffer(2048)
                u.SendMessageW(k, WM_GETTEXT, len(buf), c.addressof(buf))
                match.append(str(target) in buf.value.splitlines())
                return True
            g.enum_children(h, child)
            if any(match):
                return h
        return None
    dialog = wait(find, "MPC-BE prompt for " + target.name)
    if button == IDYES:
        require(target.is_file() and not target.is_symlink() and u.GetDlgItem(dialog, IDNO),
                "Refusing an unexpected confirmation")
    u.PostMessageW(dialog, g.WM_COMMAND, button, u.GetDlgItem(dialog, button))
    wait(lambda: not u.IsWindow(dialog), "dialog dismisses")


def check(proc, media, recycle, interactive, edge):
    pid = proc.pid
    main = wait(lambda: g.get_main_frame(pid), "player startup", 20)
    u.MoveWindow(main, 50, 50, 910, 590, True)
    u.SetForegroundWindow(main)
    drawer = wait(lambda: g.find_drawer(main), "drawer")
    if edge:
        u.ShowWindow(main, 3)  # SW_MAXIMIZE
        wait(lambda: u.IsZoomed(main), "maximized frame")
        width, height = u.GetSystemMetrics(0), u.GetSystemMetrics(1)
        g.move_cursor(width // 4, height // 2)
        time.sleep(.3)
        g.move_cursor(width - 1, height // 2)
    else:
        g.post_command(main, g.ID_TOGGLE)
    require(g.wait_visible(drawer, 3), "drawer did not open")
    if edge:
        print("PASS unpinned drawer at the rightmost display pixel")
    tree = g.find_tree(drawer)
    root = wait(lambda: g.tree_children(tree), "root")[0]
    first, second = media / "A.avi", media / "B.avi"
    def node(file):
        return g.child_named(tree, root, file.name)
    wait(lambda: node(first) and node(second), "two synthetic AVIs")
    labels = menu(pid, drawer, tree, 1, interactive=interactive)
    if edge:
        require("播放" in labels[PLAY], "Chinese playback command missing")
    require(not windows("#32770", pid) and first.exists() and second.exists(), "dismiss changed files")
    menu(pid, drawer, tree, 1, RECYCLE, interactive=interactive)
    answer(pid, first, IDNO)
    if interactive:
        menu(pid, drawer, tree, 1, RECYCLE, interactive=True, switch_to=(node(first), 2, node(second)))
        answer(pid, second, IDNO)
        require(first.exists() and second.exists(), "Switching targets changed files")
        print("PASS the second menu confirms B, not A; cancelled")
    edit, results = u.GetDlgItem(drawer, 2), u.GetDlgItem(drawer, 3)
    def search(s):
        buf = c.create_unicode_buffer(s)
        u.SendMessageW(edit, g.WM_SETTEXT, 0, c.addressof(buf))
    search("B.avi")
    wait(lambda: u.IsWindowVisible(results) and u.SendMessageW(results, LB_GETCOUNT, 0, 0) == 1, "filter")
    menu(pid, drawer, results, 0, RECYCLE, interactive=interactive)
    answer(pid, second, IDNO)
    if interactive:
        search(".avi")
        wait(lambda: u.SendMessageW(results, LB_GETCOUNT, 0, 0) == 2, "both search rows")
        menu(pid, drawer, results, 0, RECYCLE, interactive=True, switch_to=(0, 1, 1))
        answer(pid, second, IDNO)
        print("PASS a single right-click also switches targets in filtered results")
    if edge:
        g.move_cursor(width // 4, height // 2)
        require(g.wait_hidden(drawer), "unpinned drawer stuck open after menu cancellation")
        g.move_cursor(width - 1, height // 2)
        frames = []
        require(g.wait_visible(drawer, 2, frames), "reopen with active filter")
        require(len({f[:4] for f in frames}) == 1 and all(f[6] == 0 for f in frames),
                "filter animation moved or clipped the popup")
        require(frames[0][4] > frames[-1][4] and u.IsWindowVisible(results)
                and u.SendMessageW(results, LB_GETCOUNT, 0, 0) == 2,
                "filtered rows must slide back in and remain usable")
        print("PASS animated filtered list returns after cancelling on B")
        menu(pid, drawer, results, 1, RECYCLE, interactive=True)
        answer(pid, second, IDNO)
    search("")
    require(first.exists() and second.exists() and node(first) and node(second), "cancel changed tree or files")
    print("PASS dismiss, correct tree and search targets, and cancel")
    if not recycle:
        return
    # Python's regular Windows file open omits FILE_SHARE_DELETE.
    with second.open("rb"):
        menu(pid, drawer, tree, 2, RECYCLE, interactive=interactive)
        answer(pid, second, IDYES)
        answer(pid, second, IDOK)
    require(second.exists() and node(second), "locked file lost")
    print("PASS error dialog seen and locked fixture retained")
    u.SendMessageW(tree, g.TVM_SELECTITEM, g.TVGN_CARET, node(first))
    u.PostMessageW(tree, g.WM_KEYDOWN, g.VK_RETURN, 0)
    def playing(file):
        item = node(file)
        return item and u.SendMessageW(tree, g.TVM_GETITEMSTATE, item, g.TVIS_BOLD) & g.TVIS_BOLD
    wait(lambda: playing(first), "first starts playing", 12)
    menu(pid, drawer, tree, 1, RECYCLE_NEXT, interactive=interactive)
    answer(pid, first, IDYES)
    wait(lambda: not first.exists() and not node(first) and playing(second), "recycle and play next", 20)
    require(second.exists() and (media / "A.en.srt").exists(), "unrelated video or subtitle changed")
    print("PASS recycle-and-next: source removed, tree refreshed, next item highlighted")
    print(f"Check {first} in the Windows Recycle Bin; this script never empties it.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--light", action="store_true")
    parser.add_argument("--click-fixture", action="store_true", help="Exercise physical mouse clicks on the temporary player")
    parser.add_argument("--recycle-fixture", action="store_true", help="Also move the synthetic A.avi to the Recycle Bin; implies --click-fixture")
    parser.add_argument("--animated-edge", action="store_true",
                        help="Maximized, unpinned with active animation and Chinese resources. Implies --click-fixture.")
    args = parser.parse_args()
    if args.animated_edge and args.recycle_fixture:
        parser.error("The edge check only cancels file operations")
    require(c.sizeof(c.c_void_p) == 8 and c.sizeof(Input) == 40, "Use x64 Python on Windows")
    require(not windows("MPC-BE"), "Close all running MPC-BE instances")
    build = Path(__file__).resolve().parents[2] / "_bin" / "mpc-be_x64"
    with tempfile.TemporaryDirectory(prefix="mpc-menu-") as temp:
        tmp = Path(temp)
        # Copy binaries only, never the real profile or playlists.
        for pattern in ("mpc-be64.exe", "*.dll", "*.ax", "Lang/*.dll"):
            for src in build.glob(pattern):
                out = tmp / src.relative_to(build)
                out.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(src, out)
        media = tmp / "media"
        media.mkdir()
        for stem in ("A", "B"):
            g.write_test_avi(media / (stem + ".avi"))
        (media / "A.en.srt").write_text("1\n00:00:00,000 --> 00:00:01,000\nTest\n")
        if args.animated_edge:
            require((tmp / "Lang" / "mpcresources.sc.dll").is_file(), "Chinese resource DLL missing")
        (tmp / "mpc-be64.ini").write_text(
            f"[Theme]\nUseDarkTheme={int(not args.light)}\nDarkMenu=1\n"
            f"[Settings]\nMediaBrowserEnabled=1\nMediaBrowserPinned={int(not args.animated_edge)}\n"
            f"MediaBrowserHover={int(args.animated_edge)}\nMediaBrowserAnimate=1\n"
            f"Language={'sc' if args.animated_edge else 'en'}\n"
            f"MediaBrowserRootCount=1\nMediaBrowserRoot0={media}\n", encoding="utf-8")
        proc = subprocess.Popen([str(tmp / "mpc-be64.exe"), "/new"], cwd=tmp)
        try:
            check(proc, media, args.recycle_fixture,
                  args.click_fixture or args.recycle_fixture or args.animated_edge, args.animated_edge)
        finally:
            frame = g.get_main_frame(proc.pid)
            if frame:
                u.PostMessageW(frame, g.WM_CLOSE, 0, 0)
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


if __name__ == "__main__":
    main()
