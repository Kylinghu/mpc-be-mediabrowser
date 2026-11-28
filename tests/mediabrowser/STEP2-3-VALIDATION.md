# Media Browser — Step 2 / 3 local validation

Build Release x64 with the existing MPC-BE toolchain. Close other MPC-BE instances and run from the repository root:

```powershell
python -B tests/mediabrowser/gui_step1_check.py
```

The smoke test uses temporary directories and a temporary portable INI (original INI restored). It covers the original drawer interaction tests plus multi-root configuration, lazy enumeration, natural sort (1, 2, 10), video filtering, missing-directory error, incremental F5 reconciliation and stable existing tree handles. The fixture .mkv files are intentionally empty, so the smoke does not attempt to play them.

## Real-media validation (use a disposable playlist)

1. Add two media roots with the + button; rename, reorder, remove one root and restart. Verify order/name persistence and that root removal does not touch files. Verify migration with the legacy MediaBrowserRoot entry and no MediaBrowserRootCount entry.
2. Open a directory containing valid videos named Episode1, Episode2, Episode10. Double-click Episode2 with the sibling option off: the default native playlist contains only Episode2 and plays it. With the sibling option on: playlist contains 1, 2, 10 and starts at 2.
3. Right-click Episode2 and choose play from here: playlist becomes 2, 10, starts at 2. Play whole folder: starts at 1, includes the immediate videos (not recursive). Append leaves the current playback unchanged. Play next inserts after the current item in the native queue; validate sequential playback with shuffle off.
4. Open another actual local video via Explorer or the normal player menu. Open the drawer: it expands only the path to that video and highlights/selects it. Navigate to a different directory, hide and reopen: the browsing location remains. On actual next-file transition the highlight/selection follows playback. The locate command returns to the playing item.
5. Test an unloaded/slow directory and 10,000 files. Verify mouse/animation responsiveness, close/reopen during enumeration, remove a root during a scan and disable/re-enable the feature. Check that scan results from old nodes do not reappear.
6. Disconnect a removable drive or NAS, expand its root, and immediately expand another local root. Verify the local tree remains responsive; reconnect and refresh. Disable/close the player while a scan is outstanding. At most two scan workers are active per browser; OS calls may block until the filesystem returns.
7. Verify F5 preserves expansion, selection and scroll on file additions/removals. Verify the loading/error row is not playable.
8. Repeat the prior 4K HDR / Lossless Scaling animation and playback checks. Verify root menus and inline renaming do not auto-hide the drawer.

The actual media playback, Windows build and physical display tests must be run locally; the remote source changes alone are not proof of those results.
