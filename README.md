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

- 120 Hz does not repair frames that finish too late. On the iPhone Duo, app
  opening and closing still showed single 25-50 ms gaps.
- QuartzCore's triple buffering (`CA_FORCE_TRIPLE_BUFFERED_LATENCY`) could
  absorb such frames, but only the render server in `backboardd` reads it.
  SpringBoard and apps cannot turn it on, so there is no switch for it.
- Apps cannot be chosen one by one: SpringBoard hands the same environment to
  each of them.
- Battery cost, games and video playback were not measured.

## Build

    ./scripts/build.sh <TEAM_ID> [device UDID ...]

Needs Xcode 27 and xcodegen. `Sources/terminus` comes from the Samae research
build, see `Sources/terminus/remote/PROVENANCE.md`. GPL-3.0.

`tests/SilentChainProbe.m` runs the real call chains against this process; the
build command is at the top of the file.
