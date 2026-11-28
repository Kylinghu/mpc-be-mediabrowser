# Media Browser — Step 4–6 validation

## Build and run
Build Release x64 using the existing Windows toolchain. Close all other MPC-BE instances. From the repository root:

```powershell
python -B tests/mediabrowser/gui_step1_check.py
python -B tests/mediabrowser/gui_step1_check.py --playback --stress
```

The smoke tests use temporary media fixtures, back up/restore the portable INI and existing .mpcpl files, test a real rename and cancel the application recycle confirmation. The optional playback test creates a small valid AVI without an external encoder; the stress test creates 10,000 named files. Use a disposable development build directory, not an installed daily-use player.

## File operations (use disposable videos)
- F2 on a video: rename basename, preserve extension, no overwrite. Test Unicode, an existing destination, an invalid name, cancellation and an actively playing file. Confirm the original survives any failed rename; confirm playlist paths change only after success. Verify resume near the old position for a playing file.
- Delete / context menu: verify cancel leaves the file, tree and playlist unchanged. Confirm an ordinary local fixed-drive file is actually in the Windows Recycle Bin; restore it and F5. Do not approve any permanent-delete warning. Test disabled recycle bin, network/removable storage, read-only/locked file and a full recycle bin. The browser does not have a permanent-delete fallback; unsupported storage should fail. Verify the native shell callback returns a recycled item.
- Delete the playing file with the plain command: close/release the graph, recycle, remove exact file references, do not start another file. Use the separate recycle-and-play-next command to verify next native queue item, sibling fallback, no-next case and failure recovery. Test a file in two ordinary playlist tabs and overlapping browser roots.
- Subtitles and external audio are deliberately not implicitly renamed or recycled. Root removal is never a disk deletion.

## Preferences and interaction
- Pin, hover-open, follow playback and animation settings survive restart. Pin does not override minimize, deactivation or exclusive fullscreen. Disable animation and verify immediate transitions; restore it.
- F2/Enter/Delete/F5 operate on browser nodes only with browser focus. Esc cancels an active inline editor without exiting fullscreen; otherwise it closes the drawer. Check root label rename separately from file rename.
- Verify header hover feedback and path tooltips, focus changes, menus and rapid transitions while scanning. The 20-cycle smoke measures window visibility and timing, not compositor frame pacing.

## Hardware and performance
- Repeat the Step 2/3 real-media queue tests from STEP2-3-VALIDATION.md.
- While playing 4K HDR content and while using Lossless Scaling, sweep the pointer repeatedly in/out of the drawer, reverse transitions and drag width. Verify presentation smoothness, video cadence, HDR mode, audio and rendering are unaffected. Test windowed, borderless, exclusive, mixed-DPI monitors, dark/light theme, slow/removed drive and disconnected NAS. Capture any reproducible frame-time spikes; do not interpret HWND visibility timings as display frame timings.

These are implemented tests and a local acceptance procedure, not a claim that Windows compilation or physical tests have already passed.
