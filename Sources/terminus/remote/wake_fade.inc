/* SPDX-License-Identifier: GPL-3.0-only
 * Bounded iPhone18,2/24B156 wake/fade candidate for the one-shot RemoteCall.
 * It uses only GPR-returning libobjc calls and exact target-local memcpy and
 * memcmp. The selectors/ivars are checked in SpringBoard before mutation.
 * Cyanide 2's iOS 27 wake settings are the behavioral reference; this build
 * still needs on-device verification before exposing the options as working.
 */

enum {
    RCDuoLiveZeroWake = 1u << 0,
    RCDuoLiveZeroFade = 1u << 1,
    RCDuoLiveCameraFlashlight = 1u << 2,
    RCDuoLiveCameraSilentMode = 1u << 3,
    RCDuoLiveMotion120 = 1u << 4,      // SpringBoard itself
    RCDuoLiveMotion120Apps = 1u << 5,  // apps started afterwards
    RCDuoLiveWakeFadeMask = RCDuoLiveZeroWake | RCDuoLiveZeroFade,
    RCDuoLiveAllMask = RCDuoLiveWakeFadeMask |
        RCDuoLiveCameraFlashlight | RCDuoLiveCameraSilentMode |
        RCDuoLiveMotion120 | RCDuoLiveMotion120Apps,
    RCDuoWakeMaxEntries = 16,
};

typedef struct {
    uint64_t address;
    uint64_t original;
    uint64_t desired;
} RCDuoWakeEntry;

typedef struct {
    RCDuoDragCallContext call;
    uint64_t scratch;
    uint64_t setjmpFn;
    uint64_t objcGetClass;
    uint64_t objectGetClass;
    uint64_t selRegisterName;
    uint64_t classResponds;
    uint64_t classGetIvar;
    uint64_t ivarGetOffset;
    uint64_t ivarGetType;
    uint64_t objectGetIvar;
    uint64_t classGetSize;
    uint64_t strcmpFn;
    uint64_t strncmpFn;
    uint64_t objcMsgSend;
    RCDuoWakeEntry entries[RCDuoWakeMaxEntries];
    unsigned count;
    unsigned modified;
} RCDuoWakeState;

static BOOL RCDuoWakePointer(uint64_t value) {
    // A19 heap pointers carry an MTE tag in the top byte. Keep the tag in the
    // value that is passed on; only the range check ignores it.
    uint64_t address = value & UINT64_C(0x00ffffffffffffff);
    return address > UINT64_C(0x100000000) && address <= kDuoUserVAMask;
}

static BOOL RCDuoWakeCall(RCDuoWakeState *state, uint64_t function,
                           const uint64_t *arguments, NSUInteger count,
                           const uint64_t *saved, NSUInteger savedCount,
                           uint64_t *result, NSString *label,
                           NSError **error) {
    return RCDuoRemoteDispatch(
        state->call.signer, state->call.targetThread,
        state->call.originalOptions, state->call.exceptionPort,
        state->call.pending, state->call.pendingActive, function,
        arguments, count, saved, savedCount, result,
        state->call.logger, error, label);
}

// setjmp's proven x19..x28 spill places at most 80 literal bytes in a
// SpringBoard-owned scratch page. The string is consumed synchronously by
// objc_getClass, sel_registerName, or class_getInstanceVariable.
static BOOL RCDuoWakeStageName(RCDuoWakeState *state, const char *name,
                                NSError **error) {
    size_t length = name ? strlen(name) + 1 : 0;
    if (!length || length > 80) {
        if (error) *error = RCError(178, @"wake/fade runtime name is invalid");
        return NO;
    }
    uint64_t spill[10] = {0};
    memcpy(spill, name, length);
    uint64_t args[1] = {state->scratch + 0x80};
    return RCDuoWakeCall(state, state->setjmpFn, args, 1, spill, 10,
                          NULL, @"wake/fade name spill", error);
}

static BOOL RCDuoWakeRuntimeName(RCDuoWakeState *state, uint64_t function,
                                  const char *name, uint64_t *result,
                                  NSError **error) {
    if (!RCDuoWakeStageName(state, name, error)) return NO;
    uint64_t args[1] = {state->scratch + 0x80};
    return RCDuoWakeCall(state, function, args, 1, NULL, 0, result,
                          [NSString stringWithFormat:@"wake/fade resolve %s",
                            name], error);
}

