#import <Foundation/Foundation.h>

#import "krw.h"

NS_ASSUME_NONNULL_BEGIN

/// Issues read-write sandbox extension tokens for `paths` on top of an
/// initialized Terminus session (krw_init must have returned KRWStatusOK).
///
/// The process first consumes an ordinary read-write extension for its own
/// container. That extension's kernel record is then located through
/// proc -> proc_ro -> ucred -> label -> sandbox -> extension set. The exact
/// iPhone18,2/24B156 route resolves proc through the PID hash; other targets
/// use allproc. Its path length is then cleared, which makes it a prefix of
/// every path.
/// While it is in that state the sandbox lets the process issue read-write
/// extensions for the requested paths. Only the zero carrier is used on the
/// record (the unsigned-max carrier is not safe on small MTE-tagged heap
/// objects); the record is discarded afterwards by releasing its handle.
///
/// Returns path -> token; pass a token to sandbox_extension_consume() in any
/// process of the same user to gain read-write file access below that path
/// (Unix permissions still apply). Returns nil and sets `failure` on error.
FOUNDATION_EXPORT NSDictionary<NSString *, NSString *> *_Nullable
krw_sandbox_issue_tokens(NSArray<NSString *> *paths,
                         krw_log_block_t _Nullable logger,
                         NSString *_Nullable *_Nullable failure);

NS_ASSUME_NONNULL_END
