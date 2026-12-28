// SPDX-License-Identifier: GPL-3.0-only
// SpringBoard survives one RemoteCall per boot, whichever app makes it. Apps
// of one developer team record that run in a shared keychain group.
#import <Foundation/Foundation.h>

/// The app recorded for this boot, or nil. `sameBoot` compares two boot ids.
NSString *_Nullable SpringBoardRunOwner(
    NSString *_Nonnull boot,
    BOOL (^_Nonnull sameBoot)(NSString *_Nonnull, NSString *_Nonnull));
/// NO when the group is missing from this app's signature; the caller's own
/// marker then still limits the app itself.
BOOL SpringBoardRunClaim(NSString *_Nonnull boot, NSString *_Nonnull owner);