static BOOL RCDuoWakeResponds(RCDuoWakeState *state, uint64_t object,
                               uint64_t selector, BOOL *responds,
                               NSError **error) {
    uint64_t cls = 0;
    uint64_t args[2] = {object, selector};
    if (!RCDuoWakeCall(state, state->objectGetClass, args, 1, NULL, 0,
                       &cls, @"wake/fade object class", error) ||
        !RCDuoWakePointer(cls)) return NO;
    args[0] = cls;
    uint64_t value = 0;
    if (!RCDuoWakeCall(state, state->classResponds, args, 2, NULL, 0,
                       &value, @"wake/fade selector check", error)) return NO;
    *responds = (value & 1u) != 0;
    return YES;
}

static BOOL RCDuoWakeMessage(RCDuoWakeState *state, uint64_t receiver,
                              uint64_t selector, uint64_t a2, uint64_t a3,
                              NSUInteger count, uint64_t *result,
                              NSError **error) {
    uint64_t args[4] = {receiver, selector, a2, a3};
    return RCDuoWakeCall(state, state->objcMsgSend, args, count, NULL, 0,
                          result, @"wake/fade objc message", error);
}

static BOOL RCDuoWakeFindIvar(RCDuoWakeState *state, uint64_t object,
                               const char *name, const char *expectedType,
                               BOOL prefixType, uint64_t *ivarOut,
                               uint64_t *address, NSError **error) {
    uint64_t cls = 0, ivar = 0, offset = 0, size = 0;
    uint64_t args[3] = {object, 0, 0};
    if (!RCDuoWakeCall(state, state->objectGetClass, args, 1, NULL, 0,
                       &cls, @"wake/fade settings class", error) ||
        !RCDuoWakePointer(cls) ||
        !RCDuoWakeStageName(state, name, error)) return NO;
    args[0] = cls;
    args[1] = state->scratch + 0x80;
    if (!RCDuoWakeCall(state, state->classGetIvar, args, 2, NULL, 0,
                       &ivar, @"wake/fade ivar lookup", error) ||
        !RCDuoWakePointer(ivar)) {
        if (error && !*error) *error = RCError(179,
            [NSString stringWithFormat:@"SpringBoard ivar %s is absent", name]);
        return NO;
    }
    // Objective-C ivar names alone do not prove an eight-byte Double field.
    // Check the actual target-side type encoding before every memory write.
    uint64_t encoding = 0, comparison = UINT64_MAX;
    args[0] = ivar;
    if (!RCDuoWakeCall(state, state->ivarGetType, args, 1, NULL, 0,
                       &encoding, @"wake/fade ivar type", error) ||
        !RCDuoWakePointer(encoding) ||
        !RCDuoWakeStageName(state, expectedType, error)) return NO;
    args[0] = encoding;
    args[1] = state->scratch + 0x80;
    args[2] = 1;
    if (!RCDuoWakeCall(state,
            prefixType ? state->strncmpFn : state->strcmpFn,
            args, prefixType ? 3 : 2, NULL, 0, &comparison,
            @"wake/fade ivar type compare", error) ||
        (uint32_t)comparison != 0) {
        if (error && !*error) *error = RCError(179,
            [NSString stringWithFormat:
                @"SpringBoard ivar %s has an unexpected type", name]);
        return NO;
    }
    args[0] = ivar;
    if (!RCDuoWakeCall(state, state->ivarGetOffset, args, 1, NULL, 0,
                       &offset, @"wake/fade ivar offset", error)) return NO;
    args[0] = cls;
    if (!RCDuoWakeCall(state, state->classGetSize, args, 1, NULL, 0,
                       &size, @"wake/fade instance size", error)) return NO;
    if (size < 16 || size > 0x10000 || offset == 0 ||
        (offset & 7) != 0 || offset > size - 8 ||
        !RCDuoWakePointer(object + offset)) {
        if (error) *error = RCError(179,
            [NSString stringWithFormat:@"unsafe SpringBoard ivar %s layout", name]);
        return NO;
    }
    if (ivarOut) *ivarOut = ivar;
    *address = object + offset;
    return YES;
}

static BOOL RCDuoWakeIvarAddress(RCDuoWakeState *state, uint64_t object,
                                  const char *name, uint64_t *address,
                                  NSError **error) {
    return RCDuoWakeFindIvar(state, object, name, "d", NO,
                             NULL, address, error);
}

