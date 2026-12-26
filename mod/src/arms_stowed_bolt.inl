// Native bolts are separate child entities. Only restore the exact child
// hidden here while its original crossbow is still on this player's rig.
struct BoltLease {uint8_t *weapon,*parent,*gfx,*entity,*handle;uint64_t id;};
static BoltLease bolt{};
static void StowBolt(uint8_t* weapon,uint8_t* parent,bool hide) {
    if(hide && (weapon!=g_curWeapon || !CrossbowPresentationEnabled()
       || GadgetEntity(g_wGfx)!=parent))return;
    if(!hide && (bolt.weapon!=weapon || bolt.parent!=parent))return;
    GadgetDepthEntry entries[64];
    if(hide){Lock();memcpy(entries,g_gadgetDepth,sizeof entries);Unlock();}
    else entries[0]={bolt.gfx,bolt.entity};
    for(int i=0;i<(hide?64:1);++i){
        const auto child=entries[i];
        if(!child.entity || GadgetEntity(child.graphics)!=child.entity
           || !AttachedBolt(child.graphics,parent,fc2vr::crossbow_attachment::Socket))continue;
        auto handle=*(uint8_t**)(child.graphics+8);
        if(!handle || IsBadReadPtr(handle,16))continue;
        uint64_t id=0;memcpy(&id,handle,8);
        bool visible=(*(uint32_t*)(child.entity+0x70)&0x100)!=0;
        if(hide && !visible)continue;
        if(hide){
            bolt={weapon,parent,child.graphics,child.entity,handle,id};
            setVisible(child.entity,nullptr,0);
            DLOG("bolt: hid native child %p of %p",child.entity,weapon);
        }else if(!visible && handle==bolt.handle && id==bolt.id){
            auto controller=*(uint8_t**)(weapon+0x24);
            if(controller && !IsBadReadPtr(controller+0x20,4) && *(int*)(controller+0x20)==1){
                setVisible(child.entity,nullptr,1);
                DLOG("bolt: restored loaded child %p of %p",child.entity,weapon);
            }
        }
        break;
    }
    if(!hide)bolt={};
}
