# SmoothEnabler

Makes everything that moves run at 120 Hz on two research iPhones, until the
next restart. Still screens keep dropping to 10 Hz and Always-On to 1 Hz.

Supported: iPhone 17 Pro Max (`iPhone18,2`, `24B156`) and iPhone Duo
(`iPhone19,4`, `24B91034`), both iOS 27.2.1. Everything else is refused.

## Settings

| Setting | Effect |
| --- | --- |
| Home Screen | QuartzCore's `CA_FORCE_120HZ` option inside SpringBoard |
| Apps | The same option in the launch environment of every app opened afterwards |
| Camera Control | Flashlight or Silent Mode on the button, in the same run |
| Animation Speed | 17 Pro Max only |
| Activate When Opened | Activates the saved settings when the app is opened after a restart |

**Frame Rate Test** scrolls a list and times it. The app does not ask iOS for
120 Hz, so it shows 60 when "Apps" did not reach it.

## One run per restart

SpringBoard can be changed once per boot. SmoothEnabler and Samae record that
run in a shared keychain group (`SpringBoardRunGuard.m`, the same file in both
apps), so neither starts a second one. This needs both apps to be signed by
the same team. No system file is changed; a restart removes everything.

## Limits

- 120 Hz does not repair frames that finish too late, see the measurements.
- An app that was already running keeps its old rate. Settings stayed at 46-49 %
  until it was closed and opened again, then reached 84-85 %.
- QuartzCore's triple buffering (`CA_FORCE_TRIPLE_BUFFERED_LATENCY`) could
  absorb such frames, but only the render server in `backboardd` reads it.
  SpringBoard and apps cannot turn it on, so there is no switch for it.
- Apps cannot be chosen one by one: SpringBoard hands the same environment to
  each of them.
- Battery cost, games and video playback were not measured.

## Measured on the iPhone Duo

2026-12-28, outer display, same XCUITest gestures, Instruments "Hitches".
Share is the part of moving time shown at 120 Hz. Ranges are single runs.

| | Stock | Apps only | Home Screen + Apps |
| --- | --- | --- | --- |
| Settings list, 120 Hz share | 49-50 % | 83-84 % | 84-85 % |
| Home Screen pages, 120 Hz share | 44-49 % | 37-43 % | 79-93 % |
| Opening/closing, 120 Hz share | 40-43 % | 40-45 % | 83-86 % |
| Opening/closing, late time per run | 225-242 ms | 250 ms | 408-442 ms |
| Opening/closing, longest gap | 33 ms | 33 ms | 42-50 ms |

The first run after a cold app start was far worse (808-1358 ms) with either
setting and is left out of the two late rows; no such run exists for stock,
because its first recording was empty. The inner display has no stock values.

So "Apps" helps without a visible cost, while "Home Screen" shows about twice
as many 120 Hz frames in transitions but also longer gaps. The late frames
come mostly from SpringBoard and the opened app updating too slowly.

## Build

    ./scripts/build.sh <TEAM_ID> [device UDID ...]

Needs Xcode 27 and xcodegen. `Sources/terminus` comes from the Samae research
build, see `Sources/terminus/remote/PROVENANCE.md`. GPL-3.0.

`tests/SilentChainProbe.m` runs the real call chains against this process; the
build command is at the top of the file.
