/* SPDX-License-Identifier: GPL-3.0-only
 * Camera Control -> native Silent Mode toggle, for one boot.
 * Admitted only on iPhone18,2/24B156 and iPhone19,4/24B91034.
 *
 * Apple's own Action Button block (+[SBBlockSystemAction
 * toggleSilentModeActionWithRingerControl:instanceIdentity:name:]) reads
 * SBRingerControl's cached _ringerMuted, inverts it and calls
 * -[SBRingerControl setRingerMuted:withFeedback:reason:clientType:] with
 * client 1. That setter hands the MediaExperience request to its own queue
 * with dispatch_async, so neither the press nor this RemoteCall waits for it.
 *
 * The same three steps are built here from Foundation objects only:
 *   read   [predicate("ringerMuted == NO") evaluateWithObject:ringer]
 *   fetch  [read getReturnValue:slot]
 *   store  [set setArgument:slot atIndex:2]
 *   set    [ringer setRingerMuted:<slot> withFeedback:YES reason: clientType:1]
 *   press  [@[read, fetch, store, set] makeObjectsPerformSelector:invoke]
 * and "press" observes SBCaptureHardwareButtonPressNotification. No injected
 * code, no patched text, no file. Nothing here contacts MediaExperience while
 * SpringBoard is parked, and nothing is changed until the first press.
 *
 * read/fetch/store are run once before registration and their result is
 * compared, which has no side effect. The observer is added last.
 *
 * tests/SilentChainProbe.m compiles this very file against local calls.
 */

// Every remote call costs about a quarter of a second, mostly one kernel
// write, while SpringBoard's main thread is parked. So names and arguments are
// staged together, and only checks that guard a crash are made remotely: the
// device and build are admitted exactly, and both were checked statically.
//
// setjmp writes a whole 0xc0-byte jmp_buf, so every staging area is that
// large and only its first 80 bytes are ours.
enum {
    RCDuoSilentNames = 0x80,
    RCDuoSilentArgs = 0x200,
    RCDuoSilentSteps = 0x300,
    RCDuoSilentSlot = 0x3c8,
    RCDuoSilentCopy = 0x3d0,
    // Give up with nothing registered long before a watchdog would act.
    RCDuoSilentBudgetSeconds = 25,
};

static BOOL RCDuoSilentFail(NSError **error, NSString *message) {
    if (error && !*error) *error = RCError(185, message);
    return NO;
}

// Selectors and Foundation classes live in the shared cache, which every
// process maps at the same translated address: no remote lookup is needed.
static BOOL RCDuoSilentCached(RCDuoWakeState *state, const void *local,
                              uint64_t *target, NSString *label,
                              NSError **error) {
    size_t length = 0;
    const uint64_t base =
        (uint64_t)(uintptr_t)_dyld_get_shared_cache_range(&length);
    const uint64_t address = (uint64_t)(uintptr_t)local;
    if (!base || address < base || address - base >= length) {
        return RCDuoSilentFail(error, [NSString stringWithFormat:
            @"%@ is not in the shared cache", label]);
    }
    return RCDuoTranslateSharedCacheAddress(state->call.signer, address, NO,
                                            target, error, label);
}

static BOOL RCDuoSilentSend(RCDuoWakeState *state, uint64_t receiver,
                            const char *name, const uint64_t *values,
                            NSUInteger count, uint64_t *result,
                            NSError **error) {
    uint64_t args[6] = {receiver};
    if (count > 4 ||
        !RCDuoSilentCached(state, sel_registerName(name), &args[1],
                           @(name), error)) return NO;
    for (NSUInteger index = 0; index < count; ++index)
        args[2 + index] = values[index];
    return RCDuoWakeCall(state, state->objcMsgSend, args, 2 + count, NULL, 0,
                         result, @(name), error);
}

