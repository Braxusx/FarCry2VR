// Native game thread only. GOG melee sweep at 10153AC0 queries RealTree
// independently of the rigid body ray. Supply the tracked blade segment
// from both frames in place of the authored attack animation.
static bool CutBladeTrees(const float* oldHand,const float* oldTip,const float* hand,const float* tip,float speed,bool fitted,const float* observe=nullptr,fc2vr::foliage::CutArc* arc=nullptr){
    static const bool supported=[]{
        const uint8_t resolve[]={0x51,0x53,0x8b,0x5c,0x24,0x0c,0x8b,0x83,0xc0,4,0,0,0x85,0xc0,0x56,0x57};
        const uint8_t query[]={0x83,0xec,0x58,0x8b,0x44,0x24,0x34,0xf3,0x0f,0x10,0x64,0x24,0x60};
        const uint8_t impact[]={0x83,0xec,0x70,0x53,0x55,0x56,0x57,0x8b,0xbc,0x24,0x8c,0,0,0};
        const uint8_t site[]={0xe8,0xf4,0x4c,0xf5,0xff,0x84,0xc0,0x75,0x78};
        const uint8_t dispatch[]={0x8b,0x16,0x8b,0x42,0x3c,0x57,0x8b,0xce,0xff,0xd0};
        // Calls have different displacements in the two retail images.
        const uint8_t lookup[]={0xe8,0xe1,9,0x3d,0,0x83,7,0xff};
        const uint8_t prep[]={0x56,0x8b,0xf1,0x8b,0x86,0xc8,0,0,0,0x85,0xc0};
        auto matches=[](uintptr_t rva,const auto& bytes){
            auto p=(const void*)(g_base+gameaddr::LocalRva(rva));
            return !IsBadReadPtr(p,sizeof bytes) && !memcmp(p,bytes,sizeof bytes);
        };
        auto global=[](uintptr_t rva,uintptr_t target){
            uintptr_t value=0;
            memcpy(&value,(const void*)(g_base+gameaddr::LocalRva(rva)),4);
            return value==g_base+gameaddr::LocalRva(target);
        };
        auto calls=[](uint32_t at,uint32_t dest,const auto& bytes){
            auto code=reinterpret_cast<const uint8_t*>(g_base+gameaddr::LocalRva(at));
            int32_t delta;
            memcpy(&delta,code+1,4);
            return code[0]==0xe8 && uintptr_t(code)+5+delta==g_base+gameaddr::LocalRva(dest)
                && !memcmp(code+5,bytes+5,sizeof(bytes)-5);
        };
        const bool ok=gameaddr::Verified() &&
            matches(0x458e50,resolve) && matches(0x524630,query) && matches(0x459b00,impact) && matches(0x459bfa,dispatch) && matches(0x4cfd30,prep) &&
            calls(0x504e07,0x459b00,site) && calls(0x153c4a,0x524630,lookup) &&
            global(0x153b56,0x1595004) && global(0x153cf0,0x1561350) &&
            global(0x459b15,0x15630a4) && A(0x10228AD0);
        LOG("machete: RealTree sweep available=%d",int(ok));
        return ok;
    }();
    if(!supported)return false;
    float center[3];
    for(int i=0;i<3;++i)center[i]=.25f*(oldHand[i]+oldTip[i]+hand[i]+tip[i]);
    float radius=0;
    for(auto p:{oldHand,oldTip,hand,tip}){
        float r=Dist(center,p);
        if(!(r<1.f))return false;
        radius=std::max(radius,r);
    }
    if(observe && !std::isfinite(Dot3(observe,observe)))return false;
    const unsigned sample=observe?0:++tree_diag::serial;
    using namespace fc2vr::foliage;
    static UprightCache poses;
    auto scene=*reinterpret_cast<Handle**>(g_base+gameaddr::LocalRva(0x1595004));
    auto manager=*reinterpret_cast<void**>(g_base+gameaddr::LocalRva(0x1561350));
    auto table=*reinterpret_cast<void***>(g_base+gameaddr::LocalRva(0x15630a4));
    if(!scene || IsBadReadPtr(scene,sizeof(Handle)) || !scene->ent || IsBadReadPtr(scene->ent,0x118)
        || !manager || IsBadReadPtr(manager,0x5c) || !table || IsBadReadPtr(table,4) || !*table)return false;
    // Same inline pointer vector and ownership bit as 10153BE1.
    uint8_t* local[1024];
    struct List { uint8_t** rows; unsigned count,capacity; } found{local,0,0xfa01};
    using Prepare=void(__fastcall*)(void*,void*);
    using Query=void(__fastcall*)(void*,void*,const float*,float,int,List*,int,int,int);
    using Impact=bool(__fastcall*)(void*,void*,const V*,const V*,void*,int);
    ++scene->ref;
    auto owner=scene->ent;
    ((Prepare)(g_base+gameaddr::LocalRva(0x4cfd30)))(owner,nullptr);
    ((Query)(g_base+gameaddr::LocalRva(0x524630)))(owner,nullptr,observe?observe:center,observe?4.f:radius+.21f,1,&found,0,1,0);
    HandleRelease(scene);
    bool dispatched=false;
    unsigned trees=0;
    for(unsigned i=0;found.rows && i<found.count && i<128 && !dispatched;++i){
        auto row=found.rows[i];
        if(!row || IsBadReadPtr(row,0x1e) || *reinterpret_cast<uint16_t*>(row+0x1c)!=1)continue;
        auto tree=*reinterpret_cast<uint8_t**>(row);
        if(!tree || IsBadReadPtr(tree,0x20))continue;
        struct Contact {
            uint8_t flags[4]; float distance,along; uint32_t branch,kind,reserved; uint8_t* instance; uint32_t index;
            float angle,position[3]; float worldDir[3],localDir[3],worldNormal[3],point[3],localNormal[3];
        } c{};
        static_assert(sizeof(Contact)==0x6c);
        c.instance=tree;
        memcpy(&c.index,tree+0x1c,4);
        memcpy(&c.angle,tree+0x10,4);
        memcpy(c.position,tree+4,12);
        if(c.index==0xffffffffu || !std::isfinite(c.angle) || !std::isfinite(Dot3(c.position,c.position)))continue;
        ++trees;
        static_assert(offsetof(Contact,point)==0x54 && offsetof(Contact,kind)==0x10);
        fc2vr::treeprobe::Branch live[128];
        float lengths[128];
        V root=load(c.position);
        float range=observe?(root-load(observe)).sq():0;
        if(observe && (trees>24 || range<2.25f*2.25f || range>16.f))continue;
        uint32_t layout=0,model=0;
        Stalk info{};
        unsigned n=tree_diag::Live(manager,c.index,live,lengths,&layout,&model,&info);
        PoseKey key{c.index,n,layout,root,c.angle};
        if(observe){
            if(poses.record(key,range,GetTickCount64(),live,lengths))
                DLOG("capture tree=%u n=%u topology=%u range=%.2f",c.index,n,layout,sqrtf(range));
            continue;
        }
        float allowed[128],limit=0;
        if(arc && arc->count && !layout)continue;
        if(layout)tree_diag::Read(g_base,gameaddr::LocalRva(0xef0f04)+2*4,limit);
        if(!(limit>.001f && limit<.1f))limit=0;
        for(unsigned j=0;j<n;j++){
            bool eligible=!arc || arc->available(c.index,info.group[j]);
            allowed[j]=eligible?lengths[j]:0.f;
        }
        Retry retry;
        retry.find(live,allowed,n,load(c.position),c.angle,load(oldHand),load(oldTip),load(hand),load(tip),info.radius,limit);
        V origin,dir;
        if(!retry.ray(origin,dir)){
            if(trees==1)DLOG("id=%u tree=%u fit=%d n=%u nearest_mm=%.1f no_ray",
                sample,c.index,int(fitted),n,retry.nearest<1e6f?sqrtf(retry.nearest)*1000.f:-1.f);
            continue;
        }
        // The ray routine's return can mean penetration. Validate its actual
        // contact first with dispatch off. Only then allow one native impact.
        c.kind=2; // GOG light projectile threshold (0.055 m)
        c.branch=~0u;
        Contact probe=c;
        auto impact=(Impact)(g_base+gameaddr::LocalRva(0x459b00));
        bool hit=impact(manager,nullptr,&origin,&dir,&probe,0);
        float offset=(load(probe.point)-retry.target).sq();
        bool valid=hit && probe.flags[1] && probe.branch<n && !live[probe.branch].skip &&
            offset<.01f && probe.distance>=0 && probe.distance<=.24f;
        // Keep the actual contact for an in-limit first hit. Only a verified
        // non-break or over-limit radius can request a same-stalk alternate.
        const unsigned source=probe.branch;
        bool redirected=false;
        if(valid && layout){
            tree_diag::groupInfo(info,model,source,c.kind);
            bool repeat=tree_diag::attempts.failed(key,source,GetTickCount64());
            bool over=info.limit>0 && info.radius[source]>info.limit;
            unsigned candidate=source;
            float separation=0;
            int checked=-1;
            if((repeat || over) && source==retry.branch && info.ready(source,n)){
                float yaw=c.angle*.017453293f,cs=cosf(yaw),sn=sinf(yaw);
                V local=world(load(probe.point)-root,{},cs,-sn),target{};
                candidate=info.thinner(source,n,live,lengths,local,target);
                if(candidate!=source){
                    Retry next=retry;
                    next.target=world(target,root,cs,sn);
                    next.stem=world(load(live[candidate].axis),{},cs,sn);
                    separation=sqrtf((target-local).sq());
                    V start,heading;
                    if(next.ray(start,heading)){
                        Contact trial=c;
                        bool foundAlt=impact(manager,nullptr,&start,&heading,&trial,0);
                        checked=foundAlt?int(trial.branch):-2;
                        float error=(load(trial.point)-next.target).sq();
                        if(foundAlt && trial.flags[1] && trial.branch==candidate && error<.01f &&
                           trial.distance>=0 && trial.distance<=.24f){
                            origin=start;dir=heading;probe=trial;offset=error;redirected=true;
                        }
                    }
                }
            }
            DLOG("id=%u tree=%u src=%u group=%d first=%d end=%d block=%d state=%.3f radius_mm=%.2f limit_mm=%.2f over=%d repeat=%d candidate=%u candidate_mm=%.2f shift_mm=%.1f checked=%d redirected=%d",
                sample,c.index,source,info.group[source],info.start,info.end,info.blocked,info.state,
                info.radius[source]*1000.f,info.limit*1000.f,int(over),int(repeat),candidate,
                info.radius[candidate]*1000.f,separation*1000.f,checked,int(redirected));
        }
        // A native probe can land on a different stalk than the one aimed at.
        if(valid && arc && arc->count && (!arc->available(c.index,info.group[probe.branch]) ||
           info.group[probe.branch]!=info.group[retry.branch] || !info.ready(probe.branch,n) ||
           info.radius[probe.branch]>info.limit))valid=false;
        int result=-1; bool confirmed=true;
        const Pose* pose=poses.get(key,GetTickCount64());
        Mapping mapping;
        bool mapped=false;
        if(valid && !redirected && pose && probe.branch==retry.branch &&
           mapping.map(*pose,probe.branch,live[probe.branch],lengths[probe.branch],load(probe.point))){
            // Reproduce the resolve + virtual impact call at 10459BE4 after the
            // live probe. Transform only our private copy, never the live tree.
            Contact adjusted=probe;
            auto store=[](float* dst,V v){dst[0]=v.x;dst[1]=v.y;dst[2]=v.z;};
            float yaw=c.angle*.017453293f;
            store(adjusted.point,mapping.point);
            store(adjusted.localDir,mapping.rotate(load(probe.localDir)));
            store(adjusted.localNormal,mapping.rotate(load(probe.localNormal)));
            store(adjusted.worldDir,world(load(adjusted.localDir),{},cosf(yaw),sinf(yaw)));
            store(adjusted.worldNormal,world(load(adjusted.localNormal),{},cosf(yaw),sinf(yaw)));
            using Resolve=void*(__fastcall*)(void*,void*,void*,unsigned,int,int);
            using Apply=void(__fastcall*)(void*,void*,Contact*);
            if(load(adjusted.worldDir).sq()<2 && load(adjusted.worldNormal).sq()<2){
                void* active=((Resolve)(g_base+gameaddr::LocalRva(0x458e50)))(manager,nullptr,(void*)uintptr_t(model),c.index,0,1);
                uintptr_t vt=0,fn=0;
                if(active && tree_diag::Read(uintptr_t(active),0,vt) && tree_diag::Read(vt,0x3c,fn) &&
                   fn>=g_base+0x1000 && fn<g_base+0xd79b16){
                    ((Apply)fn)(active,nullptr,&adjusted);
                    mapped=dispatched=true;
                    result=-2; // direct native dispatch, no penetration return
                }
            }
        }
        if(valid && !mapped){
            Contact applied=c;
            result=int(impact(manager,nullptr,&origin,&dir,&applied,1));
            // Consume the swing once the damage call has run, even if the
            // engine selected a different piece during the second query.
            dispatched=true;
            confirmed=applied.flags[1] && applied.branch==probe.branch;
            if(!confirmed)
                DLOG("id=%u uncertain impact requested=%u returned=%u",sample,probe.branch,applied.branch);
        }
        if(dispatched && arc){
            int group=layout?info.group[probe.branch]:-1;
            arc->note(c.index,group,sample,confirmed);
            DLOG("arc=%u contact=%u tree=%u group=%d id=%u confirmed=%d",arc->first,arc->count,c.index,group,sample,int(confirmed));
        }
        if(dispatched && confirmed)tree_diag::Watch(sample,c.index,probe.branch,n,live,key);
        DLOG("id=%u tree=%u topology=%u cached=%d mapped=%d shift_mm=%.1f live_z=%.3f upright_z=%.3f",
            sample,c.index,layout,int(pose!=nullptr),int(mapped),mapping.shift*1000.f,
            valid?live[probe.branch].origin[2]:-1.f,valid && pose?pose->seg[probe.branch].base.z:-1.f);
        DLOG("id=%u tree=%u fit=%d speed=%.2f aim=%u gap_mm=%.1f probe=%d branch=%u distance=%.3f offset_mm=%.1f dispatch=%d native_return=%d",
            sample,c.index,int(fitted),speed,retry.branch,sqrtf(retry.best)*1000.f,int(hit),
            probe.branch,probe.distance,hit?sqrtf(offset)*1000.f:-1.f,int(valid),result);
    }
    if(found.rows && found.rows!=local && !(found.capacity&1))
        ((void(__cdecl*)(void*))A(0x10228AD0))(found.rows);
    if(observe)return false;
    if(!trees)DLOG("id=%u fit=%d no trees",sample,int(fitted));
    static uint64_t report=0;
    if(dispatched || GetTickCount64()>=report){
        LOG("machete: RealTree speed=%.2f nearby=%u trees=%u impact=%d",speed,found.count,trees,int(dispatched));
        report=GetTickCount64()+250;
    }
    return dispatched;
}
