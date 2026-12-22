# GTA 6 collectibles companion (2026-12-22)

A panel on the left of the picture with three tabs, and the same thing as a phone page.

- **Collect**: eight categories, 1,548 entries, grouped by area. "Got it" ticks the
  current entry and moves to the closest one left in the area.
- **Map**: coastline, roads, parks and place names, drawn from vector data. "One type" shows the
  pins of the category; "Everything" shows all 23 types (4,723 entries) in three groups, told
  apart by colour and shape (round collectibles, diamond activities, square extras), with a
  legend that hides types. Wheel or +/- zooms, dragging moves; "Bigger" widens the panel.
- **100%**: the 35 goals. Numbers can be typed from the game's Progress menu; for a goal
  with a list, ticks are added to the typed number.

Keys (rebindable): C panel, G got it, N skip.

## How it is shown

A window over fullscreen video, or a hole in it, ends its direct flip. `CompanionView`
therefore renders the panel offscreen, only when it changes, and publishes the pixels to
`OverlayStack::companion`; `GpuOverlayCompositor` draws them inside the swapchain with the
subtitles. The item itself lies under the video window (which is transparent to the
pointer) and passes mouse, wheel and number keys on. The layer is display only: it is not in
recordings, instant replay or the virtual camera. Cost while nothing changes: one small quad
per frame (plus a background copy of its rectangle in HDR10).

`CompanionView` takes the hover, so the window's own pointer watch sees nothing over the panel.
`pointerActive` tells it, which keeps the cursor and the control bar from hiding meanwhile.
The ground of the map (`CompanionMapItem`) is painted on a worker thread and shown stretched
until the new one is ready.

With no picture the same QML is an ordinary item.

## Ticking from the picture

While a capture card plays, a second `ScreenTextCapture` (`wordsOnly`, right 40 %, top half of the
picture, every 600 ms) reads the pickup counters with Windows OCR on a low-priority thread. The
presenter only adds one small region copy per read and never waits for it.
`CompanionPickup` finds counters it knows by label and total ("Cocaine Flamingos 71 / 125"), wants
each read twice, and reports a rising number as a pickup; several counters at once are the
Progress menu, from which only the numbers are taken. `CompanionModel` then ticks the entry named
in the notice, else the selected one, else asks. The wording comes from fan guides and has not
been seen on a real capture; counters with an unknown label are logged ("unknown counter").
Covered: flamingos, magazines, underwater, street art, watches, tattoo magazines, WAiNK landmarks,
curiosities and sculptures, stunts, unique weapons, card sets, the Noche wreck.
Off switch: 100% tab.

## Data and progress

`scripts/companion/build_leonida.py` builds `leonida.json` (entries) and
`leonida-map.json` (ground) in `qml/Veyra/companion/` from Open GTA 6
Map (CC BY 4.0, see THIRD_PARTY_NOTICES). Progress is in `gta6-companion.v1.json` in the data
directory; a damaged file is kept aside, never overwritten.

## Phone page

Off until turned on under 100%. It listens on port 18780 (or a free one), answers private
addresses only, and only below a random key from the QR code. It can read the list and
progress and change ticks and numbers, nothing else. Plain HTTP inside the home network.

## Checked

`veyra_companion_tests` (model, real QML offscreen with software rendering, input, phone
server) passes on Linux with Qt 6.8.3; the phone page was driven in Chromium with touch
emulation; QR codes were decoded with OpenCV. Not yet measured: delay and G-SYNC with the
panel open in fullscreen on Windows.
