// SPDX-License-Identifier: GPL-3.0-only
// Runs camera_silent_mode.inc unchanged, with every RemoteCall replaced by a
// local call. Shared by the host test and the owned iPhone probe app.
#import <Foundation/Foundation.h>
BOOL RunSilentChainProbe(void (^record)(NSString *line));
BOOL RunMotion120Probe(void (^record)(NSString *line));
