// Render-thread calibration. The notebook only queues entry on resuming play.
using fc2vr::controllers::ControllerFit;
using fc2vr::controllers::FitPin;
struct HandFitState {
    uint64_t identity=0;
    int overrideModel=-1;
    FitPin pin{};
    xr::InputStamp stamp{};
    uint64_t modelPress=0;
    bool modelReady=false;
    const char* status="Ready";
    char key[64]{};
};
static HandFitState g_fitSide[2];
static fc2vr::tracking::BodyOwner g_fitBody;
static XrPosef g_fitCardPose;
static bool g_fitCardDirty=true,g_fitExitArmed=false,g_fitBackArmed=false;
static uint64_t g_fitFinishSince=0;
static int FitModel(int side) {
    const int model=g_fitSide[side].overrideModel;
    return model<0 ? xr::SuggestedControllerModel(side) : model;
}
static void FitIniPath(char (&path)[MAX_PATH]) {snprintf(path,sizeof path,"%sfc2vr.ini",g_dir);}
static void RefreshHandFit(int side) {
    auto& state=g_fitSide[side];
    const auto id=xr::ControllerFitIdentity(side);
    if (id==state.identity) return;
    state={}; state.identity=id; g_controllerFit[side]={}; g_fitCardDirty=true;
    if (!id) return;
    snprintf(state.key,sizeof state.key,"HandFit%c_%016llx",side?'R':'L',(unsigned long long)id);
    char path[MAX_PATH],value[256]{};
    FitIniPath(path);
    GetPrivateProfileStringA("VR",state.key,"",value,sizeof value,path);
    int model=-1,adjusted=0;
    ControllerFit fit;char marker[16]{},extra=0;
    const int fields=sscanf(value,"%d %d %f %f %f %f %f %f %f %15s %c",&model,&adjusted,&fit.offset.x,&fit.offset.y,
        &fit.offset.z,&fit.rotation.x,&fit.rotation.y,&fit.rotation.z,&fit.rotation.w,marker,&extra);
    if ((fields==9 || (fields==10 && !strcmp(marker,"explicit"))) && model>=-1 && model<8
        && (adjusted==0 || adjusted==1) && fit.Valid()) {
        // Earlier builds cycled references on an unmodified click, including a dual-stick recenter.
        // Use the runtime reference on recognized hardware, keeping both pose components intact.
        if(fields==9 && xr::SuggestedControllerModel(side)>=0)model=-1;
        fit.adjusted=adjusted!=0;
        state.overrideModel=model;g_controllerFit[side]=fit;
    }
    LOG("controller calibration: %s detected=%s reference=%s source=%s",side?"right":"left",
        xr::ControllerModelLabel(xr::SuggestedControllerModel(side)),xr::ControllerModelLabel(FitModel(side)),
        state.overrideModel<0?"automatic":"manual");
}
static bool SaveHandFit(int side,const ControllerFit& fit,int model) {
    auto& state=g_fitSide[side];
    if (!state.identity || !fit.Valid()) return false;
    char path[MAX_PATH],value[192];FitIniPath(path);
    snprintf(value,sizeof value,"%d %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g%s",model,int(fit.adjusted),
        fit.offset.x,fit.offset.y,fit.offset.z,fit.rotation.x,fit.rotation.y,fit.rotation.z,fit.rotation.w,model>=0?" explicit":"");
    DWORD error=0;
    if (!notebook_persistence::Save(path,{{state.key,value}},error)) {
        LOG("controller calibration: write failed for %s (%lu)",state.key,(unsigned long)error);
        return false;
    }
    g_controllerFit[side]=fit;state.overrideModel=model;
    LOG("controller calibration: saved %s = %s",state.key,value);
    return true;
}
static void BeginHandFit(fc2vr::tracking::BodyOwner owner,const xr::FrameViews& fv) {
    g_handFitActive=true;g_fitBody=owner;g_fitCardDirty=true;g_fitExitArmed=false;g_fitBackArmed=false;g_fitFinishSince=0;
    g_fitCardPose=xr::HeadFacingHudPose(fv,.95f,.23f);
    for (auto& side:g_fitSide) {side.pin={};side.stamp={};side.modelPress=0;side.modelReady=false;side.status="Release buttons";}
    xr::CaptureHandFitInput(true);
}
static void EndHandFit(const char* reason) {
    LOG("controller calibration: closed (%s)",reason);
    g_handFitActive=false;g_fitBody={};
    arms::SetFitHolster(false);
    for (auto& side:g_fitSide) side.pin={};
    xr::CaptureHandFitInput(false);
    FitWorld ready=FitWorld::Ready;
    g_fitWorld.compare_exchange_strong(ready,FitWorld::LeaveRequested);
    ShowToast("Controller calibration closed");
}
static void UpdateHandFit(int side,const xr::InputStamp& stamp,xr::HandState& h,
                          const XrPosef& rawGrip,const XrPosef& rawAim,bool headTracked) {
    auto& state=g_fitSide[side];
    const bool tracked=state.identity && headTracked && h.fitInputsActive && h.poseAuthority
        && h.gripEvidence.Tracked() && h.aimEvidence.Tracked() && xr::InputCurrent(stamp,side);
    const bool continuity=fc2vr::authority::SameContext(state.stamp,stamp,side)
        && state.stamp.publicationGaps==stamp.publicationGaps && stamp.receivedMs-state.stamp.receivedMs<=100;
    if (!continuity) state.pin={};
    state.stamp=stamp;
    const auto event=state.pin.Update(tracked,h.squeeze,h.trigger,h.grip,h.aim);
    const auto status=[&](const char* msg) {
        if (strcmp(msg,state.status)) {state.status=msg;g_fitCardDirty=true;}
    };
    if (!tracked) status("Waiting for tracking / inputs");
    else if (!continuity || !strcmp(state.status,"Waiting for tracking / inputs") || !strcmp(state.status,"Release buttons"))
        status(state.pin.armed?"Ready":"Release buttons");
    if (event==FitPin::Event::Started) {xr::Haptic(side,.3f,.04f);status("Pinned - move controller");}
    if (event==FitPin::Event::Released) {
        const auto fit=ControllerFit::Capture(rawGrip,rawAim,state.pin.grip,state.pin.aim);
        if (!fit.Valid()) status("Too far - try again");
        else if (SaveHandFit(side,fit,state.overrideModel)) {
            h.grip=rawGrip;h.aim=rawAim;fit.Apply(h.grip,h.aim);
            status("Saved");xr::Haptic(side,.6f,.075f);
        } else status("Save failed - retry");
    }
    if (state.pin.held) {h.grip=state.pin.grip;h.aim=state.pin.aim;}
    const bool selecting=tracked && continuity && !state.pin.held && h.trigger<.25f
        && !xr::Hand(1-side).stickClick;
    if (!selecting) {state.modelPress=0;state.modelReady=false;}
    else if(!h.stickClick && !state.modelPress) state.modelReady=true;
    else if (state.modelReady && h.squeeze>.65f && h.stickClick && !state.modelPress) {
        state.modelPress=stamp.receivedMs;state.modelReady=false;
    }
    else if(h.squeeze<.35f && state.modelPress) state.modelPress=0;
    else if (!h.stickClick && state.modelPress) {
        const bool reset=stamp.receivedMs-state.modelPress>=1000;
        state.modelPress=0;
        const int next=reset?-1:(FitModel(side)+1)%8;
        const auto fit=reset?ControllerFit{}:g_controllerFit[side];
        if (SaveHandFit(side,fit,next)) {
            status(reset?"Automatic fit restored":"Reference changed");g_fitCardDirty=true;
            xr::Haptic(side,.25f,.035f);
        } else status("Save failed - retry");
    }
    if (h.gripEvidence.Tracked() && headTracked) xr::SetControllerOutline(side,FitModel(side));
    // Game-thread snapshots are separately masked in PublishInput. These copies
    // feed render-side grip actions and must be neutral while fitting as well.
    h.trigger=h.squeeze=0;h.stick={};h.btn1=h.btn2=h.menu=h.stickClick=false;
}
static void DrawHandFitCard() {
    const auto& l=xr::Hand(0);const auto& r=xr::Hand(1);
    if (l.fitInputsActive && r.fitInputsActive && l.squeeze<.25f && r.squeeze<.25f &&
        l.trigger<.25f && r.trigger<.25f) g_fitExitArmed=true;
    if (g_fitSide[0].pin.held || g_fitSide[1].pin.held) g_fitExitArmed=false;
    const bool finish=g_fitExitArmed && l.poseAuthority && r.poseAuthority && l.fitInputsActive && r.fitInputsActive
        && l.squeeze>.65f && r.squeeze>.65f && l.trigger<.25f && r.trigger<.25f;
    const auto now=GetTickCount64();
    if (finish && !g_fitFinishSince) g_fitFinishSince=now;
    if (!finish) g_fitFinishSince=0;
    if (g_fitFinishSince && now-g_fitFinishSince>=1000) {
        EndHandFit("both grips");return;
    }
    if (!g_fitCardDirty) {xr::SetMenu(nullptr,g_fitCardPose,.59f);return;}
    static HDC dc=nullptr;static uint32_t* bits=nullptr;static HFONT title=nullptr,font=nullptr;
    if (!dc) {
        dc=CreateCompatibleDC(nullptr);BITMAPINFO bi{};bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth=xr::MenuW;bi.bmiHeader.biHeight=-xr::MenuH;
        bi.bmiHeader.biPlanes=1;bi.bmiHeader.biBitCount=32;bi.bmiHeader.biCompression=BI_RGB;
        SelectObject(dc,CreateDIBSection(dc,&bi,DIB_RGB_COLORS,(void**)&bits,nullptr,0));
        title=CreateFontA(-27,0,0,0,FW_BOLD,0,0,0,ANSI_CHARSET,0,0,ANTIALIASED_QUALITY,0,"Segoe UI");
        font=CreateFontA(-20,0,0,0,FW_NORMAL,0,0,0,ANSI_CHARSET,0,0,ANTIALIASED_QUALITY,0,"Segoe UI");
        SetBkMode(dc,TRANSPARENT);
    }
    if (!bits) return;
    RECT all{0,0,xr::MenuW,xr::MenuH};const auto bg=CreateSolidBrush(RGB(16,28,34));FillRect(dc,&all,bg);DeleteObject(bg);
    auto row=[&](int y,const char* value,COLORREF color,bool big=false) {
        SelectObject(dc,big?title:font);SetTextColor(dc,color);
        RECT box{18,y,xr::MenuW-12,y+36};DrawTextA(dc,value,-1,&box,DT_SINGLELINE|DT_NOPREFIX);
    };
    const auto white=RGB(235,241,244);
    row(14,"Controller calibration",white,true);
    row(58,"Hold grip + trigger to pin that hand.",white);
    row(87,"Move the outline into your palm. Release to save.",white);
    for (int side=0;side<2;++side) {
        char label[96];snprintf(label,sizeof label,"%s   %s   /   %s",side?"R":"L",
            xr::ControllerModelLabel(FitModel(side)),g_fitSide[side].status);
        row(142+side*31,label,side?RGB(255,198,107):RGB(102,232,245));
    }
    row(218,"Hold grip and click that stick to change model.",white);
    row(246,"Grip + hold stick click 1 second to reset that hand.",white);
    row(274,"Hold both grips alone for 1 second to finish.",white);
    GdiFlush();static uint32_t pixels[xr::MenuW*xr::MenuH];
    for (size_t i=0;i<sizeof pixels/sizeof pixels[0];++i) {
        const auto p=bits[i];pixels[i]=0xed000000u|((p&255)<<16)|(p&0xff00)|((p>>16)&255);
    }
    xr::SetMenu(pixels,g_fitCardPose,.59f);g_fitCardDirty=false;
}
