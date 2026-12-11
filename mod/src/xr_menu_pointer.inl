// The rendered quads, the hit test and the native click share the same LOCAL ray.
static void AddMenuPointer(const FrameViews& frame,const XrCompositionLayerQuad& panel,
                           XrCompositionLayerQuad (&pointer)[2],const XrCompositionLayerBaseHeader** layers,
                           uint32_t& count) {
    const uint32_t page=notebook::PointerPage();
    static uint32_t lastPage=0;
    static uint64_t lastHand=0,lastSession=0,epoch=0;
    static bool armed=false,claimed=false;
    static float parkedU=0,parkedV=0;
    static XrTime filteredAt=0;
    static float filteredU=0,filteredV=0;
    auto reset=[&] { if(lastPage)notebook::SubmitPointer(0,0,0,++epoch,false); lastPage=0;filteredAt=0;armed=false;claimed=false; };
    if(!page || !panel.subImage.swapchain || !g_dotTex || !g_dot.sc || !frame.HasTrackedHead()) {reset();return;}
    HandState hands[2]; XrPosef head; bool valid=false; InputStamp stamp;
    if(!InputSnapshot(hands,head,valid,&stamp) || !valid || !hands[1].aimValid) {reset();return;}
    const auto& hand=hands[1];
    static ULONGLONG lastFrame=0;
    const auto now=GetTickCount64();
    const bool resumed=now-lastFrame>250;
    lastFrame=now;
    if(resumed || page!=lastPage || stamp.generation!=lastSession || stamp.handGeneration[1]!=lastHand) {
        reset();lastPage=page;lastSession=stamp.generation;lastHand=stamp.handGeneration[1];++epoch;
    }
    const bool trigger=hand.trigger>.60f;
    const bool press=armed && trigger;
    if(trigger)armed=false;else if(hand.trigger<.25f)armed=true;
    XrPosef target=panel.pose;
    if(panel.space==g_view) {
        const auto relative=QRotX(head.orientation,target.position);
        target.position={head.position.x+relative.x,head.position.y+relative.y,head.position.z+relative.z};
        target.orientation=fc2vr::controllers::Compose(head.orientation,target.orientation);
    }
    const auto inverse=fc2vr::controllers::Conjugate(target.orientation);
    const auto origin=hand.aim.position;
    const auto local=QRotX(inverse,{origin.x-target.position.x,origin.y-target.position.y,origin.z-target.position.z});
    const auto axis=QRotX(hand.aim.orientation,{0,0,-1});
    const auto dir=QRotX(inverse,axis);
    const float length=dir.z<-.001f ? -local.z/dir.z : -1.f;
    float u=.5f+(local.x+length*dir.x)/panel.size.width;
    float v=.5f-(local.y+length*dir.y)/panel.size.height;
    if(!(length>.01f && u>=0 && u<=1 && v>=0 && v<=1)) {
        notebook::SubmitPointer(0,0,0,epoch,false);filteredAt=0;claimed=false;return;
    }
    const auto usedStick=[](const HandState& h) {
        return fabsf(h.stick.x)>.4f || fabsf(h.stick.y)>.4f || h.btn1 || h.btn2 || h.menu;
    };
    if(usedStick(hands[0]) || usedStick(hands[1])) {
        claimed=false;filteredAt=0;parkedU=u;parkedV=v;notebook::SubmitPointer(0,0,0,epoch,false);return;
    }
    if(!claimed && !press && fabsf(u-parkedU)<.009f && fabsf(v-parkedV)<.009f)return;
    claimed=true;
    const float dt=float(frame.displayTime-filteredAt)*1e-9f;
    if(filteredAt && dt>0.f && dt<.15f) {
        // Filter in panel coordinates so hover, click and the visible spot agree.
        // Larger sweeps catch up quickly while small involuntary movements settle.
        const float error=hypotf(u-filteredU,(v-filteredV)*panel.size.height/panel.size.width);
        const float response=14.f+70.f*fminf(error/.065f,1.f);
        const float alpha=-expm1f(-response*dt);
        u=filteredU+(u-filteredU)*alpha;
        v=filteredV+(v-filteredV)*alpha;
    }
    filteredU=u;filteredV=v;filteredAt=frame.displayTime;
    if(!g_pointerDotReleased)g_pointerDotReleased=BlitStatic(g_dot,g_dotTex);
    if(!g_pointerDotReleased){reset();return;}
    XrCompositionLayerQuad dot{XR_TYPE_COMPOSITION_LAYER_QUAD};
    dot.layerFlags=XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    dot.space=g_local;dot.eyeVisibility=XR_EYE_VISIBILITY_BOTH;
    dot.subImage.swapchain=g_dot.sc;dot.subImage.imageRect.extent={g_dot.w,g_dot.h};
    dot.pose=target;
    const auto delta=QRotX(target.orientation,{(u-.5f)*panel.size.width,(.5f-v)*panel.size.height,0});
    dot.pose.position={target.position.x+delta.x,target.position.y+delta.y,target.position.z+delta.z};
    const auto end=dot.pose.position;
    const XrVector3f span{end.x-origin.x,end.y-origin.y,end.z-origin.z};
    const float distance=sqrtf(span.x*span.x+span.y*span.y+span.z*span.z);
    if(distance<.001f)return;
    const auto aim=QRotX(fc2vr::controllers::Conjugate(hand.aim.orientation),
                         {span.x/distance,span.y/distance,span.z/distance});
    const float norm=sqrtf(fmaxf(1e-8f,2.f*(1.f-aim.z)));
    const auto beamAim=fc2vr::controllers::Compose(hand.aim.orientation,
        {aim.y/norm,-aim.x/norm,0,(1.f-aim.z)/norm});
    const float diameter=panel.size.width*.009f;
    dot.size={diameter,diameter};
    // A narrow billboard along the controller axis, rolled to face the viewer.
    const auto eye=QRotX(fc2vr::controllers::Conjugate(beamAim),
        {head.position.x-origin.x,head.position.y-origin.y,head.position.z-origin.z});
    const float roll=atan2f(-eye.x,eye.y);
    const XrQuaternionf qRoll{0,0,sinf(roll*.5f),cosf(roll*.5f)};
    constexpr float halfRoot=.70710678f;
    auto beam=dot;
    beam.pose.orientation=fc2vr::controllers::Compose(beamAim,
        fc2vr::controllers::Compose(qRoll,{-halfRoot,0,0,halfRoot}));
    beam.pose.position={origin.x+span.x*.5f,origin.y+span.y*.5f,origin.z+span.z*.5f};
    beam.size={diameter*.19f,distance};
    beam.subImage.imageRect={{24,31},{16,2}};
    pointer[0]=beam;pointer[1]=dot;
    for(auto& quad:pointer)layers[count++]=reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
    notebook::SubmitPointer(page,u,v,epoch,press);
}
