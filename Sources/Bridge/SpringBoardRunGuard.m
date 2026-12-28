// SPDX-License-Identifier: GPL-3.0-only
#import "SpringBoardRunGuard.h"
#import <Security/Security.h>

static NSString *const kService = @"springboard-remotecall";

// "<team>.com.ejaeger.springboard-run"; the team comes from the group iOS
// gives an item that names none.
static NSString *RunGroup(void) {
    static NSString *group;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        NSDictionary *probe = @{
            (id)kSecClass: (id)kSecClassGenericPassword,
            (id)kSecAttrService: @"springboard-remotecall-team",
            (id)kSecAttrAccount: @"team",
            (id)kSecAttrAccessible:
                (id)kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly,
            (id)kSecReturnAttributes: @YES,
        };
        CFTypeRef found = NULL;
        OSStatus status = SecItemCopyMatching((CFDictionaryRef)probe, &found);
        if (status == errSecItemNotFound)
            status = SecItemAdd((CFDictionaryRef)probe, &found);
        NSDictionary *item = CFBridgingRelease(found);
        NSString *own = status == errSecSuccess ?
            item[(id)kSecAttrAccessGroup] : nil;
        NSRange dot = [own rangeOfString:@"."];
        if (own && dot.location != NSNotFound)
            group = [[own substringToIndex:dot.location]
                stringByAppendingString:@".com.ejaeger.springboard-run"];
    });
    return group;
}

static NSMutableDictionary *RunQuery(void) {
    NSString *group = RunGroup();
    return group ? [@{
        (id)kSecClass: (id)kSecClassGenericPassword,
        (id)kSecAttrService: kService,
        (id)kSecAttrAccount: @"boot",
        (id)kSecAttrAccessGroup: group,
    } mutableCopy] : nil;
}

NSString *SpringBoardRunOwner(NSString *boot,
                              BOOL (^sameBoot)(NSString *, NSString *)) {
    NSMutableDictionary *query = RunQuery();
    if (!query) return nil;
    query[(id)kSecReturnData] = @YES;
    CFTypeRef found = NULL;
    if (SecItemCopyMatching((CFDictionaryRef)query, &found) != errSecSuccess)
        return nil;
    NSString *text = [[NSString alloc] initWithData:CFBridgingRelease(found)
                                           encoding:NSUTF8StringEncoding];
    NSArray<NSString *> *parts = [text componentsSeparatedByString:@"\n"];
    return parts.count == 2 && sameBoot(parts[0], boot) ? parts[1] : nil;
}

BOOL SpringBoardRunClaim(NSString *boot, NSString *owner) {
    NSMutableDictionary *query = RunQuery();
    if (!query) return NO;
    NSData *data = [[NSString stringWithFormat:@"%@\n%@", boot, owner]
        dataUsingEncoding:NSUTF8StringEncoding];
    OSStatus status = SecItemUpdate((CFDictionaryRef)query,
        (CFDictionaryRef)@{(id)kSecValueData: data});
    if (status == errSecItemNotFound) {
        query[(id)kSecValueData] = data;
        query[(id)kSecAttrAccessible] =
            (id)kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly;
        status = SecItemAdd((CFDictionaryRef)query, NULL);
    }
    return status == errSecSuccess;
}