static BOOL RCDuoSilentObject(RCDuoWakeState *state, uint64_t receiver,
                              const char *name, const uint64_t *values,
                              NSUInteger count, uint64_t *result,
                              NSError **error) {
    *result = 0;
    if (!RCDuoSilentSend(state, receiver, name, values, count, result, error))
        return NO;
    // Small method signatures and strings are tagged pointers (bit 63).
    return RCDuoWakePointer(*result) || *result >> 63 || RCDuoSilentFail(error,
        [NSString stringWithFormat:@"SpringBoard returned no object for %s",
            name]);
}

static BOOL RCDuoSilentClass(RCDuoWakeState *state, const char *name,
                             uint64_t *result, NSError **error) {
    return RCDuoSilentCached(state, (__bridge const void *)objc_getClass(name),
                             result, @(name), error);
}

static BOOL RCDuoSilentStage(RCDuoWakeState *state, uint64_t offset,
                             const void *bytes, size_t length,
                             NSError **error) {
    uint64_t spill[10] = {0}, args[1] = {state->scratch + offset};
    if (length > sizeof spill) return RCDuoSilentFail(error,
        @"too much data staged at once");
    memcpy(spill, bytes, length);
    return RCDuoWakeCall(state, state->setjmpFn, args, 1, spill, 10, NULL,
                         @"silent staging", error);
}

// A runtime call that must return something. The value may be a PAC-signed
// Method, so nothing but zero can be rejected.
static BOOL RCDuoSilentRuntime(RCDuoWakeState *state, uint64_t function,
                               uint64_t a0, uint64_t a1, uint64_t *result,
                               NSString *label, NSError **error) {
    uint64_t args[2] = {a0, a1};
    *result = 0;
    if (!RCDuoWakeCall(state, function, args, 2, NULL, 0, result, label,
                       error)) return NO;
    return *result != 0 || RCDuoSilentFail(error, [NSString stringWithFormat:
        @"SpringBoard has no %@", label]);
}

// Each argument (B, I, q, @, :, ^v) is read from the low bytes of the staged
// word at the given remote address.
static BOOL RCDuoSilentInvocation(RCDuoWakeState *state, uint64_t receiver,
                                  const char *name, const uint64_t *addresses,
                                  NSUInteger count, BOOL retain,
                                  uint64_t *result, NSError **error) {
    uint64_t selector = 0, signature = 0, invocationClass = 0;
    if (!RCDuoSilentCached(state, sel_registerName(name), &selector,
                           @(name), error) ||
        !RCDuoSilentObject(state, receiver, "methodSignatureForSelector:",
                           &selector, 1, &signature, error) ||
        !RCDuoSilentClass(state, "NSInvocation", &invocationClass, error) ||
        !RCDuoSilentObject(state, invocationClass,
                           "invocationWithMethodSignature:", &signature, 1,
                           result, error) ||
        !RCDuoSilentSend(state, *result, "setTarget:", &receiver, 1, NULL,
                         error) ||
        !RCDuoSilentSend(state, *result, "setSelector:", &selector, 1, NULL,
                         error)) return NO;
    for (NSUInteger index = 0; index < count; ++index) {
        if (!addresses[index]) continue;
        uint64_t argument[2] = {addresses[index], 2 + index};
        if (!RCDuoSilentSend(state, *result, "setArgument:atIndex:",
                             argument, 2, NULL, error)) return NO;
    }
    return !retain || RCDuoSilentSend(state, *result, "retainArguments",
                                      NULL, 0, NULL, error);
}

static BOOL RCDuoApplyCameraSilentMode(
    RCDuoPACSigner *signer, uint64_t targetThread, uint64_t originalOptions,
    mach_port_t exceptionPort, RCDuoExceptionMessage *pending,
    BOOL *pendingActive, krw_log_block_t logger, NSError **error) {
    const uint64_t started = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
    RCDuoWakeState state = {0};
    if (!RCDuoWakePrepare(signer, targetThread, originalOptions,
                          exceptionPort, pending, pendingActive, &state,
                          logger, error)) return NO;
#define RC_SILENT_MS() \
    ((clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW) - started) / NSEC_PER_MSEC)
