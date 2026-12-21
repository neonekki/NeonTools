# Test checklist

The root build runs `neonsnip_tests.exe`: settings, hotkey strings, file names, crop, encoding, canvas, undo history, effects. The rest is manual. `tests/capture_smoke.ps1` does not run: it starts the former daemon and expects the old Finish and Save keys.

## Neond

- Win+Shift+S starts a capture, and the Start menu stays closed. A second press during a capture does nothing.
- Another hotkey works. A hotkey in use elsewhere shows a warning and the tray tooltip "unavailable".
- A missing `settings.ini` is created again. An invalid value shows a notification that names the key.
- The tray icon and the hotkey work after Explorer restarts, and NeonBar's look returns.
- A second start exits and shows "already running". `--quit` leaves nothing running.
- After Neond quits, Windows' own Win+Shift+S works again.
- Task Manager shows every process under one "NeonTools (n)" group, also during a capture.

## Capture and overlay

- Region, Window and Fullscreen give the exact pixels, across monitors and at 100%, 125% and 150%.
- The mode bar follows the cursor to another monitor and never appears in the image.
- The dropdown captures each monitor and all monitors.
- Esc and right-click cancel in the documented order.
- Untested: an elevated window in front, HDR, exclusive fullscreen games, an auto-hidden taskbar, Windows 10 22H2.

## Annotation

- Pen, rectangle, arrow, text and blur draw on screen as in the saved file. Undo and redo work.
- Resizing the selection crops, and strokes past the old edge come back.
- The color picker, the thickness slider and the text format bar keep their values for the next capture.

## Finish and save

- Finish and Ctrl+C copy. Paste works in Discord, a browser, Paint and Word.
- Save and Ctrl+S write to the folder and copy. Ctrl+Shift+S opens Save As.
- An existing file is never overwritten. A folder that cannot be created shows an error, and the image is still copied.
- The toast, the sound and "open folder" work when turned on.
