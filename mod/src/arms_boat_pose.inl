// Player rig from the GOG seat-entry recording. Match by bone hash and
// parent rather than fixed indices. All transforms use row vectors.
struct BoatArmPose {
    const Bone* rig=nullptr;
    int count=0,upper=-1,fore=-1,hand=-1;
    int helpers[6]{};
    M4 foreToHand{},local[6]{};
    bool ready=false;
    bool Update(const Bone* bones,int n,int u,int f,int h,M4* world,bool seated) {
        constexpr uint32_t keys[]={0x42867873u,0x9d57f549u,0xb8c10abfu,0xc9df36d4u,0x1fb7f041u,0x57f85f4eu};
        if(!bones || !world || n<9 || n>512 || u<0 || f<0 || h<0 || u>=n || f>=n || h>=n
           || bones[f].parent!=u || bones[h].parent!=f){ready=false;return false;}
        if(rig!=bones || count!=n || upper!=u || fore!=f || hand!=h) {
            ready=false;rig=bones;count=n;upper=u;fore=f;hand=h;
            for(int k=0;k<6;++k){
                helpers[k]=-1;
                for(int i=0;i<n;++i) if(bones[i].hash==keys[k]){helpers[k]=i;break;}
            }
        }
        for(int k=0;k<6;++k){
            const int j=helpers[k];
            if(j<0 || j==u || j==f || j==h || bones[j].hash!=keys[k] || bones[j].parent!=(k<4?f:u)){
                ready=false;rig=nullptr;return false;
            }
        }
        if(!seated){
            M4 ih,ifore,iu;
            if(!Inv(world[h],ih) || !Inv(world[f],ifore) || !Inv(world[u],iu))return false;
            foreToHand=Mul(world[f],ih);
            for(int k=0;k<6;++k)local[k]=Mul(world[helpers[k]],k<4?ifore:iu);
            ready=true;
            return false;
        }
        if(!ready)return false;
        world[f]=Mul(foreToHand,world[h]);
        for(int k=0;k<6;++k)world[helpers[k]]=Mul(local[k],world[k<4?f:u]);
        return true;
    }
};
