#pragma once
// Restore the upstream S/C/R warm-list format on the legacy backend. Disk work
// stays on a bounded serial utility queue, never on the frame submission path.
typedef struct { uint64_t attempted, accepted, written, dropped, failed; } pso_learning_stats;
static _Atomic uint64_t g_lps_attempted,g_lps_accepted,g_lps_written,g_lps_dropped,g_lps_failed;
static dispatch_queue_t g_lps_queue;
static dispatch_group_t g_lps_group;
static dispatch_semaphore_t g_lps_slots;
static NSMutableSet<NSString *> *g_lps_seen;
static int g_lps_fd=-1,g_lps_checked;
static uint64_t g_lps_bytes;
static void pso_learning_start(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        g_lps_queue=dispatch_queue_create("dm.legacy.pso-learning",dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL,QOS_CLASS_UTILITY,0));
        g_lps_group=dispatch_group_create();g_lps_slots=dispatch_semaphore_create(256);
    });
}
static pso_learning_stats pso_learning_snapshot(void) {
    return (pso_learning_stats){atomic_load(&g_lps_attempted),atomic_load(&g_lps_accepted),atomic_load(&g_lps_written),atomic_load(&g_lps_dropped),atomic_load(&g_lps_failed)};
}
static void pso_learning_drain_timeout(unsigned ms) {
    if(g_lps_group)dispatch_group_wait(g_lps_group,dispatch_time(DISPATCH_TIME_NOW,(int64_t)ms*NSEC_PER_MSEC));
}
static void legacy_pso_open(void) {
    if(g_lps_checked)return;g_lps_checked=1;g_lps_seen=[NSMutableSet set];
    NSString *path=pso_user_path();if(!path.length)return;
    const char *map=getenv("DM_NVN_SHMAP");
    NSMutableArray *paths=[NSMutableArray arrayWithObject:path];
    if(map)[paths addObject:[[@(map) stringByDeletingLastPathComponent] stringByAppendingPathComponent:@"pso_manifest.tsv"]];
    for(NSString *old in paths) {
        NSDictionary *attr=[NSFileManager.defaultManager attributesOfItemAtPath:old error:nil];
        if([attr fileSize]>(32u<<20)){atomic_fetch_add(&g_lps_failed,1);continue;}
        NSString *text=[NSString stringWithContentsOfFile:old encoding:NSUTF8StringEncoding error:nil];
        for(NSString *line in [text componentsSeparatedByString:@"\n"])
            if(line.length && ![line hasPrefix:@"#"])[g_lps_seen addObject:line];
    }
    struct stat st;
    if(!lstat(path.fileSystemRepresentation,&st) && (!S_ISREG(st.st_mode) || st.st_size>(32u<<20))){atomic_fetch_add(&g_lps_failed,1);return;}
    g_lps_bytes=(!lstat(path.fileSystemRepresentation,&st) ? (uint64_t)st.st_size : 0);
    g_lps_fd=open(path.fileSystemRepresentation,O_WRONLY|O_CREAT|O_APPEND|O_NOFOLLOW,0600);
    if(g_lps_fd<0)atomic_fetch_add(&g_lps_failed,1);
}
static void pso_user_record(const char *fmt, ...) {
    atomic_fetch_add(&g_lps_attempted,1);if(!pso_user_path().length)return;
    char bytes[8192];va_list ap;va_start(ap,fmt);int n=vsnprintf(bytes,sizeof bytes,fmt,ap);va_end(ap);
    if(n<2 || n>=(int)sizeof bytes || bytes[n-1]!='\n'){atomic_fetch_add(&g_lps_dropped,1);return;}
    NSString *line=[[NSString alloc] initWithBytes:bytes length:n-1 encoding:NSUTF8StringEncoding];
    if(!line){atomic_fetch_add(&g_lps_dropped,1);return;}pso_learning_start();
    if(dispatch_semaphore_wait(g_lps_slots,DISPATCH_TIME_NOW)){atomic_fetch_add(&g_lps_dropped,1);return;}
    atomic_fetch_add(&g_lps_accepted,1);
    dispatch_group_async(g_lps_group,g_lps_queue,^{@autoreleasepool{
        legacy_pso_open();
        if(g_lps_fd>=0 && ![g_lps_seen containsObject:line]) {
            if(g_lps_seen.count>=65536)atomic_fetch_add(&g_lps_dropped,1);
            else {
                NSData *data=[[line stringByAppendingString:@"\n"] dataUsingEncoding:NSUTF8StringEncoding];
                if(data.length>(32u<<20)-g_lps_bytes){atomic_fetch_add(&g_lps_dropped,1);dispatch_semaphore_signal(g_lps_slots);return;}
                ssize_t done=0;while(done<(ssize_t)data.length){ssize_t k=write(g_lps_fd,(const char*)data.bytes+done,data.length-done);if(k<0&&errno==EINTR)continue;if(k<=0)break;done+=k;}
                if(done==(ssize_t)data.length){g_lps_bytes+=data.length;[g_lps_seen addObject:line];atomic_fetch_add(&g_lps_written,1);}else atomic_fetch_add(&g_lps_failed,1);
            }
        }
        dispatch_semaphore_signal(g_lps_slots);
    }});
}