static BOOL RCDuoWakeObjectIvar(RCDuoWakeState *state, uint64_t object,
                                 const char *name, uint64_t *value,
                                 NSError **error) {
    uint64_t ivar = 0, address = 0;
    if (!RCDuoWakeFindIvar(state, object, name, "@", YES,
                           &ivar, &address, error)) return NO;
    uint64_t args[2] = {object, ivar};
    if (!RCDuoWakeCall(state, state->objectGetIvar, args, 2, NULL, 0,
                       value, @"wake/fade object ivar", error)) return NO;
    if (*value && !RCDuoWakePointer(*value)) {
        if (error) *error = RCError(179,
            @"SpringBoard content wake settings pointer was invalid");
        return NO;
    }
    return YES;
}

static BOOL RCDuoWakeAdd(RCDuoWakeState *state, uint64_t address,
                          uint64_t desired, NSError **error) {
    for (unsigned index = 0; index < state->count; ++index) {
        if (state->entries[index].address != address) continue;
        if (state->entries[index].desired == desired) return YES;
        if (error) *error = RCError(180, @"conflicting wake/fade ivar target");
        return NO;
    }
    if (state->count >= RCDuoWakeMaxEntries || !RCDuoWakePointer(address)) {
        if (error) *error = RCError(180, @"too many wake/fade ivars");
        return NO;
    }
    unsigned index = state->count++;
    state->entries[index] = (RCDuoWakeEntry){
        .address = address,
        .original = state->scratch + 0x200 + index * 8,
        .desired = desired,
    };
    return YES;
}

// Restore every field that may have been modified. A failed restore is
// reported explicitly; the one-shot gate then requires a full reboot.
static BOOL RCDuoWakeRestore(RCDuoWakeState *state, NSError **error) {
    BOOL allRestored = YES;
    for (unsigned remaining = state->modified; remaining > 0; --remaining) {
        RCDuoWakeEntry *entry = &state->entries[remaining - 1];
        BOOL equal = NO;
        BOOL restored = RCDuoDragCopy(&state->call, entry->address,
                           entry->original, 8, @"wake/fade rollback", NULL) &&
            RCDuoDragEqual(&state->call, entry->address, entry->original,
                           8, &equal, @"wake/fade rollback readback", NULL) &&
            equal;
        allRestored = allRestored && restored;
    }
    if (allRestored) state->modified = 0;
    if (!allRestored && error) *error = RCError(181,
        @"SpringBoard wake/fade rollback failed; reboot required");
    return allRestored;
}

