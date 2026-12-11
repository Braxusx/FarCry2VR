static bool DrawWeaponTestMenu(const xr::FrameViews& fv) {
    const auto menu=controls::WeaponTestMenuState();
    static bool wasOpen=false;static XrPosef pose;
    static int previousWeapon=-1,previousVehicle=-1,previousCondition=-1;
    static bool previousArmed=false,previousVehicles=false;
    if(!menu.open){wasOpen=false;return false;}
    const bool redraw=!wasOpen||previousWeapon!=menu.weapon||previousVehicle!=menu.vehicle||previousCondition!=menu.condition
        ||previousArmed!=menu.armed||previousVehicles!=menu.vehicles;
    if(!wasOpen)pose=xr::HeadFacingHudPose(fv,.85f,.03f);
    wasOpen=true;
    if(!redraw){xr::SetMenu(nullptr,pose,.72f);return true;}
    previousWeapon=menu.weapon;previousVehicle=menu.vehicle;previousCondition=menu.condition;
    previousArmed=menu.armed;previousVehicles=menu.vehicles;
    static HDC dc=nullptr;static uint32_t* bits=nullptr;static HFONT title=nullptr,text=nullptr;
    if(!dc) {
        dc=CreateCompatibleDC(nullptr);BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth=xr::MenuW;info.bmiHeader.biHeight=-xr::MenuH;info.bmiHeader.biPlanes=1;
        info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
        HBITMAP bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,(void**)&bits,nullptr,0);SelectObject(dc,bitmap);
        title=CreateFontA(27,0,0,0,FW_BOLD,0,0,0,ANSI_CHARSET,0,0,ANTIALIASED_QUALITY,0,"Arial");
        text=CreateFontA(21,0,0,0,FW_NORMAL,0,0,0,ANSI_CHARSET,0,0,ANTIALIASED_QUALITY,0,"Arial");
        SetBkMode(dc,TRANSPARENT);
    }
    if(!bits)return true;
    RECT all{0,0,xr::MenuW,xr::MenuH};HBRUSH bg=CreateSolidBrush(RGB(25,27,29));FillRect(dc,&all,bg);DeleteObject(bg);
    auto line=[&](const char* value,int y,bool heading=false) {
        SelectObject(dc,heading?title:text);SetTextColor(dc,heading?RGB(240,208,139):RGB(236,236,236));
        RECT rect{14,y,xr::MenuW-14,y+32};DrawTextA(dc,value,-1,&rect,DT_CENTER|DT_SINGLELINE);
    };
    line(menu.vehicles?"Vehicle testing":"Weapon testing",12,true);
    char row[100];snprintf(row,sizeof row,"<  %s  >",menu.vehicles?fc2vr::weapon_test::Vehicles[menu.vehicle].name:fc2vr::weapon_test::Weapons[menu.weapon].name);line(row,58,true);
    if(menu.vehicles) {
        line("Face a clear, level stretch of road",99);
        line("Right stick: left/right vehicle",142);
        line("A: spawn selected vehicle ahead",180);
        line("Right stick click: weapons",214);
    } else {
        snprintf(row,sizeof row,"Held weapon condition: %d%%",fc2vr::weapon_test::Conditions[menu.condition]);line(row,99);
        line("Right stick: left/right gun, up/down condition",142);
        line(fc2vr::weapon_test::Weapons[menu.weapon].pickup ? "A: place pickup on clear ground ahead" : "A: give selected weapon (then draw it)",180);
        line("X: apply condition   |   Right stick click: vehicles",214);
    }
    line("B: close",250);
    static const bool infiniteReserve=IniF("WeaponTestingUnlimitedReserve",0)!=0;
    if(!menu.armed)line("Release the stick and buttons to select",283);
    else if(!menu.vehicles && infiniteReserve)line("Testing: unlimited reserve ammo",283);
    GdiFlush();static uint32_t pixels[xr::MenuW*xr::MenuH];
    for(size_t i=0;i<sizeof pixels/sizeof pixels[0];++i){const auto p=bits[i];pixels[i]=0xf0000000u|((p&0xff)<<16)|(p&0xff00)|((p>>16)&0xff);}
    xr::SetMenu(pixels,pose,.72f);return true;
}
