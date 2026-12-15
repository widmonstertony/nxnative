// No GPU or guest data needed. Exercise the same async writer as the classic
// iOS hosts, including deduplication against both kinds of warm lists.
#import <Foundation/Foundation.h>
#include <assert.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>

static NSString *user;
static NSString *pso_user_path(void) { return user; }
#include "../nvn/legacy/nvn_legacy_pso_learning.h"

int main(void) {
    @autoreleasepool {
        NSString *dir = [NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
        NSFileManager *fm = NSFileManager.defaultManager;
        assert([fm createDirectoryAtPath:dir withIntermediateDirectories:NO attributes:nil error:NULL]);
        NSString *seed = [dir stringByAppendingPathComponent:@"pso_manifest.tsv"];
        user = [dir stringByAppendingPathComponent:@"pso_user.tsv"];
        setenv("DM_NVN_SHMAP", [dir stringByAppendingPathComponent:@"shader_map.tsv"].fileSystemRepresentation, 1);
        assert([@"# seed\nS\tseed\t0\n" writeToFile:seed atomically:YES encoding:NSUTF8StringEncoding error:NULL]);
        assert([@"C\told\n" writeToFile:user atomically:YES encoding:NSUTF8StringEncoding error:NULL]);
        pso_learning_start();
        pso_user_record("S\t%s\t%d\n", "seed", 0);
        pso_user_record("C\t%s\n", "old");
        for (int i = 0; i < 4; ++i) pso_user_record("R\t%s\n", "new");
        pso_user_record("incomplete");
        pso_learning_drain_timeout(5000);
        pso_learning_stats s = pso_learning_snapshot();
        assert(s.attempted == 7 && s.accepted == 6 && s.written == 1 && s.dropped == 1 && !s.failed);
        NSString *text = [NSString stringWithContentsOfFile:user encoding:NSUTF8StringEncoding error:NULL];
        assert([text isEqualToString:@"C\told\nR\tnew\n"]);
        assert([fm removeItemAtPath:dir error:NULL]);
        puts("PASS: classic Metal records each new pipeline once");
    }
}
