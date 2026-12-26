namespace tree_diag {
using namespace fc2vr::treeprobe;
static unsigned serial=0;
template<class T> static bool Read(uint64_t base,uint64_t offset,T& out,size_t n=sizeof(T)){
    if(base<65536 || base+offset+n>UINT32_MAX || !n || n>sizeof(T))return false;
    SIZE_T bytes=0;
    return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(uintptr_t(base+offset)),&out,n,&bytes) && bytes==n;
}
static unsigned Live(void* manager,unsigned index,Branch (&rows)[128],float* lengths=nullptr,uint32_t* layoutId=nullptr,uint32_t* modelAddr=nullptr,fc2vr::foliage::Stalk* info=nullptr){
    uint32_t table,entries,models,model,layout,state,branches,count;
    int16_t slot;
    uint8_t enabled;
    if(!Read(g_base,gameaddr::LocalRva(0x15630a4),table) || !Read(table,0,entries) ||
        !Read(entries,24ull*index,slot) || slot<0 ||
        !Read(uintptr_t(manager),0x58,models) || !Read(models,4u*slot,model) ||
        !Read(model,0x4dc,enabled) || !enabled || !Read(model,0x4a8,layout) ||
        !Read(layout,0x10,count) || count>65535 || !Read(model,0x4b0,state) ||
        !Read(state,0x10,branches))return 0;
    if(layoutId){
        *layoutId=0;
        // The simulation can promote the plant to a new model slot.
        // Identify its topology by the ordered stalk groups used by 1045ACC0.
        struct Node { uint8_t pad[0x34]; int16_t group; uint8_t tail[0x16]; };
        static_assert(sizeof(Node)==0x4c);
        Node nodes[128];
        uint32_t data;
        if(count && count<=128 && Read(layout,0x14,data) && Read(data,0,nodes,count*sizeof(Node))){
            unsigned tag=1;
            for(unsigned i=0;i<count;i++){
                tag=tag*65599u+uint16_t(nodes[i].group);
                if(info)info->group[i]=nodes[i].group;
            }
            *layoutId=tag;
        }
    }
    if(modelAddr)*modelAddr=model;
    unsigned n=std::min(count,128u);
    if(!Read(branches,0,rows,n*sizeof(Branch)))return 0;
    if(lengths){
        // RealTree uses the dynamic 32-byte records at model+4b4.
        struct Shape { float unused[2],radius,length,pad[4]; } shape[128];
        uint32_t data;
        if(!Read(model,0x4b4,data) || !Read(data,0,shape,n*sizeof(Shape)))return 0;
        for(unsigned i=0;i<n;i++){
            lengths[i]=shape[i].length;
            if(info)info->radius[i]=shape[i].radius;
        }
    }
    return n;
}

// 104679BD selects the threshold by impact kind. 10465620 checks
// the group's flag and dynamic sentinel before allocating a detached piece.
static void groupInfo(fc2vr::foliage::Stalk& s,uint32_t model,unsigned j,unsigned kind){
    uint32_t layout,groups,states,num,first,count;
    uint8_t blocked;
    if(j>=128 || kind!=2 || s.group[j]<0 || !Read(g_base,gameaddr::LocalRva(0xef0f04)+kind*4,s.limit) ||
       !Read(model,0x4a8,layout) || !Read(layout,0x1c,num) || num>65535 ||
       unsigned(s.group[j])>=num || !Read(layout,0x20,groups) || !Read(model,0x4b8,states))return;
    unsigned g=unsigned(s.group[j]);
    if(!Read(groups,40*g,first) || !Read(groups,40*g+4,count) || first>=128 || count>128-first ||
       !Read(groups,40*g+0x24,blocked) || !Read(states,44*g+4,s.state))return;
    s.start=int(first);s.end=int(first+count);s.blocked=int(blocked);
}
static fc2vr::foliage::Attempts attempts;
struct Check {
    fc2vr::foliage::PoseKey key;
    unsigned sample,index,branch,n;
    uint8_t before[128];
    ULONGLONG start,due;
};
static Check pending[8]{};
static void Poll(){
    auto now=GetTickCount64();
    for(auto& q:pending){
        if(!q.sample || now<q.due)continue;
        auto age=now-q.start;
        void* manager=nullptr;
        Branch after[128];
        unsigned n=age<1200 && Read(g_base,gameaddr::LocalRva(0x1561350),manager)?Live(manager,q.index,after):0;
        int changes=0;
        if(n==q.n)for(unsigned j=0;j<n;j++)changes+=(!q.before[j] && after[j].skip);
        DLOG("id=%u tree=%u age_ms=%u branch=%u skip=%d newly_disabled=%d",
            q.sample,q.index,unsigned(age),q.branch,n==q.n?int(after[q.branch].skip):-1,n==q.n?changes:-1);
        if(age>=400){
            attempts.observe(q.key,q.branch,now,n==q.n?changes:-1);
            q.sample=0;
        }
        else q.due=q.start+(age<80?80:400);
    }
}
static void Watch(unsigned sample,unsigned index,unsigned branch,unsigned n,const Branch* rows,fc2vr::foliage::PoseKey key){
    for(auto& q:pending)if(!q.sample){
        q={};q.key=key;q.sample=sample;q.index=index;q.branch=branch;q.n=n;q.start=GetTickCount64();
        for(unsigned j=0;j<n;j++)q.before[j]=rows[j].skip;
        break;
    }
    Poll();
}
}
