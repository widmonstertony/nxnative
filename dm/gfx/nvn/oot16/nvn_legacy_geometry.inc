// General geometry replay for the Metal 3 host. The translator ABI is shared
// with nvn_geometry.inc; no game ID, shader key or discarded draw is substituted.
#include "nvn_geometry.h"
static NvProg *g_geo_program;
static id<MTLBuffer> g_geo_index_buffer,g_geo_argument_buffer;
static NSUInteger g_geo_index_offset,g_geo_index_length,g_geo_argument_offset;
static int legacy_geo_compare(const void *a,const void *b) { uint32_t x=*(const uint32_t*)a,y=*(const uint32_t*)b;return (x>y)-(x<y); }
// Only CPU primitive assembly needs a completed snapshot. Keep the submission
// fence/arenas alive until the ordinary final commit, as sub_cut does.
static void legacy_geo_cpu_snapshot(void) {
    rp_flush();rp_end();if(g_blit){enc_b_end(g_blit);g_blit=nil;}up_flush();
    id<MTLCommandBuffer> cb=g_cb;if(!cb)MDIE("[RED] Geometry snapshot outside replay");
    uint64_t frame=atomic_load(&g_cur_frame);gpu_tag_begin(frame);
    NSArray<NvDeferredRelease*> *retire=defer_take_cut_batch();
    [cb addCompletedHandler:classic_track_command(^(id<MTLCommandBuffer> done){gpu_tag_done(frame,done.GPUStartTime,done.GPUEndTime);defer_release_batch(retire);})];
    res_commit();
    oot_sample_command_commit(cb, "geometry-snapshot");
    [cb commit];[cb waitUntilCompleted];
    log_function_errors(cb,"geometry-snapshot",frame);
    if(cb.status!=MTLCommandBufferStatusCompleted)MDIE("[RED] Geometry snapshot GPU failure: %s",cb.error.description.UTF8String);
    legacy_set_replay_command(replay_cb());
    args_dirty_all();g_pso_dirty=g_dss_dirty=1;
}
static const void *legacy_geo_read(uint64_t address,uint64_t size) {
    void *raw=NULL;uint64_t off=0;
    if(!size||!mtl_addr(address,size,&raw,&off))MDIE("[RED] Geometry input is outside a registered pool");
    id<MTLBuffer> buffer=(__bridge id<MTLBuffer>)raw;
    if(!buffer.contents)MDIE("[RED] Geometry CPU assembly needs shared input storage");
    return (const uint8_t*)buffer.contents+off;
}
static id<MTLRenderPipelineState> legacy_geo_capture_pso(NvShader *vs) {
    pso_key key;static const uint32_t no_formats[8];pso_key_fill(&key,vs,nil,no_formats,0,0,1,0);key.topology=MTLPrimitiveTopologyClassPoint;key.fsfn=GEO_MARK;
    if(!g_bare_native)key.cfmt[0]=MTLPixelFormatRGBA16Float;
    id<MTLRenderPipelineState> ps=hm_get_id(&g_pso,&key);if(ps)return ps;
    NSError *error=nil;ps=[g_dev newRenderPipelineStateWithDescriptor:pso_desc(&key,vs,nil,nil,0) error:&error];
    if(!ps)MDIE("[RED] Geometry capture pipeline %s: %s",vs->key,error.localizedDescription.UTF8String);
    hm_put_id(&g_pso,&key,ps);return ps;
}
static void legacy_geometry_draw(NvProg *pr,const p_draw *arrays,const p_draw_idx *indexed) {
    NvShader *vs=pr->sh[0],*base=pr->sh[2];
    if(!vs||!vs->geo_fn||!base||!base->geo_vertices||pr->sh[3]||pr->sh[4]||S.tf_on)
        MDIE("[RED] Geometry capture pipeline is incomplete or requires tessellation/feedback");
    if(defer_has_active())defer_fallback();rp_flush();rp_end();if(g_nubd)ubd_flush();
    p_draw dw=arrays?*arrays:(p_draw){0};p_draw_idx di=indexed?*indexed:(p_draw_idx){0};
    uint64_t indirect=arrays?dw.ind:di.ind;
    if(indexed&&(di.itype<0||di.itype>2))MDIE("[RED] Invalid geometry index width");
    // Earlier compute can write either record. A queue-ordered snapshot is
    // required before the CPU reads it; capture and GS themselves stay on GPU.
    if(indexed||indirect)legacy_geo_cpu_snapshot();
    if(indirect){
        uint32_t a[5]={0};memcpy(a,legacy_geo_read(indirect,arrays?16:20),arrays?16:20);
        if(!a[0]||!a[1])return;
        if(a[0]>INT32_MAX||a[1]>INT32_MAX)MDIE("[RED] Geometry indirect count exceeds host range");
        if(arrays){dw.count=a[0];dw.instances=a[1];dw.first=a[2];dw.base_instance=a[3];dw.ind=dw.mdi_cnt=0;}
        else{di.count=a[0];di.instances=a[1];di.ibuf+=(uint64_t)a[2]<<di.itype;di.base_vertex=(int32_t)a[3];di.base_instance=a[4];di.ind=di.mdi_cnt=0;}
    }
    int prim=arrays?dw.prim:di.prim,count=arrays?dw.count:di.count,instances=arrays?dw.instances:di.instances;
    uint32_t first_instance=(uint32_t)(arrays?dw.base_instance:di.base_instance);if(count<=0)return;if(instances<0)MDIE("[RED] Negative geometry instance count");if(!instances)instances=1;
    int topology=nvn_geo_topology(prim),width=nvn_geo_width(topology);if(!width)MDIE("[RED] Unsupported geometry primitive %d",prim);
    if(!(base->geo_bg_tried&(1u<<topology))){base->geo_bg_tried|=1u<<topology;NSString *key=[@(base->key) substringToIndex:16];base->geo_bg_v[topology]=shader_get([key stringByAppendingFormat:@"_bg%d",topology],2);}
    if(!(base->geo_bg_tried&0x80)){base->geo_bg_tried|=0x80;base->geo_bgv_v=shader_get([[@(base->key) substringToIndex:16] stringByAppendingString:@"_bgv"],0);}
    NvShader *gs=base->geo_bg_v[topology],*reader=base->geo_bgv_v;
    if(!gs||!reader)MDIE("[RED] Missing geometry topology kernel or raster reader");
    NSError *error=nil;if(!gs->geo_pso)gs->geo_pso=[g_dev newComputePipelineStateWithFunction:gs->fn error:&error];
    if(!gs->geo_pso||gs->geo_pso.maxTotalThreadsPerThreadgroup<32)MDIE("[RED] Geometry compute pipeline %s: %s",gs->key,error.localizedDescription.UTF8String);
    uint32_t *order=malloc((size_t)count*4);if(!order)MDIE("[RED] Geometry primitive map allocation failed");
    int isz=indexed?1<<di.itype:0,restart=indexed&&S.restart.on;uint32_t restart_value=S.restart.index&(isz==1?255u:isz==2?65535u:UINT32_MAX),lo=UINT32_MAX,hi=0;size_t references=0;
    const uint8_t *indices=indexed?legacy_geo_read(di.ibuf,(uint64_t)count*isz):NULL;
    for(int i=0;i<count;i++){uint32_t n=i;if(indexed){n=0;memcpy(&n,indices+(size_t)i*isz,isz);}order[i]=n;if(restart&&n==restart_value)continue;lo=MIN(lo,n);hi=MAX(hi,n);references++;}
    if(!references){free(order);return;}
    int64_t first=indexed?(int64_t)lo+di.base_vertex:dw.first;uint64_t span=(uint64_t)hi-lo+1;
    if(first<0||(uint64_t)first+span>UINT32_MAX+1ull||(uint64_t)first_instance+instances>UINT32_MAX+1ull)MDIE("[RED] Geometry vertex or instance range overflows");
    size_t words=nvn_geo_assemble(prim,order,count,restart,restart_value,NULL,0);if(words==SIZE_MAX)MDIE("[RED] Geometry primitive assembly failed");
    uint64_t np=words/width;if(!np){free(order);return;}
    uint64_t groups=np*(uint64_t)instances*gs->geo_invocations;
    if(groups>UINT32_MAX||np>UINT32_MAX||span*(uint64_t)instances>(256ull<<20)/(GEO_CAPTURE_WORDS*4))MDIE("[RED] Geometry capture exceeds bounded scratch; draw splitting required");
    uint32_t emits=gs->geo_index_stride?gs->geo_vertices:0;
    uint64_t in_size=span*instances*GEO_CAPTURE_WORDS*4,out_size=emits?groups*emits*gs->geo_stride*4:4,raw_size=emits?groups*gs->geo_index_stride*4:4;
    uint64_t packed_size=emits?groups*emits*(gs->geo_output==7?3:gs->geo_output==6?2:1)*4:4,cnt_size=(groups+(groups+63)/64)*4;
    uint64_t total=in_size+out_size+raw_size+packed_size+cnt_size+words*4+references*4+sizeof(nvn_geo_capture)+sizeof(nvn_geo_pack_job)+32+20+12*255;
    if(total>(256ull<<20))MDIE("[RED] Geometry scratch exceeds 256 MiB; draw splitting required");
    id<MTLBuffer> scratch;size_t offset=arena_alloc((size_t)total,&scratch);uint8_t *cpu=(uint8_t*)scratch.contents+offset;uint64_t gpu=legacy_buffer_gpu(scratch)+offset;size_t used=0;
    uint64_t input,output,raw,packed,cnt,map,unique,info,capture,args,job;void *pinput,*poutput,*praw,*ppacked,*pcnt,*pmap,*punique,*pinfo,*pcapture,*pargs,*pjob;
    #define GEO_ALLOC(N,G,P) do{used=(used+255)&~(size_t)255;(G)=gpu+used;(P)=cpu+used;used+=(size_t)(N);}while(0)
    GEO_ALLOC(in_size,input,pinput);GEO_ALLOC(out_size,output,poutput);GEO_ALLOC(raw_size,raw,praw);GEO_ALLOC(packed_size,packed,ppacked);GEO_ALLOC(cnt_size,cnt,pcnt);
    GEO_ALLOC(words*4,map,pmap);GEO_ALLOC(references*4,unique,punique);GEO_ALLOC(32,info,pinfo);GEO_ALLOC(sizeof(nvn_geo_capture),capture,pcapture);GEO_ALLOC(20,args,pargs);GEO_ALLOC(sizeof(nvn_geo_pack_job),job,pjob);
    #undef GEO_ALLOC
    if(used>total)MDIE("[RED] Geometry scratch accounting overflow");
    (void)pinput;(void)poutput;(void)praw;(void)ppacked;(void)pcnt;
    nvn_geo_assemble(prim,order,count,restart,restart_value,pmap,words);for(size_t i=0;i<words;i++)((uint32_t*)pmap)[i]-=lo;
    size_t unique_count=0;if(indexed){size_t n=0;for(int i=0;i<count;i++)if(!(restart&&order[i]==restart_value))order[n++]=order[i];qsort(order,n,4,legacy_geo_compare);for(size_t i=0;i<n;i++)if(!i||order[i]!=order[i-1])((uint32_t*)punique)[unique_count++]=order[i];}free(order);
    uint32_t vi[8]={(uint32_t)span,(uint32_t)instances,0,0,(uint32_t)np,0,0,0};memcpy(pinfo,vi,sizeof vi);
    nvn_geo_capture cap={input,0,{(uint32_t)first,(uint32_t)span,first_instance,(uint32_t)instances},GEO_CAPTURE_WORDS,{0}};for(int i=0;i<GEO_CAPTURE_WORDS;i++)cap.slot[i]=i;memcpy(pcapture,&cap,sizeof cap);memset(pargs,0,20);
    nvn_geo_pack_job pj={raw,packed,args,(uint32_t)groups,gs->geo_index_stride,gs->geo_output,(uint32_t)(packed_size/4),cnt};memcpy(pjob,&pj,sizeof pj);
    prepare_argument_textures(vs,0);prepare_argument_textures(gs,2);prepare_argument_textures(pr->sh[1],1);if(g_blit){enc_b_end(g_blit);g_blit=nil;}
    MTLRenderPassDescriptor *pass=[MTLRenderPassDescriptor renderPassDescriptor];pass.renderTargetWidth=pass.renderTargetHeight=pass.defaultRasterSampleCount=1;
    if(!g_bare_native){pass.colorAttachments[0].texture=diag_c0_texture(1,1,1);pass.colorAttachments[0].loadAction=MTLLoadActionDontCare;pass.colorAttachments[0].storeAction=MTLStoreActionDontCare;}
    id<MTLRenderCommandEncoder> re=enc_r_begin(pass);enc_r_pso(re,legacy_geo_capture_pso(vs));bind_vbufs(re);g_draw_binst=first_instance;args_dirty_all();if(!encode_args(re,vs,0,1))MDIE("[RED] Geometry capture argument failure");
    legacy_bind_buffer(re,0,13,scratch,(NSUInteger)(capture-legacy_buffer_gpu(scratch)));legacy_use_resource(re,scratch,MTLResourceUsageWrite,0);
    if(indexed)enc_r_draw_indexed(re,MTLPrimitiveTypePoint,unique_count,MTLIndexTypeUInt32,unique,references*4,instances,di.base_vertex,first_instance);
    else enc_r_draw_instanced(re,MTLPrimitiveTypePoint,(NSUInteger)first,count,instances,first_instance);enc_r_end(re);
    g_geo_bind[0]=input;g_geo_bind[1]=output;g_geo_bind[2]=raw;g_geo_bind[3]=info;g_geo_bind[4]=map;
    id<MTLComputeCommandEncoder> ce=enc_c_begin(NULL);enc_c_pso(ce,gs->geo_pso);args_dirty_all();if(!encode_args(ce,gs,2,0))MDIE("[RED] Geometry compute argument failure");enc_c_dispatch(ce,MTLSizeMake((np+31)/32,instances,gs->geo_invocations),MTLSizeMake(32,1,1));
    if(emits){
        static id<MTLComputePipelineState> pack[3];if(!pack[2]){id<MTLLibrary> lib=host_msl_lib(g_dev,nil,"geo_pack",&error);const char *names[]={"geo_pack_count","geo_pack_scan_legacy","geo_pack_write"};for(int i=0;i<3;i++){pack[i]=[g_dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@(names[i])] error:&error];if(!pack[i])MDIE("[RED] Geometry compaction pipeline: %s",error.localizedDescription.UTF8String);}}
        legacy_use_resource(ce,scratch,MTLResourceUsageRead|MTLResourceUsageWrite,1);enc_c_args(ce,job,0);
        for(int i=0;i<3;i++){[ce memoryBarrierWithScope:MTLBarrierScopeBuffers];enc_c_pso(ce,pack[i]);enc_c_dispatch(ce,i==1?MTLSizeMake(1,1,1):MTLSizeMake((groups+63)/64,1,1),MTLSizeMake(i==1?1:64,1,1));}
    }
    enc_c_end(ce);gpu_tex_mark_program_images(pr);args_dirty_all();g_enc_pso=nil;g_enc_dss=nil;g_ed.ok=0;
    if(emits&&!S.rast_discard){NvProg *raster=[NvProg new];raster->sh[0]=reader;raster->sh[1]=pr->sh[1];g_geo_program=raster;g_geo_index_buffer=g_geo_argument_buffer=scratch;g_geo_index_offset=(NSUInteger)(packed-legacy_buffer_gpu(scratch));g_geo_argument_offset=(NSUInteger)(args-legacy_buffer_gpu(scratch));g_geo_index_length=packed_size;
        p_draw synthetic={.prim=gs->geo_output==1?0:gs->geo_output==6?1:4,.count=3,.instances=1,.base_instance=(int32_t)first_instance};g_pso_dirty=1;draw(&synthetic,NULL);g_geo_program=nil;g_geo_index_buffer=g_geo_argument_buffer=nil;args_dirty_all();g_pso_dirty=1;}
    static int once;if(!once++)MLOG("geometry compute legacy: VS %s GS %s, %llu primitives x %d instances",vs->key,gs->key,(unsigned long long)np,instances);
}
