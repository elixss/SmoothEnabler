// SPDX-License-Identifier: GPL-3.0-only
// Host run (Mac Catalyst, for UIApplication):
//   SDK=$(xcrun --show-sdk-path)
//   xcrun clang -fobjc-arc -target arm64-apple-ios18.0-macabi -isysroot $SDK \
//     -iframework $SDK/System/iOSSupport/System/Library/Frameworks \
//     -Wno-unused-function -DSILENT_CHAIN_MAIN tests/SilentChainProbe.m \
//     -framework Foundation -Wl,-needed_framework,UIKit -o /tmp/chain
#import "SilentChainProbe.h"
#import <dlfcn.h>
#import <mach/mach.h>
#import <objc/message.h>
#import <objc/runtime.h>
#import <string.h>
#import <time.h>

extern const void *_dyld_get_shared_cache_range(size_t *length);
typedef void (^krw_log_block_t)(NSString *);
typedef struct { int unused; } RCDuoPACSigner;
typedef struct { int unused; } RCDuoExceptionMessage;
typedef struct {
    struct { RCDuoPACSigner *signer; uint64_t memcmpFunction; } call;
    uint64_t scratch, setjmpFn, objcGetClass, objectGetClass, selRegisterName;
    uint64_t classResponds, classGetIvar, ivarGetOffset, ivarGetType;
    uint64_t objectGetIvar, classGetSize, strcmpFn, strncmpFn, objcMsgSend;
} RCDuoWakeState;
#define RCLog(logger, ...) logger([NSString stringWithFormat:__VA_ARGS__])

#ifdef SILENT_CHAIN_MAIN
static const uint64_t kDuoUserVAMask = 0x7fffffffffffULL; // macOS is larger
#else
static const uint64_t kDuoUserVAMask = 0x7fffffffffULL; // as in duo_milestone.m
#endif
static NSUInteger gCalls, gFailAt;
static NSString *gLastCall;
static id gApplication;

static NSError *RCError(NSInteger code, NSString *message) {
    return [NSError errorWithDomain:@"Probe" code:code
        userInfo:@{NSLocalizedDescriptionKey: message}];
}
static BOOL RCDuoWakePointer(uint64_t value) {
    uint64_t address = value & UINT64_C(0x00ffffffffffffff);
    return address > UINT64_C(0x100000000) &&
        address <= kDuoUserVAMask;
}
static BOOL RCDuoTranslateSharedCacheAddress(RCDuoPACSigner *signer,
    uint64_t address, BOOL image, uint64_t *target, NSError **error,
    NSString *label) {
    *target = address;
    return YES;
}
static BOOL RCDuoWakeCall(RCDuoWakeState *state, uint64_t function,
    const uint64_t *arguments, NSUInteger count, const uint64_t *saved,
    NSUInteger savedCount, uint64_t *result, NSString *label,
    NSError **error) {
    if (++gCalls == gFailAt) {
        if (error) *error = RCError(1, @"injected failure");
        return NO;
    }
    uint64_t a[8] = {0};
    memcpy(a, arguments, count * sizeof *a);
    if (function == state->setjmpFn) {
        // Like the real spill: ten data words, then the rest of a jmp_buf.
        memset((void *)a[0], 0xa5, 0xc0);
        memcpy((void *)a[0], saved, savedCount * sizeof *saved);
        return YES;
    }
    uint64_t value = ((uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t,
        uint64_t, uint64_t, uint64_t, uint64_t))(uintptr_t)function)(
        a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
    gLastCall = [NSString stringWithFormat:@"%@ -> 0x%016llx", label, value];
    if (result) *result = value;
    return YES;
}
static BOOL RCDuoWakePrepare(RCDuoPACSigner *signer, uint64_t thread,
    uint64_t options, mach_port_t port, RCDuoExceptionMessage *pending,
    BOOL *active, RCDuoWakeState *state, krw_log_block_t logger,
    NSError **error) {
#define SYM(field, name) \
    state->field = (uint64_t)(uintptr_t)dlsym(RTLD_DEFAULT, name)
    SYM(setjmpFn, "setjmp"); SYM(objcGetClass, "objc_getClass");
    SYM(objectGetClass, "object_getClass"); SYM(classGetIvar, "class_getInstanceVariable");
    SYM(ivarGetType, "ivar_getTypeEncoding"); SYM(strcmpFn, "strcmp"); SYM(objectGetIvar, "object_getIvar");
    SYM(objcMsgSend, "objc_msgSend"); SYM(call.memcmpFunction, "memcmp");
#undef SYM
    state->scratch = (uint64_t)(uintptr_t)malloc(0x400);
    memset((void *)state->scratch, 0x5a, 0x400);
    return YES;
}

// Same names, ivar layout, encoding and asynchronous update as SpringBoard's
// class. The state getter is deliberately absent: Apple's has no selector.
@interface SBRingerControl : NSObject {
@public
    NSObject *_avscOperationsQueue;
    BOOL _ringerMuted;
    float _volume;
    NSMutableArray<NSString *> *_requests;
}
- (void)setRingerMuted:(BOOL)muted withFeedback:(BOOL)feedback
                reason:(NSString *)reason clientType:(unsigned int)type;
