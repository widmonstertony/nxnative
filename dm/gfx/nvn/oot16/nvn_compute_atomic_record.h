#pragma once
#import <Foundation/Foundation.h>
// An independently hashed compute-image ABI; the original texture ABI is never
// treated as a buffer unless its compiled companion and register proof match.
static NSString *nvn_compute_atomic_record_error(NSDictionary *json, NSString *library_digest) {
    NSDictionary *proof = json[@"compute_image_atomic"];
    if (![proof isKindOfClass:NSDictionary.class]) return @"Invalid compute atomic-image ABI";
    BOOL atomic_or = [proof[@"kind"] isEqual:@"compute-uint-or-2d-v1"] &&
                     [json[@"dm_ctl"] isEqual:@"d17eefaff4f0bc23"] && [json[@"threadgroup_size"] isEqual:@[@96,@1,@1]];
    if (![proof[@"schema"] isEqual:@1] ||
        (!atomic_or && ![proof[@"kind"] isEqual:@"compute-uint-add-2d-v1"]) ||
        ![proof[@"pixel_format"] isEqual:@"R32Uint"] ||
        ![proof[@"parameter_slot"] isEqual:@29] || ![json[@"stage"] isEqual:@"cs"] ||
        ![json[@"msl_entry_kind"] isEqual:@"kernel"] || ![json[@"entry"] isKindOfClass:NSString.class] || ![json[@"entry"] length])
        return @"Invalid compute atomic-image ABI";
    for (NSString *key in @[@"original_sha256",@"lowered_sha256",@"library_sha256"]) {
        NSString *hash = proof[key];
        if (![hash isKindOfClass:NSString.class] || hash.length != 64 ||
            [hash rangeOfCharacterFromSet:[[NSCharacterSet characterSetWithCharactersInString:@"0123456789abcdef"] invertedSet]].location != NSNotFound)
            return @"Invalid compute atomic-image digest";
    }
    // Reflection conversion validates schema/bindings; shader_load separately
    // supplies the actual library digest before this ABI can reach a dispatch.
    if (library_digest && ![proof[@"library_sha256"] isEqual:library_digest]) return @"Compute atomic-image library digest mismatch";
    if (![proof[@"image_reg"] isKindOfClass:NSNumber.class] || [proof[@"image_reg"] intValue]<0 || [proof[@"image_reg"] intValue]>=32 ||
        ![proof[@"image_aid"] isKindOfClass:NSNumber.class] || [proof[@"image_aid"] intValue]<0 || [proof[@"image_aid"] intValue]>=192 ||
        ![proof[@"image_name"] isKindOfClass:NSString.class]) return @"Invalid compute atomic-image register";
    if (![json[@"bindings"] isKindOfClass:NSArray.class]) return @"Missing compute bindings";
    NSMutableSet *ids = [NSMutableSet set]; int atomic_images = 0;
    NSMutableSet *allowed = [NSMutableSet setWithArray:@[@"img_atomic_2d",@"img",@"tex",@"samp_tex",@"samp",@"cbuf",@"sbuf",@"c1",@"support",@"drvcb"]];
    if (atomic_or) [allowed addObject:@"ubo_ptr"];
    for (NSDictionary *binding in json[@"bindings"]) {
        if (![binding isKindOfClass:NSDictionary.class]) return @"Invalid compute companion binding";
        NSNumber *aid = binding[@"arg_id"],*reg = binding[@"reg"]; NSString *kind=binding[@"kind"],*type=binding[@"msl_type"];
        if (![aid isKindOfClass:NSNumber.class] || aid.intValue<0 || aid.intValue>=192 || [ids containsObject:aid] ||
            ![allowed containsObject:kind] || ![type isKindOfClass:NSString.class] || [type containsString:@"array<"])
            return @"Unsupported or duplicate compute companion";
        [ids addObject:aid];
        int limit=([kind isEqual:@"cbuf"]||[kind isEqual:@"sbuf"]||[kind isEqual:@"ubo_ptr"])?16:([kind isEqual:@"img"]||[kind isEqual:@"img_atomic_2d"])?32:
            ([kind isEqual:@"tex"]||[kind isEqual:@"samp"]||[kind isEqual:@"samp_tex"])?256:0;
        if (limit && (![reg isKindOfClass:NSNumber.class] || reg.intValue<0 || reg.intValue>=limit)) return @"Invalid companion register";
        if (([kind isEqual:@"sbuf"] || [kind isEqual:@"ubo_ptr"]) && (![binding[@"rw"] isEqual:@NO] ||
            ![type hasPrefix:@"const device "] || ![type hasSuffix:@"*"]))
            return @"Compute atomic storage companion must be read-only";
        if ([kind isEqual:@"drvcb"] && ![binding[@"bank"] isEqual:@0] && ![binding[@"bank"] isEqual:@2] &&
            !(atomic_or && [binding[@"bank"] isEqual:@24])) return @"Unsupported driver bank";
        if ([kind isEqual:@"img_atomic_2d"]) {
            if (![aid isEqual:proof[@"image_aid"]] || ![reg isEqual:proof[@"image_reg"]] ||
                ![binding[@"msl_name"] isEqual:proof[@"image_name"]] || ![type isEqual:@"device atomic_uint*"] || ![binding[@"rw"] isEqual:@YES])
                return @"Compute atomic-image reflection/proof mismatch";
            atomic_images++;
        }
    }
    return atomic_images==1?nil:@"Expected exactly one compute atomic image";
}