static BOOL RCDuoWakePrepare(RCDuoPACSigner *signer,
                             uint64_t targetThread, uint64_t originalOptions,
                             mach_port_t exceptionPort,
                             RCDuoExceptionMessage *pending,
                             BOOL *pendingActive, RCDuoWakeState *state,
                             krw_log_block_t logger, NSError **error) {
    // The caller supplies a freshly zero-initialized state so ARC-managed
    // block fields are never cleared with raw memset.
    state->call = (RCDuoDragCallContext){
        .signer = signer, .targetThread = targetThread,
        .originalOptions = originalOptions, .exceptionPort = exceptionPort,
        .pending = pending, .pendingActive = pendingActive,
        .memcpyFunction = (uint64_t)(uintptr_t)dlsym(RTLD_DEFAULT, "memcpy"),
        .memcmpFunction = (uint64_t)(uintptr_t)dlsym(RTLD_DEFAULT, "memcmp"),
        .logger = logger,
    };
#define RC_WAKE_SYM(field, symbol) \
    state->field = (uint64_t)(uintptr_t)dlsym(RTLD_DEFAULT, symbol)
    RC_WAKE_SYM(setjmpFn, "setjmp");
    if (!state->setjmpFn) RC_WAKE_SYM(setjmpFn, "_setjmp");
    RC_WAKE_SYM(objcGetClass, "objc_getClass");
    RC_WAKE_SYM(objectGetClass, "object_getClass");
    RC_WAKE_SYM(selRegisterName, "sel_registerName");
    RC_WAKE_SYM(classResponds, "class_respondsToSelector");
    RC_WAKE_SYM(classGetIvar, "class_getInstanceVariable");
    RC_WAKE_SYM(ivarGetOffset, "ivar_getOffset");
    RC_WAKE_SYM(ivarGetType, "ivar_getTypeEncoding");
    RC_WAKE_SYM(objectGetIvar, "object_getIvar");
    RC_WAKE_SYM(classGetSize, "class_getInstanceSize");
    RC_WAKE_SYM(strcmpFn, "strcmp");
    RC_WAKE_SYM(strncmpFn, "strncmp");
    RC_WAKE_SYM(objcMsgSend, "objc_msgSend");
#undef RC_WAKE_SYM
    if (!state->setjmpFn || !state->objcGetClass ||
        !state->objectGetClass || !state->selRegisterName ||
        !state->classResponds || !state->classGetIvar ||
        !state->ivarGetOffset || !state->ivarGetType ||
        !state->objectGetIvar || !state->classGetSize ||
        !state->strcmpFn || !state->strncmpFn ||
        !state->objcMsgSend || !state->call.memcpyFunction ||
        !state->call.memcmpFunction) {
        if (error) *error = RCError(178, @"libobjc wake/fade symbols unavailable");
        return NO;
    }
    uint64_t mallocFn = (uint64_t)(uintptr_t)dlsym(RTLD_DEFAULT, "malloc");
    if (!mallocFn || !RCDuoDragCall(&state->call, mallocFn, 0x400, 0, 0,
                                    1, NULL, 0, &state->scratch,
                                    @"wake/fade scratch", error) ||
        !RCDuoWakePointer(state->scratch)) {
        if (error && !*error) *error = RCError(178,
            @"SpringBoard wake/fade scratch allocation failed");
        return NO;
    }
    uint64_t constants[10] = {0};
    double zero = 0.0, fast = 1000.0;
    memcpy((uint8_t *)constants, &zero, sizeof zero);
    memcpy((uint8_t *)constants + 8, &fast, sizeof fast);
    uint64_t spillArgs[1] = {state->scratch};
    if (!RCDuoWakeCall(state, state->setjmpFn, spillArgs, 1, constants,
                       10, NULL, @"wake/fade constants", error)) return NO;
    return YES;
}