#define RC_SILENT_IN_TIME(step) \
    (RCLog(logger, @"RC CAMERA_SILENT step=%s elapsed_ms=%llu", step, \
           RC_SILENT_MS()), \
     RC_SILENT_MS() < RCDuoSilentBudgetSeconds * 1000 || \
        RCDuoSilentFail(error, \
            @"linking Silent Mode took too long; nothing was registered"))

    // Two bundles of C strings, one spill each.
    static const struct {
        char ringerClass[16], ringerIvar[15], mutedIvar[13], encoding[20];
    } layout = {
        "SBRingerControl", "_ringerControl", "_ringerMuted",
        "v36@0:8B16B20@24I32",
    };
    static const struct { char press[41], format[18], reason[21]; } text = {
        "SBCaptureHardwareButtonPressNotification", "ringerMuted == NO",
        "SmoothEnabler Camera",
    };
    _Static_assert(sizeof layout <= 80 && sizeof text <= 80, "spill size");
    const uint64_t names = state.scratch + RCDuoSilentNames;
#define RC_SILENT_AT(bundle, field) \
    (names + (uint64_t)((const char *)(bundle).field - (const char *)&(bundle)))

    const char *setter = "setRingerMuted:withFeedback:reason:clientType:";
    uint64_t applicationClass = 0, application = 0, coordinator = 0;
    uint64_t ivar = 0, ringer = 0, ringerClass = 0, observedClass = 0;
    uint64_t selector = 0, method = 0, encoding = 0, comparison = UINT64_MAX;
    if (!RCDuoSilentClass(&state, "UIApplication", &applicationClass, error) ||
        !RCDuoSilentObject(&state, applicationClass, "sharedApplication",
                           NULL, 0, &application, error) ||
        !RCDuoSilentObject(&state, application, "appIntentsCoordinator",
                           NULL, 0, &coordinator, error)) {
        return RCDuoSilentFail(error,
            @"SpringBoard has no app-intents coordinator yet; unlock once and retry after a restart");
    }
    uint64_t coordinatorClass = 0;
    if (!RCDuoSilentStage(&state, RCDuoSilentNames, &layout, sizeof layout,
                          error) ||
        !RCDuoSilentRuntime(&state, state.objectGetClass, coordinator, 0,
                            &coordinatorClass, @"coordinator class", error) ||
        !RCDuoSilentRuntime(&state, state.classGetIvar, coordinatorClass,
                            RC_SILENT_AT(layout, ringerIvar), &ivar,
                            @"ringer control ivar", error) ||
        !RCDuoSilentRuntime(&state, state.objectGetIvar, coordinator, ivar,
                            &ringer, @"ringer control", error) ||
        !RCDuoWakePointer(ringer) ||
        !RCDuoSilentRuntime(&state, state.objcGetClass,
                            RC_SILENT_AT(layout, ringerClass), 0,
                            &ringerClass, @"SBRingerControl class", error) ||
        !RCDuoSilentRuntime(&state, state.objectGetClass, ringer, 0,
                            &observedClass, @"ringer class", error) ||
        observedClass != ringerClass ||
        // The predicate reads this ivar through KVC, which throws when the
        // key is missing. Apple's getter is a direct method, no selector.
        !RCDuoSilentRuntime(&state, state.classGetIvar, ringerClass,
                            RC_SILENT_AT(layout, mutedIvar), &ivar,
                            @"ringer state ivar", error) ||
        !RCDuoSilentCached(&state, sel_registerName(setter), &selector,
                           @"ringer setter", error) ||
        !RCDuoSilentRuntime(&state,
            (uint64_t)(uintptr_t)dlsym(RTLD_DEFAULT, "class_getInstanceMethod"),
            ringerClass, selector, &method, @"ringer setter", error) ||
        !RCDuoSilentRuntime(&state,
            (uint64_t)(uintptr_t)dlsym(RTLD_DEFAULT, "method_getTypeEncoding"),
            method, 0, &encoding, @"ringer setter encoding", error) ||
        !RCDuoWakeCall(&state, state.strcmpFn,
                       (uint64_t[]){encoding, RC_SILENT_AT(layout, encoding)},
                       2, NULL, 0, &comparison, @"ringer setter ABI", error) ||
        (uint32_t)comparison != 0) return RCDuoSilentFail(error,
            @"SpringBoard ringer control has an unexpected layout");
    if (!RC_SILENT_IN_TIME("layout")) return NO;

    uint64_t stringClass = 0, format[2] = {0}, reason = 0, name = 0;
    uint64_t predicateClass = 0, predicate = 0, invoke = 0;
    if (!RCDuoSilentStage(&state, RCDuoSilentNames, &text, sizeof text,
                          error) ||
        !RCDuoSilentClass(&state, "NSString", &stringClass, error) ||
        !RCDuoSilentObject(&state, stringClass, "stringWithUTF8String:",
                           (uint64_t[]){RC_SILENT_AT(text, press)}, 1, &name,
                           error) ||
        !RCDuoSilentObject(&state, stringClass, "stringWithUTF8String:",
                           (uint64_t[]){RC_SILENT_AT(text, format)}, 1,
                           &format[0], error) ||
        !RCDuoSilentObject(&state, stringClass, "stringWithUTF8String:",
                           (uint64_t[]){RC_SILENT_AT(text, reason)}, 1,
                           &reason, error) ||
        !RCDuoSilentClass(&state, "NSPredicate", &predicateClass, error) ||
        !RCDuoSilentObject(&state, predicateClass,
                           "predicateWithFormat:argumentArray:", format, 2,
                           &predicate, error) ||
        !RCDuoSilentCached(&state, sel_registerName("invoke"), &invoke,
                           @"invoke", error)) {
        return RCDuoSilentFail(error,
            @"SpringBoard Silent Mode objects could not be created");
    }

    // All argument words of all invocations, one spill.
    const uint64_t slot = state.scratch + RCDuoSilentSlot;
    const uint64_t copy = state.scratch + RCDuoSilentCopy;
    const uint64_t words = state.scratch + RCDuoSilentArgs;
    const struct {
        uint64_t zero, one, two, ringer, reason, slot, invoke;
    } values = {0, 1, 2, ringer, reason, slot, invoke};
