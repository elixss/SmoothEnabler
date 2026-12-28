/* SPDX-License-Identifier: GPL-3.0-only
 * 120 Hz for everything that moves, for one boot. iPhone18,2/24B156 and
 * iPhone19,4/24B91034 only.
 *
 * QuartzCore's CA_FORCE_120HZ option makes a process ask for 120 Hz in every
 * display link and animation, instead of 80, 60 or 48. A still screen asks
 * for nothing, so the display still drops to 10 Hz and Always-On to 1 Hz.
 *
 * SpringBoard: the option is set through the exported CASetDebugOption.
 *
 * Apps: QuartzCore reads the option from the environment at launch, in every
 * process. FrontBoard, inside SpringBoard, adds the dictionary returned by
 * +[FBApplicationProcess _internalDebugEnvironmentVariables] to each app it
 * starts. That method's implementation becomes objc_getAssociatedObject,
 * whose arguments (object, key) are exactly a method's (self, _cmd); the
 * dictionary is associated with the class under the method's own selector.
 * Apps already running are unchanged until they are started again.
 *
 * Either part can be left out. No injected code, no file. A restart removes
 * both.
 */

static BOOL RCDuoApplyMotion120(
    RCDuoPACSigner *signer, uint64_t targetThread, uint64_t originalOptions,
    mach_port_t exceptionPort, RCDuoExceptionMessage *pending,
    BOOL *pendingActive, BOOL springBoard, BOOL apps,
    krw_log_block_t logger, NSError **error) {
    uint64_t setOption = (uint64_t)(uintptr_t)dlsym(RTLD_DEFAULT,
        "CASetDebugOption");
    uint64_t getOption = (uint64_t)(uintptr_t)dlsym(RTLD_DEFAULT,
        "CAGetDebugOption");
    uint64_t dlsymFn = (uint64_t)(uintptr_t)dlsym(RTLD_DEFAULT, "dlsym");
    uint64_t classMethod = (uint64_t)(uintptr_t)dlsym(RTLD_DEFAULT,
        "class_getClassMethod");
    uint64_t setImplementation = (uint64_t)(uintptr_t)dlsym(RTLD_DEFAULT,
        "method_setImplementation");
    uint64_t associatedSet = (uint64_t)(uintptr_t)dlsym(RTLD_DEFAULT,
        "objc_setAssociatedObject");
    const char *(*optionName)(unsigned) =
        (const char *(*)(unsigned))dlsym(RTLD_DEFAULT,
            "CAGetDebugOptionEnvVariableName");
    // The option's number differs between QuartzCore versions; its name does
    // not. The list ends with NULL.
    uint64_t option = 0;
    const char *candidate = NULL;
    while (optionName && (candidate = optionName((unsigned)option)) &&
           strcmp(candidate, "CA_FORCE_120HZ") != 0) ++option;
    if (!setOption || !getOption || !dlsymFn || !classMethod ||
        !setImplementation || !associatedSet || !candidate) {
        if (error) *error = RCError(186,
            @"this QuartzCore has no known 120 Hz option");
        return NO;
    }
    RCDuoWakeState state = {0};
    if (!RCDuoWakePrepare(signer, targetThread, originalOptions,
                          exceptionPort, pending, pendingActive, &state,
                          logger, error)) return NO;

    BOOL passed = YES;
    uint64_t method = 0, original = 0;
    if (apps) {
        static const struct {
            char symbol[25], processClass[21], variable[15], value[2];
        } text = {
            "objc_getAssociatedObject", "FBApplicationProcess",
            "CA_FORCE_120HZ", "1",
        };
        _Static_assert(sizeof text <= 80, "spill size");
        const uint64_t names = state.scratch + RCDuoSilentNames;
#define RC_MOTION_AT(field) \
        (names + (uint64_t)((const char *)text.field - (const char *)&text))
        uint64_t stringClass = 0, dictionaryClass = 0, pair[2] = {0};
        uint64_t dictionary = 0, processClass = 0, selector = 0;
        uint64_t getter = 0, observed = 0;
        const char *hook = "_internalDebugEnvironmentVariables";
        if (!RCDuoSilentStage(&state, RCDuoSilentNames, &text, sizeof text,
                              error) ||
            !RCDuoSilentClass(&state, "NSString", &stringClass, error) ||
            !RCDuoSilentClass(&state, "NSDictionary", &dictionaryClass, error) ||
            !RCDuoSilentObject(&state, stringClass, "stringWithUTF8String:",
                               (uint64_t[]){RC_MOTION_AT(value)}, 1, &pair[0],
                               error) ||
            !RCDuoSilentObject(&state, stringClass, "stringWithUTF8String:",
                               (uint64_t[]){RC_MOTION_AT(variable)}, 1, &pair[1],
                               error) ||
            !RCDuoSilentObject(&state, dictionaryClass,
                               "dictionaryWithObject:forKey:", pair, 2,
                               &dictionary, error) ||
            !RCDuoSilentRuntime(&state, state.objcGetClass,
                                RC_MOTION_AT(processClass), 0, &processClass,
                                @"FBApplicationProcess class", error) ||
            !RCDuoSilentCached(&state, sel_registerName(hook), &selector,
                               @(hook), error) ||
            !RCDuoSilentRuntime(&state, classMethod, processClass, selector,
                                &method, @"launch environment method", error) ||
            // dlsym in the target returns a pointer signed for the target.
            !RCDuoSilentRuntime(&state, dlsymFn, (uint64_t)(uintptr_t)RTLD_DEFAULT,
                                RC_MOTION_AT(symbol), &getter,
                                @"objc_getAssociatedObject", error)) return NO;
#undef RC_MOTION_AT

        // The dictionary must be in place before the method can return it.
        if (!RCDuoWakeCall(&state, associatedSet,
                           (uint64_t[]){processClass, selector, dictionary,
                                        OBJC_ASSOCIATION_RETAIN}, 4, NULL, 0,
                           NULL, @"motion environment", error) ||
            !RCDuoSilentRuntime(&state, setImplementation, method, getter,
                                &original, @"previous environment method", error))
            return NO;
        passed = RCDuoSilentSend(&state, processClass, hook, NULL, 0,
                                      &observed, error) &&
            observed == dictionary;
    }
    uint64_t enabled = 0;
    if (springBoard) passed = passed &&
        RCDuoWakeCall(&state, setOption, (uint64_t[]){option, 1}, 2, NULL, 0,
                      NULL, @"motion option", error) &&
        RCDuoWakeCall(&state, getOption, (uint64_t[]){option}, 1, NULL, 0,
                      &enabled, @"motion option readback", error) &&
        (enabled & 1u) != 0;
    if (!passed) {
        if (*pendingActive && apps)
            (void)RCDuoWakeCall(&state, setImplementation,
                                (uint64_t[]){method, original}, 2, NULL, 0,
                                NULL, @"motion environment rollback", NULL);
        if (*pendingActive && springBoard)
            (void)RCDuoWakeCall(&state, setOption, (uint64_t[]){option, 0}, 2,
                                NULL, 0, NULL, @"motion option rollback",
                                NULL);
        return RCDuoSilentFail(error,
            @"SpringBoard did not accept the 120 Hz change");
    }
    RCLog(logger, @"RC MOTION120 PASS springboard=%d app_environment=%d",
          springBoard, apps);
    return YES;
}