@end
@implementation SBRingerControl
- (void)setRingerMuted:(BOOL)muted withFeedback:(BOOL)feedback
                reason:(NSString *)reason clientType:(unsigned int)type {
    [_requests addObject:[NSString stringWithFormat:@"%d/%d/%@/%u/%d", muted,
        feedback, reason, type, NSThread.isMainThread]];
    dispatch_async(dispatch_get_main_queue(), ^{ self->_ringerMuted = muted; });
}
@end
@interface ProbeCoordinator : NSObject {
@public
    SBRingerControl *_ringerControl;
}
@end
@implementation ProbeCoordinator
@end
@interface ProbeApplication : NSObject {
@public
    ProbeCoordinator *_coordinator;
}
@end
@implementation ProbeApplication
- (id)appIntentsCoordinator { return _coordinator; }
@end

#ifdef SILENT_CHAIN_MAIN
// macOS's cache lacks SpringBoard's selectors. On the iPhone the range check
// stays real, which proves that every name used is in the shared cache.
#define _dyld_get_shared_cache_range(length) \
    (*(length) = SIZE_MAX / 2, (const void *)1)
#endif
#include "../Sources/terminus/remote/camera_silent_mode.inc"
#include "../Sources/terminus/remote/motion_120hz.inc"

// UIApplication.sharedApplication is replaced only while the code under test
// runs, so UIKit never sees the fake object.
static BOOL Build(krw_log_block_t record, NSError **error) {
    Method shared = class_getClassMethod(objc_getClass("UIApplication"),
        sel_registerName("sharedApplication"));
    id application = gApplication;
    IMP original = method_setImplementation(shared,
        imp_implementationWithBlock(^id(id self) { return application; }));
    BOOL built = RCDuoApplyCameraSilentMode(NULL, 0, 0, 0, NULL, NULL, record,
                                            error);
    imp_removeBlock(method_setImplementation(shared, original));
    return built;
}

