# Terminus RemoteCall source

`duo_milestone.m/.h`, `duo_worker_io.m/.h`, and `offsets_24a94425.h`
were copied from the local Terminus checkout based on commit
`0d8a8480d589a60210fd8b4d599d2b688916bd49`, including its unpublished
`iPhone18,2/24B156` RemoteCall port. The device evidence for `getpid` and the
visible SpringBoard overlay is in the workspace's
`Terminus/17PM-REMOTECALL-OFFSETS.md`. This directory adds the bounded drag
coefficient operation on top of that source. It has not yet been executed on
the device.

`wake_fade.inc` adds an opt-in, bounded wake/backlight-fade candidate using
target-side libobjc selector and ivar checks. It is not part of the upstream
Terminus demo and has not been run on `iPhone18,2/24B156` hardware. Its
behavioral reference is Cyanide 2's iOS 27 wake settings implementation;
no Cyanide source file was copied.
The candidate validates target-side Objective-C type encodings before each
eight-byte Double write and includes the nested content wake settings when
the scene provides them.

Terminus is GPL-3.0; see `../LICENSE.txt`. The drag-slot instruction search
is adapted from Kolbicz's
[DarkSword-Tweaks](https://github.com/kolbicz/DarkSword-Tweaks), whose README
explicitly permits modification and ports. Cyanide 2's iOS 27 setter names
were used as a compatibility reference. No Cyanide 2 source file is copied.