#define RC_SILENT_WORD(field) \
    (words + (uint64_t)((const char *)&values.field - (const char *)&values))
    uint64_t read = 0, fetch = 0, store = 0, set = 0, press = 0;
    // fetch and store need no retainArguments: their targets are kept by the
    // steps array and their arguments are plain pointers and integers. The
    // setter's first argument is left to store.
    if (!RCDuoSilentStage(&state, RCDuoSilentArgs, &values, sizeof values,
                          error) ||
        !RCDuoSilentInvocation(&state, predicate, "evaluateWithObject:",
                               (uint64_t[]){RC_SILENT_WORD(ringer)}, 1, YES,
                               &read, error) ||
        !RCDuoSilentInvocation(&state, read, "getReturnValue:",
                               (uint64_t[]){RC_SILENT_WORD(slot)}, 1, NO,
                               &fetch, error) ||
        !RCDuoSilentInvocation(&state, ringer, setter,
                               (uint64_t[]){0, RC_SILENT_WORD(one),
                                            RC_SILENT_WORD(reason),
                                            RC_SILENT_WORD(one)}, 4, YES,
                               &set, error) ||
        !RCDuoSilentInvocation(&state, set, "setArgument:atIndex:",
                               (uint64_t[]){RC_SILENT_WORD(slot),
                                            RC_SILENT_WORD(two)}, 2, NO,
                               &store, error)) {
        return RCDuoSilentFail(error,
            @"SpringBoard Silent Mode chain could not be created");
    }
    if (!RC_SILENT_IN_TIME("chain")) return NO;

    // Side-effect-free rehearsal: after read, fetch and store, the setter's
    // first argument must equal a separate evaluation of the predicate.
    uint64_t wanted = 0;
    if (!RCDuoSilentSend(&state, read, "invoke", NULL, 0, NULL, error) ||
        !RCDuoSilentSend(&state, fetch, "invoke", NULL, 0, NULL, error) ||
        !RCDuoSilentSend(&state, store, "invoke", NULL, 0, NULL, error) ||
        !RCDuoSilentSend(&state, predicate, "evaluateWithObject:", &ringer, 1,
                         &wanted, error) ||
        !RCDuoSilentSend(&state, set, "getArgument:atIndex:",
                         (uint64_t[]){copy, 2}, 2, NULL, error) ||
        !RCDuoWakeCall(&state, state.call.memcmpFunction,
                       (uint64_t[]){copy, (wanted & 1u) ? RC_SILENT_WORD(one)
                                                        : RC_SILENT_WORD(zero),
                                    1}, 3, NULL, 0, &comparison,
                       @"silent rehearsal compare", error) ||
        (uint32_t)comparison != 0) return RCDuoSilentFail(error,
            @"SpringBoard Silent Mode rehearsal did not match");

    const uint64_t order[4] = {read, fetch, store, set};
    uint64_t arrayClass = 0, steps = 0, centerClass = 0, center = 0;
    uint64_t previous = 0;
    uint64_t associatedGet = (uint64_t)(uintptr_t)dlsym(RTLD_DEFAULT,
        "objc_getAssociatedObject");
    uint64_t associatedSet = (uint64_t)(uintptr_t)dlsym(RTLD_DEFAULT,
        "objc_setAssociatedObject");
    if (!associatedGet || !associatedSet ||
        !RCDuoSilentStage(&state, RCDuoSilentSteps, order, sizeof order,
                          error) ||
        !RCDuoSilentClass(&state, "NSArray", &arrayClass, error) ||
        !RCDuoSilentObject(&state, arrayClass, "arrayWithObjects:count:",
                           (uint64_t[]){state.scratch + RCDuoSilentSteps, 4},
                           2, &steps, error) ||
        !RCDuoSilentInvocation(&state, steps, "makeObjectsPerformSelector:",
                               (uint64_t[]){RC_SILENT_WORD(invoke)}, 1, YES,
                               &press, error) ||
        !RCDuoSilentClass(&state, "NSNotificationCenter", &centerClass,
                          error) ||
        !RCDuoSilentObject(&state, centerClass, "defaultCenter", NULL, 0,
                           &center, error)) return RCDuoSilentFail(error,
            @"SpringBoard Silent Mode sequence could not be created");

    // The setter's selector is only a stable, unique association key.
    uint64_t associated[4] = {
        coordinator, selector, press, OBJC_ASSOCIATION_RETAIN_NONATOMIC,
    };
    if (!RCDuoWakeCall(&state, associatedGet, associated, 2, NULL, 0,
                       &previous, @"silent existing link", error)) return NO;
    if (previous) return RCDuoSilentFail(error,
        @"Silent Mode is already linked; restart before linking again");
    if (!RC_SILENT_IN_TIME("ready")) return NO;

    // The center does not retain its observer; the coordinator lives as long
    // as SpringBoard and owns the chain. Registration is the final step.
    if (!RCDuoWakeCall(&state, associatedSet, associated, 4, NULL, 0, NULL,
                       @"silent retain link", error) ||
        !RCDuoSilentSend(&state, center, "addObserver:selector:name:object:",
                         (uint64_t[]){press, invoke, name, 0}, 4, NULL,
                         error)) return RCDuoSilentFail(error,
            @"SpringBoard Silent Mode observer was not registered");
    RCLog(logger,
          @"RC CAMERA_SILENT PASS muted=%d press=0x%016llx elapsed_ms=%llu observer=1",
          (wanted & 1u) == 0, press, RC_SILENT_MS());
    return YES;
#undef RC_SILENT_WORD
#undef RC_SILENT_AT
#undef RC_SILENT_IN_TIME
#undef RC_SILENT_MS
}
