// SPDX-License-Identifier: GPL-3.0-only
#import <Foundation/Foundation.h>
#import <stdbool.h>

NS_ASSUME_NONNULL_BEGIN

/// Same bits as RCDuoLive* in terminus/remote/wake_fade.inc.
typedef NS_OPTIONS(uint32_t, SmoothOptions) {
    SmoothCameraFlashlight = 1u << 2,
    SmoothCameraSilent = 1u << 3,
    SmoothHomeScreen = 1u << 4,
    SmoothApps = 1u << 5,
    SmoothAll = SmoothCameraFlashlight | SmoothCameraSilent |
        SmoothHomeScreen | SmoothApps,
};

bool smooth_supported(void);
/// Animation speed was checked on iPhone18,2 / 24B156 only.
bool smooth_speed_supported(void);
bool smooth_requires_restart(void);
/// The other app that used this boot's one run, if any.
NSString *_Nullable smooth_other_owner(void);
NSString *_Nullable smooth_boot_identity(void);
bool smooth_same_boot(NSString *_Nullable a, NSString *_Nullable b);
/// Blocks for up to several minutes; call off the main thread, app active.
bool smooth_apply(uint32_t options, double coefficient,
                  NSString *_Nullable *_Nullable error);

NS_ASSUME_NONNULL_END
