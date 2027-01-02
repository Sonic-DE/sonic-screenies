# Sonic Screenies Release Notes

Screenies is SonicDE's screenshot and screen recording app: capture your whole screen, a window or a region, annotate it and share it.

## Unreleased

- Behind the scenes: dropped the unused image-processing library dependency from builds.

## 6.8.4 (2026-12-29)

- Starting Screenies from a terminal or launcher with a capture option, such as `sonic-screenies -r`, takes the screenshot again instead of waiting with nothing on screen.
- Pressing Esc closes Screenies again after you take a screenshot.
- Screenies starts in desktops started with `startx` from a text console, instead of saying it needs an X11 session.
- Capturing a window works again while desktop effects are off, for example while a game has paused them.
- Behind the scenes: updated for current Qt and FFmpeg versions.

## 6.8.2 (2026-11-10)

- Now presents itself with SonicDE names and identity throughout the desktop.

## 6.8.0.1 (2026-10-24)

- Window captures now include the window frame, and capturing a see-through window no longer pulls in whatever was behind it.
- Screenies now recovers cleanly when a video recording fails to start or stops unexpectedly.

## 6.8.0 (2026-10-20)

- Spectacle is now Sonic Screenies, with a new Sonic-themed icon and SonicDE names throughout.
- Screenshot keyboard shortcuts, such as the Print Screen key, work again.
- The Screenies window no longer shows up in your full-screen screenshots.
- Capturing a window with see-through areas no longer includes the content behind it.

## 6.7.5.2 (2026-09-20)

- Spectacle is now Sonic Screenies, with a new Sonic-themed icon.

## 6.7.5.1 (2026-09-19)

- Screenshot keyboard shortcuts, such as the Print Screen key, work again.

## 6.7.5 (2026-09-12)

No SonicDE-specific changes in this release; it brings the package up to date with upstream.

## 6.7.4.2 (2026-08-23)

- Behind the scenes: simpler, more reliable detection of the image-processing library during builds.

## 6.7.4.1 (2026-08-10)

- Fixed video recording problems caused by picking the wrong colour format.

## 6.7.4 (2026-08-04)

- Picking the window under your mouse pointer works correctly again, and pressing Escape now cancels a capture as expected.

## 6.7.3.5 (2026-08-23)

- Behind the scenes: simpler, more reliable detection of the image-processing library during builds.

## 6.7.3.4 (2026-08-10)

- Picking the window under your mouse pointer works correctly again, and pressing Escape now cancels a capture as expected.
- Fixed video recording problems caused by picking the wrong colour format.

## 6.7.3.3 (2026-08-04)

- More of the app's look now uses SonicDE's Silver theme instead of Breeze.

## 6.7.3.2 (2026-08-02)

- Behind the scenes: works with the widely available version 4.7 or newer of the image-processing library.

## 6.7.3.1 (2026-07-19)

- Screen recording now works on SonicDE's X11 desktop, with Wayland support removed.
- Behind the scenes: improved code formatting and developer tooling.
