#import <Foundation/Foundation.h>
// Begin/End called on the main thread. Only the pre-launch pass may restore.
void TTNativeCloudBegin(NSString *game, NSString *directory, dispatch_block_t ready);
void TTNativeCloudEnd(void);
void TTNativeCloudBackground(void);
