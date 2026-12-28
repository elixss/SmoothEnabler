// SPDX-License-Identifier: GPL-3.0-only
//
// One SpringBoard RemoteCall per boot. Taken from the Samae research build's
// device-proven bridge, without its file-access tokens.

#import "SmoothBridge.h"
#import "SpringBoardRunGuard.h"
#import "../terminus/krw/krw.h"
#import "../terminus/remote/duo_milestone.h"
#import "../terminus/remote/duo_worker_io.h"

#import <UIKit/UIKit.h>
#import <fcntl.h>
#import <math.h>
#import <pthread.h>
#import <stdatomic.h>
#import <sys/stat.h>
#import <sys/sysctl.h>
#import <sys/time.h>
#import <unistd.h>

static _Atomic bool gSmoothAttemptedInProcess = false;
static pthread_mutex_t gLiveLogMutex = PTHREAD_MUTEX_INITIALIZER;
static const off_t kLiveLogLimit = 4 * 1024 * 1024;

// Every kernel/RemoteCall step is appended to a bounded, fsynced file. The
// in-memory session log and NSLog can disappear when the device restarts.
// Keep this separate from the boot marker so a failed run remains diagnosable.
static void SmoothDurableLog(NSString *line) {
    if (!line.length) return;
    NSURL *documents = [NSFileManager.defaultManager
        URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask]
        .firstObject;
    if (!documents) return;
    NSURL *url = [documents URLByAppendingPathComponent:@"smooth-run.log"];
    NSString *bounded = line.length > 2048 ?
        [[line substringToIndex:2048] stringByAppendingString:@" [truncated]"] : line;
    NSData *encoded = [[bounded stringByAppendingString:@"\n"]
        dataUsingEncoding:NSUTF8StringEncoding];
    if (!encoded.length) return;
    pthread_mutex_lock(&gLiveLogMutex);
    int fd = open(url.fileSystemRepresentation,
                  O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW,
                  0600);
    if (fd >= 0) {
        struct stat info = {0};
        if (fstat(fd, &info) == 0 && S_ISREG(info.st_mode) &&
            info.st_nlink == 1 && info.st_size >= 0 &&
            info.st_size <= kLiveLogLimit &&
            encoded.length <= (NSUInteger)(kLiveLogLimit - info.st_size)) {
            const uint8_t *bytes = encoded.bytes;
            NSUInteger offset = 0;
            while (offset < encoded.length) {
                ssize_t count = write(fd, bytes + offset,
                                      encoded.length - offset);
                if (count <= 0) break;
                offset += (NSUInteger)count;
            }
            if (offset == encoded.length) (void)fsync(fd);
        }
        close(fd);
    }
    pthread_mutex_unlock(&gLiveLogMutex);
}

static NSString *SmoothSysctlString(const char *name) {
    char value[128] = {0};
    size_t size = sizeof value - 1;
    if (sysctlbyname(name, value, &size, NULL, 0) != 0) return nil;
    return @(value);
}

static NSString *SmoothBootIdentity(void) {
    NSString *session = SmoothSysctlString("kern.bootsessionuuid");
    if (session.length) return session;
    struct timeval boot = {0};
    size_t size = sizeof boot;
    if (sysctlbyname("kern.boottime", &boot, &size, NULL, 0) != 0 ||
        boot.tv_sec <= 0) return nil;
    return [NSString stringWithFormat:@"boot-%lld-%06d",
            (long long)boot.tv_sec, (int)boot.tv_usec];
}

// iOS moves kern.boottime slightly whenever it corrects the clock, so two
// readings in one boot can differ. A run needs an unlocked, active app, which
// is later than this after any restart, so another boot cannot match.
static BOOL SmoothSameBoot(NSString *recorded, NSString *current) {
    if (!recorded.length || !current.length) return NO;
    if ([recorded isEqualToString:current]) return YES;
    long long a = 0, b = 0;
    if (sscanf(recorded.UTF8String, "boot-%lld-", &a) != 1 ||
        sscanf(current.UTF8String, "boot-%lld-", &b) != 1) return NO;
    return llabs(a - b) <= 30;
}

static NSURL *SmoothMarkerURL(void) {
    NSFileManager *files = NSFileManager.defaultManager;
    NSURL *support = [files
        URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask]
        .firstObject;
    if (!support) return nil;
    NSURL *directory = [support URLByAppendingPathComponent:@"Terminus"
                                             isDirectory:YES];
    return [directory URLByAppendingPathComponent:@".remote_call_boot"];
}

