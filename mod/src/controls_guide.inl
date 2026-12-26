// Rasterize once per page change. Never overwrite the game's shared UI surface.
static bool PaintGuide(int page, unsigned width, unsigned height, bool rgba, std::vector<unsigned>& pixels) {
    constexpr int W=1440,H=810;
    BITMAPINFO bi{};
    bi.bmiHeader={sizeof(BITMAPINFOHEADER),W,-H,1,32,BI_RGB};
    HDC dc=CreateCompatibleDC(nullptr);
    if(!dc)return false;
    void* bits=nullptr;
    auto bmp=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&bits,nullptr,0);
    if(!bmp){DeleteDC(dc);return false;}
    auto old=SelectObject(dc,bmp);
    auto fill=[&](int x,int y,int w,int h,COLORREF color,bool oval=false) {
        auto brush=CreateSolidBrush(color);
        RECT r{x,y,x+w,y+h};
        if(oval) {
            auto prev=SelectObject(dc,brush);
            Ellipse(dc,x,y,x+w,y+h);
            SelectObject(dc,prev);
        } else FillRect(dc,&r,brush);
        DeleteObject(brush);
    };
    SelectObject(dc,GetStockObject(NULL_PEN));
    SetBkMode(dc,TRANSPARENT);
    constexpr auto sand=RGB(246,234,208),gold=RGB(246,185,78),ink=RGB(31,22,17),line=RGB(95,72,47);
    fill(0,0,W,H,ink);
    auto text=[&](const char* str,int x,int y,int w,int h,int size,COLORREF color,bool center=false) {
        RECT rect{x,y,x+w,y+h};
        const UINT flags=DT_NOPREFIX|(center ? DT_CENTER|DT_VCENTER|DT_SINGLELINE : DT_WORDBREAK);
        for(;;--size) {
            auto font=CreateFontA(-size,0,0,0,FW_SEMIBOLD,0,0,0,DEFAULT_CHARSET,0,0,ANTIALIASED_QUALITY,0,"Segoe UI");
            auto prev=SelectObject(dc,font);
            RECT measure=rect;
            DrawTextA(dc,str,-1,&measure,flags|DT_CALCRECT);
            const bool fits=(measure.bottom-measure.top<=h && measure.right-measure.left<=w) || size<=22;
            if(fits){SetTextColor(dc,color);DrawTextA(dc,str,-1,&rect,flags);}
            SelectObject(dc,prev);DeleteObject(font);
            if(fits)break;
        }
    };
    using namespace fc2vr::guide;
    text(page?topics[page-1].title:"Quest controllers",58,32,950,73,55,sand);
    char countLabel[64];
    std::snprintf(countLabel,sizeof countLabel,"CONTROLS GUIDE    %02d / %02d",page+1,count);
    text(countLabel,976,48,418,46,29,gold,true);
    fill(58,119,1324,3,line);
    if(page) {
        for(int i=0;i<4;i++) {
            int y=148+i*144;
            fill(64,y+17,14,14,gold,true);
            text(topics[page-1].tips[i],105,y,1268,134,35,sand);
            if(i<3)fill(105,y+135,1270,1,line);
        }
    } else {
        text("On foot   /   Right-handed defaults",320,135,800,50,30,gold,true);
        for(int side=0;side<2;++side) {
            int x=side?869:571,d=side?1:-1,y=341;
            fill(x-52,198,104,70,gold,true);
            fill(x-56,y,112,305,sand,true);
            fill(x-129,y-119,258,238,sand,true);
            fill(x-116,y-106,232,212,RGB(54,46,39),true);
            fill(x-d*52,474,30,86,gold,true);
            fill(x+d*48-42,y-53,84,84,ink,true);
            fill(x+d*48-31,y-42,62,62,line,true);
            for(int j=0;j<2;++j) {
                int bx=x-d*(39+17*j),by=y+30-77*j;
                fill(bx-30,by-30,60,60,ink,true);
                text(side?(j?"B":"A"):(j?"Y":"X"),bx-30,by-30,60,60,36,sand,true);
            }
            text(side?"O":"=",x-21,y+53,42,40,26,sand,true);
            const char* left[]={"Trigger","Throw / IED switch","Stick","Move / click to sprint","Y   /   X","Map or phone / heal","Grip","Support or grab","Menu","Pause"};
            const char* right[]={"Trigger","Fire or use weapon","Stick","Turn / jump / crouch","B   /   A","Reload / interact","Grip","Draw from holster","Meta","System menu"};
            const auto labels=side?right:left;
            for(int j=0;j<5;j++){
                int tx=side?1035:37,ty=202+j*99;
                text(labels[2*j],tx,ty,368,42,34,gold,true);
                text(labels[2*j+1],tx,ty+42,368,44,31,sand,true);
            }
        }
    }
    fill(58,720,1324,3,line);
    text("Left stick   <   Previous  /  Next   >                 A   Next                 B   Back",40,733,1360,55,32,gold,true);
    GdiFlush();
    pixels.resize(width*height);
    for(unsigned y=0;y<height;++y) {
        auto row=static_cast<unsigned*>(bits)+(y*H/height)*W;
        for(unsigned x=0;x<width;++x) {
            unsigned p=row[x*W/width];
            pixels[y*width+x]=0xff000000u|(rgba ? ((p&255)<<16)|(p&0xff00)|((p>>16)&255) : p);
        }
    }
    SelectObject(dc,old);DeleteObject(bmp);DeleteDC(dc);
    return true;
}

static ID3D11Texture2D* GuideTexture(ID3D11Texture2D* source,int page) {
    static int last=-1;
    static D3D11_TEXTURE2D_DESC saved{};
    D3D11_TEXTURE2D_DESC d{};
    source->GetDesc(&d);
    if(g_guideTex && page==last && saved.Width==d.Width && saved.Height==d.Height && saved.Format==d.Format)return g_guideTex;
    const bool rgba=d.Format==DXGI_FORMAT_R8G8B8A8_UNORM || d.Format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    if(!rgba && d.Format!=DXGI_FORMAT_B8G8R8A8_UNORM && d.Format!=DXGI_FORMAT_B8G8R8A8_UNORM_SRGB)return nullptr;
    SafeRelease(g_guideTex);
    std::vector<unsigned> pixels;
    if(!PaintGuide(page,d.Width,d.Height,rgba,pixels))return nullptr;
    d.MiscFlags=0;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=0;
    D3D11_SUBRESOURCE_DATA initial{pixels.data(),d.Width*4,0};
    if(FAILED(g_dev11->CreateTexture2D(&d,&initial,&g_guideTex)))return nullptr;
    saved=d;last=page;
    return g_guideTex;
}
