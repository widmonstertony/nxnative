#pragma once
#import <Foundation/Foundation.h>
#import "IndependentGameHost.h"
#include "../../../gfx/nvn/msl_image.h"

// Only a signed descriptor can opt a title into separate image delivery.
// nil means use the host's normal (bundled, loose, GL or classic) resolver.
static NSDictionary *TonTonSplitReadiness(NSString *title, NSString *chain,
                                          NSString *local, NSString *graphics) {
    NSString *metadata = [graphics stringByAppendingPathComponent:@"split-msl.json"];
    NSFileManager *fm = NSFileManager.defaultManager;
    if (![fm fileExistsAtPath:metadata]) return nil;
    NSData *data = [NSData dataWithContentsOfFile:metadata];
    id spec = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
    NSDictionary *mismatch = @{@"ready":@NO, @"code":@"shader_identity_mismatch",
        @"detail":@"\u7740\u8272\u5668\u7248\u672c\u4e0e\u5f53\u524d\u6e38\u620f\u4e0d\u5339\u914d\u3002"};
    if (![spec isKindOfClass:NSDictionary.class] || ![spec[@"schema"] isEqual:@1] ||
        ![spec[@"title_id"] isEqual:title.uppercaseString] || !TonTonIndependentChain(chain) ||
        ![spec[@"chain"] isEqual:chain] || ![spec[@"bytes"] isKindOfClass:NSNumber.class] ||
        [spec[@"bytes"] longLongValue] <= 0) return mismatch;

    NSString *msl = [local stringByAppendingPathComponent:@"msl"];
    NSString *image = [msl stringByAppendingPathComponent:[chain stringByAppendingString:@".img"]];
    NSDictionary *attrs = [fm attributesOfItemAtPath:image error:NULL];
    if (![[fm attributesOfItemAtPath:msl error:NULL][NSFileType] isEqual:NSFileTypeDirectory] ||
        ![attrs[NSFileType] isEqual:NSFileTypeRegular] || ![attrs[NSFileSize] isEqual:spec[@"bytes"]] ||
        !TonTonNonemptyFile([graphics stringByAppendingPathComponent:@"dm/shader_map.tsv"]))
        return @{@"ready":@NO, @"code":@"shader_resources_missing",
                 @"detail":@"\u7740\u8272\u5668\u5c1a\u672a\u4f20\u5b8c\uff0c\u5b8c\u6210\u540e\u8bf7\u91cd\u8bd5\u3002"};

    // Never accept an old loose inputs.tsv as proof that the image is complete.
    romfs_img *img = romfs_image_open(image.fileSystemRepresentation);
    if (!img) return mismatch;
    const img_ent *entry = msl_image_find(img, "inputs.tsv");
    NSString *stamp = nil;
    if (!img->damaged && entry && entry->b > 0 && entry->b <= 65536) {
        NSMutableData *bytes = [NSMutableData dataWithLength:(NSUInteger)entry->b];
        if (romfs_image_read(img->fd, bytes.mutableBytes, bytes.length, entry->a))
            stamp = [[NSString alloc] initWithData:bytes encoding:NSUTF8StringEncoding];
    }
    romfs_image_close(img);
    NSString *row = [@"game\t" stringByAppendingString:title.uppercaseString];
    if (![[stamp componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet] containsObject:row])
        return mismatch;
    if (!TonTonNonemptyFile([local stringByAppendingPathComponent:@"romfs.img"]))
        return @{@"ready":@NO, @"code":@"game_data_incomplete",
                 @"detail":@"\u6e38\u620f\u4e3b\u8d44\u6e90\u4e0d\u5b8c\u6574\u3002"};
    return @{@"ready":@YES, @"code":@"ready", @"detail":@"\u53ef\u4ee5\u6253\u5f00",
             @"chain":[chain substringFromIndex:2], @"resources":graphics, @"mslRoot":local, @"retail":local};
}