static BOOL SmoothPrepareMarkerDirectory(NSURL *marker) {
    NSURL *directory = [marker URLByDeletingLastPathComponent];
    if (![NSFileManager.defaultManager createDirectoryAtURL:directory
                                withIntermediateDirectories:YES
                                                 attributes:@{NSFilePosixPermissions: @0700}
                                                      error:nil]) return NO;
    [directory setResourceValue:@YES forKey:NSURLIsExcludedFromBackupKey
                         error:nil];
    return YES;
}

static BOOL SmoothAlreadyAttempted(NSString *boot) {
    if (atomic_load_explicit(&gSmoothAttemptedInProcess,
                             memory_order_acquire)) return YES;
    NSString *previous = [NSString stringWithContentsOfURL:SmoothMarkerURL()
        encoding:NSUTF8StringEncoding error:nil];
    if (SmoothSameBoot(previous, boot)) return YES;
    return SpringBoardRunOwner(boot, ^BOOL(NSString *a, NSString *b) {
        return SmoothSameBoot(a, b);
    }) != nil;
}

static void SmoothError(NSString **error, NSString *message) {
    if (error) *error = message;
    NSLog(@"[SmoothEnabler] %@", message);
    SmoothDurableLog([@"ERROR " stringByAppendingString:message ?: @"unknown"]);
}

@interface SmoothForegroundMonitor : NSObject {
@public
    atomic_bool active;
    atomic_bool lostForeground;
}
@end

@implementation SmoothForegroundMonitor
- (void)didBecomeActive:(NSNotification *)notification {
    (void)notification;
    // A round trip through the background does not re-admit a run that
    // already started; the original target/worker snapshot may be stale.
    atomic_store_explicit(&active, true, memory_order_release);
}
- (void)willResignActive:(NSNotification *)notification {
    (void)notification;
    atomic_store_explicit(&active, false, memory_order_release);
    atomic_store_explicit(&lostForeground, true, memory_order_release);
}
@end

static void SmoothStartForegroundMonitor(
    SmoothForegroundMonitor *monitor) {
    void (^start)(void) = ^{
        BOOL initiallyActive = UIApplication.sharedApplication.applicationState ==
            UIApplicationStateActive;
        atomic_store_explicit(&monitor->active, initiallyActive,
                              memory_order_release);
        atomic_store_explicit(&monitor->lostForeground, !initiallyActive,
                              memory_order_release);
        NSNotificationCenter *center = NSNotificationCenter.defaultCenter;
        [center addObserver:monitor selector:@selector(didBecomeActive:)
                     name:UIApplicationDidBecomeActiveNotification object:nil];
        [center addObserver:monitor selector:@selector(willResignActive:)
                     name:UIApplicationWillResignActiveNotification object:nil];
        [center addObserver:monitor selector:@selector(willResignActive:)
                     name:UIApplicationDidEnterBackgroundNotification object:nil];
    };
    if (NSThread.isMainThread) start();
    else dispatch_sync(dispatch_get_main_queue(), start);
}

static void SmoothStopForegroundMonitor(
    SmoothForegroundMonitor *monitor) {
    void (^stop)(void) = ^{
        [NSNotificationCenter.defaultCenter removeObserver:monitor];
    };
    if (NSThread.isMainThread) stop();
    else dispatch_sync(dispatch_get_main_queue(), stop);
}

static BOOL SmoothMonitorIsActive(
    SmoothForegroundMonitor *monitor) {
    return atomic_load_explicit(&monitor->active, memory_order_acquire) &&
        !atomic_load_explicit(&monitor->lostForeground,
                              memory_order_acquire);
}

static UIBackgroundTaskIdentifier SmoothBeginBackgroundTask(void) {
    __block UIBackgroundTaskIdentifier identifier = UIBackgroundTaskInvalid;
    void (^begin)(void) = ^{
        if (UIApplication.sharedApplication.applicationState !=
            UIApplicationStateActive) return;
        identifier = [UIApplication.sharedApplication
            beginBackgroundTaskWithName:@"SmoothEnabler run"
            expirationHandler:^{
                // Once the target exception is armed, there is no safe
                // cancellation point. This task buys time but cannot promise
                // that iOS will keep a long ANE run alive in the background.
                NSLog(@"[SmoothEnabler] background time expired; cleanup may require reboot");
            }];
    };
    if (NSThread.isMainThread) begin();
    else dispatch_sync(dispatch_get_main_queue(), begin);
    return identifier;
}

