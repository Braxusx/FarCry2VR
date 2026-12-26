// The native mouse adapter sends a packed point and button to Magma's page stack.
// Dispatch from the page tick, where retail widgets own hover, scrolling and actions.
struct MenuMouseEvent {
    uint32_t button;
    int16_t x,y;
    uint8_t cursor;
    uint8_t padding[3];
    uint32_t modifiers;
};
static_assert(sizeof(MenuMouseEvent)==16);
constexpr uint32_t kMouseMove=0x00aa6d80, kMouseDown=0x00aa5e90, kMouseUp=0x00aa6040;
static bool g_pointerReady=false,g_pauseListReady=false;
struct PointerSample { uint32_t page; float u,v; ULONGLONG time; uint64_t generation; };
static SRWLOCK g_pointerLock=SRWLOCK_INIT;
static PointerSample g_hover{},g_click{};

uint32_t CurrentPointerPage(uint32_t* engineOut=nullptr,uint32_t* parentOut=nullptr) {
    if(GuidePage()>=0)return 0;
    const uint32_t owner=VisibleMenuOwner();
    uint32_t page=0,widget=0,engine=0,state=0;
    const auto slot=g_magmaEngineSlot.load(std::memory_order_relaxed);
    if(!owner || !Read(owner+0x40,&page,4) || !page || !Read(page+0x6c,&state,4) || state
        || !Read(page+0x14,&widget,4) || !widget
        || !Read(slot,&engine,4) || !engine) return 0;
    if(parentOut)*parentOut=page;
    if(engineOut)*engineOut=engine;
    if(capture::TopMagmaPage(slot,Read)!=widget)
        return capture::TopMessagePage(g_messageManagerSlot.load(std::memory_order_relaxed),0,slot,Read);
    return page;
}

// The pause notebook's decorative lower page can intercept the last list cell.
// Retry only that overlap, using the native list's hit test and button handler.
static bool PauseListClick(uint32_t page,const MenuMouseEvent& event) {
    if(!g_pauseListReady)return false;
    uint32_t widget=0,list=0,interceptor=0,focus=0,sub=0,id=0;
    if(!Read(page+0x14,&widget,4) || !widget || !Read(widget+8,&id,4) || id!=0xc1849b53
        || !Read(widget+0x80,&interceptor,4) || !interceptor || !Read(interceptor+8,&id,4) || id!=0xe58f0f6c
        || !Read(page+0xc,&list,4) || !list || !Read(list+4,&focus,4) || !focus
        || !Read(focus+4,&sub,4) || !sub || !Read(focus+8,&id,4) || id!=0x0d9428ec)return false;
    uint32_t panel=0,parent=0,state=0,contents=0;
    if(!Read(sub+0x5c,&panel,4) || !panel || !Read(panel+4,&parent,4) || parent!=widget
        || !Read(panel+8,&id,4) || id!=0x3d23c3c5 || !Read(panel+0x14,&state,4) || !state
        || !Read(state+0x3c,&contents,4) || contents!=sub)return false;
    MenuMouseEvent local=event;
    Native<void(__thiscall*)(void*,MenuMouseEvent*)>(0x00a906c0)(reinterpret_cast<void*>(widget),&local);
    Native<void(__thiscall*)(void*,MenuMouseEvent*)>(0x00ac0a80)(reinterpret_cast<void*>(panel),&local);
    const int row=Native<int(__thiscall*)(void*,const int16_t*)>(0x00a8b450)(reinterpret_cast<void*>(list),&local.x);
    uint32_t handlers=0,count=0,handler=0;
    uint32_t rows[2]{},item=0;uint8_t disabled=1;
    if(row<0 || !Read(page+0x16c,&count,4) || count>64 || unsigned(row)>=count
        || !Read(page+0x168,&handlers,4) || !handlers || !Read(handlers+4*row,&handler,4) || !handler
        || !Read(list+0x94,rows,sizeof rows) || !rows[0] || rows[1]<rows[0] || (rows[1]-rows[0])/4!=count
        || !Read(rows[0]+4*row,&item,4) || !item || !Read(item+0x44,&disabled,1) || disabled
        || CurrentPointerPage()!=page)return false;
    LOG("menu pointer: pause list row %d",row);
    Native<void(__thiscall*)(void*,int)>(0x00ca2870)(reinterpret_cast<void*>(page),row);
    return true;
}

static void DispatchPointer(void* updatingPage) {
    if(!g_pointerReady)return;
    PointerSample hover,click;
    AcquireSRWLockShared(&g_pointerLock);
    hover=g_hover;
    ReleaseSRWLockShared(&g_pointerLock);
    if(!hover.page || GetTickCount64()-hover.time>150)return;
    uint32_t engine=0,parent=0;
    const auto page=CurrentPointerPage(&engine,&parent);
    if(page!=hover.page || (uintptr_t(updatingPage)!=page && uintptr_t(updatingPage)!=parent))return;
    AcquireSRWLockExclusive(&g_pointerLock);
    click=g_click;
    if(click.page==page)g_click={};
    ReleaseSRWLockExclusive(&g_pointerLock);
    using Dispatch=bool(__thiscall*)(void*,const MenuMouseEvent*);
    auto* stack=reinterpret_cast<void*>(engine+4);
    const bool press=click.page==page && click.generation==hover.generation && GetTickCount64()-click.time<=150;
    const auto& at=press?click:hover;
    static PointerSample last{};
    if(!press && last.page==page && last.generation==at.generation && last.u==at.u && last.v==at.v) return;
    bool wide=false;
    if(!notebook_package::DisplayIsWide(wide)) return;
    // Magma hit tests use the authored notebook canvas, including its margins.
    const auto x=int16_t(at.u*(wide?1279:1023)+.5f);
    const auto y=int16_t(at.v*(wide?799:767)+.5f);
    last=at;
    MenuMouseEvent event{0,x,y,0,{},0};
    const bool moved=Native<Dispatch>(kMouseMove)(stack,&event);
    if(press && CurrentPointerPage()==page) {
        event.button=1; // Magma primary mouse button mask
        const bool down=Native<Dispatch>(kMouseDown)(stack,&event);
        const bool up=CurrentPointerPage()==page && Native<Dispatch>(kMouseUp)(stack,&event);
        if(!down && !up && CurrentPointerPage()==page)PauseListClick(page,event);
        LOG("menu pointer: click at %d,%d move=%d down=%d up=%d",int(x),int(y),moved,down,up);
    }
}
