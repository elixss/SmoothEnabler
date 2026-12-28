/* SPDX-License-Identifier: GPL-3.0-only
 * Camera Control -> native flashlight, for one boot.
 *
 * SpringBoard posts SBCaptureHardwareButtonPressNotification exactly once per
 * physical press, from -[SBCaptureHardwareButton
 * _handleButtonDownAtTimestamp:isAccessibilityEvent:], whether or not an app
 * is assigned to the button. -[SBFlashlightActivityManager
 * flashlightActivityElementRequestsTogglingFlashlight:] ignores its argument
 * and tail-calls the native toggle. Registering the live manager as an
 * observer therefore connects the two using only SpringBoard's own code: no
 * injected code, no patched text, no file. SpringBoard creates that manager
 * once at startup and SBAppIntentsCoordinator retains it, so the observer
 * lives until SpringBoard restarts.
 *
 * Checked statically in both 27.2.1 images: iPhone18,2/24B156 and
 * iPhone19,4/24B91034. Every class, selector and ivar is resolved again by
 * name inside SpringBoard before the registration.
 */

static BOOL RCDuoFlashlightFail(NSError **error, NSString *message) {
    if (error && !*error) *error = RCError(184, message);
    return NO;
}

static BOOL RCDuoApplyCameraFlashlight(
    RCDuoPACSigner *signer, uint64_t targetThread, uint64_t originalOptions,
    mach_port_t exceptionPort, RCDuoExceptionMessage *pending,
    BOOL *pendingActive, krw_log_block_t logger, NSError **error) {
    RCDuoWakeState state = {0};
    if (!RCDuoWakePrepare(signer, targetThread, originalOptions,
                          exceptionPort, pending, pendingActive, &state,
                          logger, error)) return NO;

    uint64_t applicationClass = 0, application = 0, coordinator = 0;
    uint64_t selector = 0, manager = 0, managerClass = 0, observedClass = 0;
    BOOL responds = NO;
    if (!RCDuoWakeRuntimeName(&state, state.objcGetClass, "UIApplication",
                              &applicationClass, error) ||
        !RCDuoWakePointer(applicationClass) ||
        !RCDuoWakeRuntimeName(&state, state.selRegisterName,
                              "sharedApplication", &selector, error) ||
        !RCDuoWakeMessage(&state, applicationClass, selector, 0, 0, 2,
                          &application, error) ||
        !RCDuoWakePointer(application)) {
        return RCDuoFlashlightFail(error,
            @"SpringBoard application object is unavailable");
    }
    if (!RCDuoWakeRuntimeName(&state, state.selRegisterName,
                              "appIntentsCoordinator", &selector, error) ||
        !RCDuoWakeResponds(&state, application, selector, &responds, error) ||
        !responds ||
        !RCDuoWakeMessage(&state, application, selector, 0, 0, 2,
                          &coordinator, error) ||
        !RCDuoWakePointer(coordinator)) {
        return RCDuoFlashlightFail(error,
            @"SpringBoard has no app-intents coordinator yet; unlock once and retry after a restart");
    }
    if (!RCDuoWakeObjectIvar(&state, coordinator,
                             "_flashlightActivityManager", &manager, error) ||
        !RCDuoWakePointer(manager) ||
        !RCDuoWakeRuntimeName(&state, state.objcGetClass,
                              "SBFlashlightActivityManager", &managerClass,
                              error) ||
        !RCDuoWakePointer(managerClass)) {
        return RCDuoFlashlightFail(error,
            @"SpringBoard flashlight manager is unavailable");
    }
    uint64_t args[6] = {manager};
    uint64_t toggle = 0;
    if (!RCDuoWakeCall(&state, state.objectGetClass, args, 1, NULL, 0,
                       &observedClass, @"flashlight manager class", error) ||
        observedClass != managerClass ||
        !RCDuoWakeRuntimeName(&state, state.selRegisterName,
            "flashlightActivityElementRequestsTogglingFlashlight:",
            &toggle, error) ||
        !RCDuoWakePointer(toggle) ||
        !RCDuoWakeResponds(&state, manager, toggle, &responds, error) ||
        !responds) {
        return RCDuoFlashlightFail(error,
            @"SpringBoard flashlight manager has an unexpected layout");
    }

    uint64_t stringClass = 0, stringSelector = 0, name = 0;
    uint64_t centerClass = 0, center = 0, removeSelector = 0, addSelector = 0;
    if (!RCDuoWakeRuntimeName(&state, state.objcGetClass, "NSString",
                              &stringClass, error) ||
        !RCDuoWakePointer(stringClass) ||
        !RCDuoWakeRuntimeName(&state, state.selRegisterName,
                              "stringWithUTF8String:", &stringSelector,
                              error) ||
        !RCDuoWakeStageName(&state,
            "SBCaptureHardwareButtonPressNotification", error) ||
        !RCDuoWakeMessage(&state, stringClass, stringSelector,
                          state.scratch + 0x80, 0, 3, &name, error) ||
        !name) {
        return RCDuoFlashlightFail(error,
            @"SpringBoard notification name could not be created");
    }
    if (!RCDuoWakeRuntimeName(&state, state.objcGetClass,
                              "NSNotificationCenter", &centerClass, error) ||
        !RCDuoWakePointer(centerClass) ||
        !RCDuoWakeRuntimeName(&state, state.selRegisterName,
                              "defaultCenter", &selector, error) ||
        !RCDuoWakeMessage(&state, centerClass, selector, 0, 0, 2,
                          &center, error) ||
        !RCDuoWakePointer(center) ||
        !RCDuoWakeRuntimeName(&state, state.selRegisterName,
                              "removeObserver:name:object:",
                              &removeSelector, error) ||
        !RCDuoWakeRuntimeName(&state, state.selRegisterName,
                              "addObserver:selector:name:object:",
                              &addSelector, error)) {
        return RCDuoFlashlightFail(error,
            @"SpringBoard notification center is unavailable");
    }
    // Two registrations would toggle twice per press. Dropping an earlier one
    // first makes this idempotent; it is a no-op when none exists.
    uint64_t removeArgs[5] = {center, removeSelector, manager, name, 0};
    uint64_t addArgs[6] = {center, addSelector, manager, toggle, name, 0};
    if (!RCDuoWakeCall(&state, state.objcMsgSend, removeArgs, 5, NULL, 0,
                       NULL, @"flashlight observer reset", error) ||
        !RCDuoWakeCall(&state, state.objcMsgSend, addArgs, 6, NULL, 0,
                       NULL, @"flashlight observer add", error)) {
        return RCDuoFlashlightFail(error,
            @"SpringBoard flashlight observer was not registered");
    }
    RCLog(logger, @"RC CAMERA_FLASHLIGHT PASS manager=0x%016llx observer=1",
          manager);
    return YES;
}