static void SmoothEndBackgroundTask(UIBackgroundTaskIdentifier identifier) {
    if (identifier == UIBackgroundTaskInvalid) return;
    void (^end)(void) = ^{
        [UIApplication.sharedApplication endBackgroundTask:identifier];
    };
    if (NSThread.isMainThread) end();
    else dispatch_sync(dispatch_get_main_queue(), end);
}

static BOOL SmoothIsBuild(NSString *machine, NSString *build) {
    return [SmoothSysctlString("hw.machine") isEqualToString:machine] &&
        [SmoothSysctlString("kern.osversion") isEqualToString:build];
}

bool smooth_speed_supported(void) {
    return SmoothIsBuild(@"iPhone18,2", @"24B156") &&
        krw_duo_remotecall_milestone_is_supported();
}

bool smooth_supported(void) {
    return smooth_speed_supported() ||
        (SmoothIsBuild(@"iPhone19,4", @"24B91034") &&
         krw_duo_remotecall_milestone_is_supported());
}

bool smooth_requires_restart(void) {
    NSString *boot = SmoothBootIdentity();
    return !boot.length || !SmoothMarkerURL() || SmoothAlreadyAttempted(boot);
}

NSString *smooth_other_owner(void) {
    NSString *boot = SmoothBootIdentity();
    NSString *owner = boot.length ? SpringBoardRunOwner(boot,
        ^BOOL(NSString *a, NSString *b) { return SmoothSameBoot(a, b); }) : nil;
    return [owner isEqualToString:@"SmoothEnabler"] ? nil : owner;
}

NSString *smooth_boot_identity(void) { return SmoothBootIdentity(); }
bool smooth_same_boot(NSString *a, NSString *b) { return SmoothSameBoot(a, b); }