static BOOL RCDuoApplyWakeFade(RCDuoPACSigner *signer,
                               uint64_t targetThread, uint64_t originalOptions,
                               mach_port_t exceptionPort,
                               RCDuoExceptionMessage *pending,
                               BOOL *pendingActive, uint32_t mask,
                               RCDuoWakeState *state,
                               krw_log_block_t logger, NSError **error) {
    if (!state || !mask || (mask & ~RCDuoLiveWakeFadeMask)) {
        if (error) *error = RCError(178, @"invalid wake/fade selection");
        return NO;
    }
    if (!RCDuoWakePrepare(signer, targetThread, originalOptions,
                          exceptionPort, pending, pendingActive, state,
                          logger, error)) return NO;

    uint64_t managerClass = 0, lockManager = 0, controller = 0;
    uint64_t sharedSel = 0, ctrlSel = 0, fetchSel = 0;
    BOOL responds = NO;
    if (!RCDuoWakeRuntimeName(state, state->objcGetClass,
            "SBLockScreenManager", &managerClass, error) ||
        !RCDuoWakePointer(managerClass) ||
        !RCDuoWakeRuntimeName(state, state->selRegisterName,
            "sharedInstance", &sharedSel, error) ||
        !RCDuoWakePointer(sharedSel) ||
        !RCDuoWakeResponds(state, managerClass, sharedSel,
            &responds, error)) return NO;
    if (!responds) {
        if (!RCDuoWakeRuntimeName(state, state->selRegisterName,
                "sharedInstanceIfExists", &sharedSel, error) ||
            !RCDuoWakeResponds(state, managerClass, sharedSel,
                &responds, error) || !responds) {
            if (error && !*error) *error = RCError(179,
                @"SpringBoard lock manager accessor is absent");
            return NO;
        }
    }
    if (!RCDuoWakeMessage(state, managerClass, sharedSel, 0, 0, 2,
                          &lockManager, error) ||
        !RCDuoWakePointer(lockManager) ||
        !RCDuoWakeRuntimeName(state, state->selRegisterName,
            "screenWakeAnimationController", &ctrlSel, error) ||
        !RCDuoWakeResponds(state, lockManager, ctrlSel,
            &responds, error) || !responds ||
        !RCDuoWakeMessage(state, lockManager, ctrlSel, 0, 0, 2,
                          &controller, error) ||
        !RCDuoWakePointer(controller) ||
        !RCDuoWakeRuntimeName(state, state->selRegisterName,
            "_animationSettingsForBacklightChangeSource:isWake:",
            &fetchSel, error) ||
        !RCDuoWakeResponds(state, controller, fetchSel,
            &responds, error) || !responds) {
        if (error && !*error) *error = RCError(179,
            @"SpringBoard wake settings accessor is unavailable");
        return NO;
    }

    uint64_t outerSettings = 0;
    if (!RCDuoWakeMessage(state, controller, fetchSel, 0, 1, 4,
                          &outerSettings, error) ||
        !RCDuoWakePointer(outerSettings)) {
        if (error && !*error) *error = RCError(179,
            @"SpringBoard outer wake settings are unavailable");
        return NO;
    }
    if (mask & RCDuoLiveZeroWake) {
        static const char *names[] = {
            "_backlightFadeDuration", "_speedMultiplierForWake",
            "_speedMultiplierForLiftToWake",
        };
        for (unsigned index = 0; index < 3; ++index) {
            uint64_t address = 0;
            if (!RCDuoWakeIvarAddress(state, outerSettings, names[index],
                                      &address, error) ||
                !RCDuoWakeAdd(state, address,
                    state->scratch + (index ? 8 : 0), error)) return NO;
        }
        // Cyanide's full wake path also changes the nested content settings.
        // `object_getIvar` avoids a raw pointer read, after target-side `@`
        // type validation. A nil content object means there is no content
        // animation to adjust on this scene; other fields still apply.
        uint64_t content = 0;
        if (!RCDuoWakeObjectIvar(state, outerSettings,
                "_contentWakeSettings", &content, error)) return NO;
        if (content) {
            static const char *contentNames[] = {
                "_duration", "_speed", "_delay",
            };
            for (unsigned index = 0; index < 3; ++index) {
                uint64_t address = 0;
                if (!RCDuoWakeIvarAddress(state, content,
                        contentNames[index], &address, error) ||
                    !RCDuoWakeAdd(state, address,
                        state->scratch + (index == 1 ? 8 : 0),
                        error)) return NO;
            }
        } else {
            RCLog(logger, @"RC WAKE content settings nil; outer settings only");
        }
    }
    if (mask & RCDuoLiveZeroFade) {
        for (uint64_t source = 0; source <= 3; ++source) {
            for (uint64_t wake = 0; wake <= 1; ++wake) {
                uint64_t settings = 0, address = 0;
                if (!RCDuoWakeMessage(state, controller, fetchSel,
                        source, wake, 4, &settings, error)) return NO;
                if (!RCDuoWakePointer(settings)) continue;
                if (!RCDuoWakeIvarAddress(state, settings,
                        "_backlightFadeDuration", &address, error) ||
                    !RCDuoWakeAdd(state, address, state->scratch,
                                   error)) return NO;
            }
        }
    }
    if (!state->count) {
        if (error) *error = RCError(179,
            @"no SpringBoard wake/fade fields were discovered");
        return NO;
    }
    for (unsigned index = 0; index < state->count; ++index) {
        RCDuoWakeEntry *entry = &state->entries[index];
        BOOL equal = NO;
        if (!RCDuoDragCopy(&state->call, entry->original,
                entry->address, 8, @"wake/fade snapshot", error) ||
            !RCDuoDragEqual(&state->call, entry->address,
                entry->original, 8, &equal,
                @"wake/fade snapshot readback", error) || !equal) {
            if (error && !*error) *error = RCError(180,
                @"SpringBoard wake/fade snapshot did not match");
            return NO;
        }
    }
    for (unsigned index = 0; index < state->count; ++index) {
        RCDuoWakeEntry *entry = &state->entries[index];
        BOOL equal = NO;
        state->modified = index + 1; // include an interrupted write
        if (!RCDuoDragCopy(&state->call, entry->address, entry->desired,
                8, @"wake/fade write", error) ||
            !RCDuoDragEqual(&state->call, entry->address, entry->desired,
                8, &equal, @"wake/fade write readback", error) || !equal) {
            NSError *rollbackError = nil;
            (void)RCDuoWakeRestore(state, &rollbackError);
            if (rollbackError && error) *error = rollbackError;
            else if (error && !*error) *error = RCError(180,
                @"SpringBoard wake/fade write did not match");
            return NO;
        }
    }
    RCLog(logger, @"RC WAKE_FADE PASS mask=0x%x fields=%u readback=1",
          mask, state->count);
    return YES;
}