static void Settle(void) {
    [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
}

BOOL RunSilentChainProbe(void (^record)(NSString *line)) {
    BOOL passed = YES;
    NSString *press = @"SBCaptureHardwareButtonPressNotification";
    NSUInteger total = 0;
    for (int initial = 0; initial < 2; ++initial) {
        SBRingerControl *ringer = [SBRingerControl new];
        ringer->_requests = [NSMutableArray new];
        ringer->_ringerMuted = initial;
        @autoreleasepool {
            ProbeApplication *app = [ProbeApplication new];
            app->_coordinator = [ProbeCoordinator new];
            app->_coordinator->_ringerControl = ringer;
            gApplication = app;
            NSError *error = nil;
            gCalls = gFailAt = 0;
            BOOL built = Build(record, &error);
            total = gCalls;
            if (!built) record([NSString stringWithFormat:@"SILENT_CHAIN error=%@ last=%@",
                error.localizedDescription, gLastCall]);
            passed &= built && ringer->_requests.count == 0;
            error = nil;
            BOOL again = Build(record, &error);
            passed &= !again && error != nil;
        }
        // The builder's autorelease pool is gone; only the link remains.
        NSMutableArray *expected = [NSMutableArray new];
        for (int index = 0; index < 50; ++index) {
            BOOL next = !ringer->_ringerMuted;
            [expected addObject:[NSString stringWithFormat:
                @"%d/1/SmoothEnabler Camera/1/1", next]];
            @autoreleasepool {
                [NSNotificationCenter.defaultCenter postNotificationName:press
                                                                  object:nil];
            }
            Settle();
            passed &= ringer->_ringerMuted == next;
        }
        // A change made elsewhere must be respected by the next press.
        ringer->_ringerMuted = !ringer->_ringerMuted;
        BOOL next = !ringer->_ringerMuted;
        [expected addObject:[NSString stringWithFormat:
            @"%d/1/SmoothEnabler Camera/1/1", next]];
        [NSNotificationCenter.defaultCenter postNotificationName:press object:nil];
        Settle();
        passed &= [ringer->_requests isEqualToArray:expected];
        record([NSString stringWithFormat:
            @"SILENT_CHAIN initial=%d requests=%lu calls=%lu ok=%d", initial,
            (unsigned long)ringer->_requests.count, (unsigned long)total, passed]);
        ProbeApplication *app = gApplication;
        [NSNotificationCenter.defaultCenter removeObserver:
            objc_getAssociatedObject(app->_coordinator, sel_registerName(
                "setRingerMuted:withFeedback:reason:clientType:"))];
    }
    // A failure at any single remote call must leave no observer behind.
    NSUInteger clean = 0;
    for (NSUInteger fail = 1; fail <= total; ++fail) @autoreleasepool {
        SBRingerControl *ringer = [SBRingerControl new];
        ringer->_requests = [NSMutableArray new];
        ProbeApplication *app = [ProbeApplication new];
        app->_coordinator = [ProbeCoordinator new];
        app->_coordinator->_ringerControl = ringer;
        gApplication = app;
        gCalls = 0; gFailAt = fail;
        NSError *error = nil;
        BOOL built = Build(^(NSString *line) {}, &error);
        [NSNotificationCenter.defaultCenter postNotificationName:press object:nil];
        clean += !built && error && ringer->_requests.count == 0;
    }
    gFailAt = 0;
    passed &= clean == total;
    gApplication = nil;
    record([NSString stringWithFormat:@"SILENT_CHAIN %@ failure_points=%lu/%lu",
        passed ? @"PASS" : @"FAIL", (unsigned long)clean, (unsigned long)total]);
    return passed;
}

// The real FrontBoard class: UIKit loads that framework into every app. Only
// this process is changed, and it launches no apps.
static NSDictionary *LaunchEnvironment(void) {
    return ((NSDictionary *(*)(id, SEL))objc_msgSend)(
        objc_getClass("FBApplicationProcess"),
        sel_registerName("_internalDebugEnvironmentVariables"));
}

static BOOL RunMotion120(BOOL home, BOOL apps, void (^record)(NSString *line)) {
    BOOL (*get)(unsigned) = dlsym(RTLD_DEFAULT, "CAGetDebugOption");
    void (*set)(unsigned, BOOL) = dlsym(RTLD_DEFAULT, "CASetDebugOption");
    const char *(*name)(unsigned) = dlsym(RTLD_DEFAULT, "CAGetDebugOptionEnvVariableName");
    unsigned option = 0;
    while (name && name(option) && strcmp(name(option), "CA_FORCE_120HZ")) ++option;
    if (!get || !set || !name || !name(option)) {
        record(@"MOTION120 FAIL no QuartzCore option");
        return NO;
    }
    Method method = class_getClassMethod(
        objc_getClass("FBApplicationProcess"),
        sel_registerName("_internalDebugEnvironmentVariables"));
    if (!method) { record(@"MOTION120 FAIL no FrontBoard"); return NO; }
    IMP stock = method_getImplementation(method);
    NSDictionary *stockEnvironment = LaunchEnvironment();
    BOOL active = YES, passed = YES;
    NSError *error = nil;
    gFailAt = gCalls = 0;
    @autoreleasepool {
        passed &= RCDuoApplyMotion120(NULL, 0, 0, 0, NULL, &active, home, apps, record, &error);
        if (error) record([NSString stringWithFormat:@"MOTION120 error=%@ last=%@",
            error.localizedDescription, gLastCall]);
    }
    const NSUInteger total = gCalls;
    for (int i = 0; i < 100; ++i) @autoreleasepool {
        NSMutableDictionary *environment = [NSMutableDictionary new];
        [environment addEntriesFromDictionary:
            LaunchEnvironment()];
        passed &= [environment isEqual:apps ? @{@"CA_FORCE_120HZ": @"1"} : (stockEnvironment ?: @{})];
    }
    record([NSString stringWithFormat:@"MOTION120 stock=%lu entries, now=%@",
        (unsigned long)stockEnvironment.count, [LaunchEnvironment().description
            stringByReplacingOccurrencesOfString:@"\n" withString:@" "]]);
    passed &= get(option) == home;
    NSUInteger clean = 0;
    for (NSUInteger fail = 1; fail <= total; ++fail) @autoreleasepool {
        method_setImplementation(method, stock);
        set(option, NO);
        gCalls = 0; gFailAt = fail; error = nil;
        BOOL built = RCDuoApplyMotion120(NULL, 0, 0, 0, NULL, &active, home, apps,
            ^(NSString *line) {}, &error);
        clean += !built && error && !get(option) &&
            [LaunchEnvironment()
                isEqual:stockEnvironment];
    }
    gFailAt = 0;
    method_setImplementation(method, stock);
    set(option, NO);
    passed &= total > 0 && clean == total;
    record([NSString stringWithFormat:@"MOTION120 home=%d apps=%d %@ failure_points=%lu/%lu", home, apps,
        passed ? @"PASS" : @"FAIL", (unsigned long)clean, (unsigned long)total]);
    return passed;
}

BOOL RunMotion120Probe(void (^record)(NSString *line)) {
    BOOL both = RunMotion120(YES, YES, record);
    BOOL home = RunMotion120(YES, NO, record);
    return RunMotion120(NO, YES, record) && both && home;
}

#ifdef SILENT_CHAIN_MAIN
int main(void) {
    @autoreleasepool {
        return RunSilentChainProbe(^(NSString *line) {
            printf("%s\n", line.UTF8String);
        }) && (dlopen("/System/Library/Frameworks/QuartzCore.framework/QuartzCore", RTLD_NOW),
               RunMotion120Probe(^(NSString *line) {
            printf("%s\n", line.UTF8String);
        })) ? 0 : 1;
    }
}
#endif