static bool SmoothApply(uint32_t liveMask, double coefficient,
                        NSString **error, SmoothForegroundMonitor *monitor) {
    static NSObject *gate;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ gate = [NSObject new]; });
    @synchronized (gate) {
        if (!smooth_supported()) {
            SmoothError(error, @"Supported only on iPhone18,2 / 24B156 and iPhone19,4 / 24B91034.");
            return false;
        }
        const uint32_t both = SmoothCameraFlashlight | SmoothCameraSilent;
        if ((!liveMask && coefficient == 1.0) || (liveMask & ~SmoothAll) ||
            (liveMask & both) == both || !isfinite(coefficient) ||
            coefficient < 0.25 || coefficient > 2.0 ||
            (coefficient != 1.0 && !smooth_speed_supported())) {
            SmoothError(error, @"Choose at least one supported option.");
            return false;
        }
        NSString *boot = SmoothBootIdentity();
        if (!boot.length) {
            SmoothError(error, @"Cannot identify this boot; no kernel work started.");
            return false;
        }
        if (SmoothAlreadyAttempted(boot)) {
            SmoothError(error, @"SpringBoard was already changed since the last restart. Restart the iPhone first.");
            return false;
        }
        NSURL *markerURL = SmoothMarkerURL();
        if (!markerURL || !SmoothPrepareMarkerDirectory(markerURL) ||
            ![boot writeToURL:markerURL atomically:YES
                     encoding:NSUTF8StringEncoding error:nil]) {
            SmoothError(error, @"Could not record the run; no kernel work started.");
            return false;
        }
        BOOL shared = SpringBoardRunClaim(boot, @"SmoothEnabler");
        atomic_store_explicit(&gSmoothAttemptedInProcess, true,
                              memory_order_release);

        krw_log_block_t logger = ^(NSString *line) { SmoothDurableLog(line); };
        SmoothDurableLog([NSString stringWithFormat:
            @"BEGIN boot=%@ mask=0x%x coefficient=%.4f shared_guard=%d target=%@/%@",
            boot, liveMask, coefficient, shared,
            SmoothSysctlString("hw.machine"),
            SmoothSysctlString("kern.osversion")]);
        int init = krw_init(logger);
        if (init == KRWStatusSlideStaged) init = krw_init(logger);
        if (init != KRWStatusOK) {
            NSString *reason = [krw_last_error() copy] ?: @"unknown error";
            int closed = krw_deinit();
            SmoothError(error, [NSString stringWithFormat:
                @"Kernel access failed (%d): %@; cleanup=%d. Restart before retrying.",
                init, reason, closed]);
            return false;
        }
        if (!SmoothMonitorIsActive(monitor)) {
            int closed = krw_deinit();
            SmoothError(error, [NSString stringWithFormat:
                @"SmoothEnabler must stay open during activation (cleanup=%d). Restart before retrying.",
                closed]);
            return false;
        }

        RCDuoWorkerIO io = {.fd = -1};
        NSError *operationError = nil;
        RCDuoWorkerIOPrepareLocalToken();
        dispatch_group_t workerGroup = dispatch_group_create();
        __block BOOL workerClean = NO;
        dispatch_group_async(workerGroup,
                             dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            workerClean = RCDuoWorkerIOServer();
        });
        BOOL connected = RCDuoWorkerIOConnect(&io, NULL, &operationError);
        BOOL attached = connected &&
            krw_duo_attach_worker_io(&io, &operationError);
        SmoothDurableLog([NSString stringWithFormat:
            @"WORKER connected=%d attached=%d", connected, attached]);
        BOOL foregroundAtArm = SmoothMonitorIsActive(monitor);
        if (attached && !foregroundAtArm) {
            operationError = [NSError errorWithDomain:@"SmoothEnabler"
                code:1 userInfo:@{NSLocalizedDescriptionKey:
                    @"SmoothEnabler left the foreground before SpringBoard RemoteCall"}];
        }
        BOOL applied = attached && foregroundAtArm &&
            krw_duo_remotecall_live_batch(
            coefficient, liveMask, ^BOOL {
                return SmoothMonitorIsActive(monitor);
            }, logger, &operationError);
        SmoothDurableLog([NSString stringWithFormat:
            @"REMOTE returned applied=%d foreground=%d", applied,
            foregroundAtArm]);
        if (attached) krw_duo_detach_worker_io();

        BOOL quarantined = krw_duo_worker_io_quarantined();
        BOOL quiesced = io.fd < 0;
        if (io.fd >= 0 && !quarantined) {
            quiesced = RCDuoWorkerIOQuiesce(&io, &operationError);
            if (quiesced) RCDuoWorkerIOClose(&io);
        }
        // A failed worker drain leaves delayed ANE work in flight. Preserve
        // its objects and require a reboot instead of deinitializing them.
        quarantined = quarantined || !quiesced;
        BOOL workerJoined = NO;
        if (!quarantined) {
            workerJoined = dispatch_group_wait(workerGroup,
                dispatch_time(DISPATCH_TIME_NOW, 210LL * NSEC_PER_SEC)) == 0;
            quarantined = !workerJoined || !workerClean;
        }
        // The worker may still be writing after a timeout. Observe its result
        // only after dispatch_group_wait has joined it.
        const BOOL workerCleanObserved = workerJoined && workerClean;
        int closed = quarantined ? KRWStatusNotReady : krw_deinit();
        BOOL success = applied && !quarantined &&
            closed == KRWStatusOK;
        SmoothDurableLog([NSString stringWithFormat:
            @"CLEANUP quiesced=%d worker_joined=%d worker_clean=%d quarantine=%d deinit=%d success=%d",
            quiesced, workerJoined, workerCleanObserved, quarantined,
            closed, success]);
        if (!success) {
            NSString *reason = operationError.localizedDescription ?:
                @"SpringBoard value was not verified";
            NSString *recovery = quarantined ?
                @"Close SmoothEnabler, then reboot before retrying." :
                @"Reboot before retrying.";
            SmoothError(error, [NSString stringWithFormat:
                @"Run incomplete: %@ (quarantined=%d, quiesced=%d, worker_joined=%d, worker_clean=%d, cleanup=%d). %@ The visible change may already be active.",
                reason, quarantined, quiesced, workerJoined,
                workerCleanObserved, closed, recovery]);
            return false;
        }
        SmoothDurableLog(@"PASS");
        return true;
    }
}

bool smooth_apply(uint32_t options, double coefficient, NSString **error) {
    SmoothForegroundMonitor *monitor = [SmoothForegroundMonitor new];
    SmoothStartForegroundMonitor(monitor);
    UIBackgroundTaskIdentifier task = SmoothBeginBackgroundTask();
    if (task == UIBackgroundTaskInvalid) {
        SmoothStopForegroundMonitor(monitor);
        SmoothError(error, @"Keep SmoothEnabler open and try again.");
        return false;
    }
    BOOL result = NO;
    @try {
        result = SmoothApply(options, coefficient, error, monitor);
    } @finally {
        SmoothEndBackgroundTask(task);
        SmoothStopForegroundMonitor(monitor);
    }
    return result;
}
