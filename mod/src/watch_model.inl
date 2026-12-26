struct WatchModel {
    struct Vertex {float x,y,z,part,u,v,nx,ny,nz;};
    ComPtr<ID3D10Buffer> vertices;
    ComPtr<ID3D10InputLayout> layout;
    ComPtr<ID3D10VertexShader> vs;
    ComPtr<ID3D10PixelShader> ps;
    ComPtr<ID3D10ShaderResourceView> dial,strap;
    ComPtr<ID3D10DepthStencilState> test;
    ComPtr<ID3D10DepthStencilView> depth;
    UINT width{},height{};
    bool attempted{},ready{};

    static bool Texture(ID3D10Device* dev,const std::vector<uint8_t>& data,UINT size,
                        ID3D10ShaderResourceView** view) {
        if(data.size()<160+size*size || memcmp(data.data()+32,"DDS ",4) ||
           memcmp(data.data()+116,"DXT5",4))return false;
        D3D10_TEXTURE2D_DESC d{};
        d.Width=d.Height=size;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_BC3_UNORM;d.Usage=D3D10_USAGE_IMMUTABLE;d.BindFlags=D3D10_BIND_SHADER_RESOURCE;
        D3D10_SUBRESOURCE_DATA src{data.data()+160,size*4,0};
        ComPtr<ID3D10Texture2D> tex;
        return SUCCEEDED(dev->CreateTexture2D(&d,&src,&tex)) &&
            SUCCEEDED(dev->CreateShaderResourceView(tex.Get(),nullptr,view));
    }
    // SDK wristwatch.xbg v42, LOD 0, 32-byte BCA vertices. Geometry stays
    // local to its six nodes. Skip the opaque glass shell in this pass.
    static bool Decode(const std::vector<uint8_t>& mesh,std::vector<Vertex>& out) {
        if(mesh.size()!=117878 || memcmp(mesh.data(),"HSEM*",5) ||
           memcmp(mesh.data()+595,"ArrowHours",10))return false;
        auto word=[&](size_t off){uint16_t value;memcpy(&value,&mesh[off],2);return value;};
        constexpr int ends[]={49,363,1783,1898,2014,2078,2162,2186,2977,3085};
        constexpr int counts[]={216,720,3702,309,312,90,198,48,2190,240};
        unsigned index=101664;
        out.reserve(7809);
        for(int k=0;k<10;k++)for(int i=0;i<counts[k];i++,index+=2) {
            int id=word(index);
            if(id<(k?ends[k-1]:0) || id>=ends[k])return false;
            if(!k)continue;
            unsigned at=2928+32*id;
            auto pos=[&](int n){return int16_t(word(at+n))/32767.f;};
            auto norm=[&](int n){return mesh[at+n]*(2.f/255.f)-1.f;};
            out.push_back({pos(0),pos(2),pos(4),float(k),1+4*pos(8),1+4*pos(10),norm(18),norm(17),norm(16)});
        }
        return out.size()==7809;
    }
    bool Load(ID3D10Device* dev) {
        wchar_t path[MAX_PATH]{};
        const DWORD count=GetModuleFileNameW(nullptr,path,MAX_PATH);
        if(!count || count>=MAX_PATH)return false;
        std::wstring bin(path);
        const auto slash=bin.find_last_of(L"\\/");
        if(slash==std::wstring::npos)return false;
        bin.resize(slash);
        std::vector<uint8_t> mesh,face,band;
        std::vector<Vertex> v;
        if(!radio::LoadWatchAssets(bin,mesh,face,band) || !Decode(mesh,v) ||
           !Texture(dev,face,1024,&dial) || !Texture(dev,band,256,&strap))return false;
        D3D10_BUFFER_DESC b{};
        b.ByteWidth=UINT(sizeof(Vertex)*v.size());b.Usage=D3D10_USAGE_IMMUTABLE;b.BindFlags=D3D10_BIND_VERTEX_BUFFER;
        D3D10_SUBRESOURCE_DATA src{v.data(),0,0};
        D3D10_DEPTH_STENCIL_DESC d{};
        d.DepthEnable=TRUE;d.DepthWriteMask=D3D10_DEPTH_WRITE_MASK_ALL;d.DepthFunc=D3D10_COMPARISON_LESS_EQUAL;
        return SUCCEEDED(dev->CreateBuffer(&b,&src,&vertices)) && SUCCEEDED(dev->CreateDepthStencilState(&d,&test));
    }
    bool Prepare(ID3D10Device* dev,const D3D10_TEXTURE2D_DESC& color) {
        if(!attempted) {
            attempted=true;
            ready=layout && vs && ps && Load(dev);
            LOG("wristwatch: SDK wristwatch.xbg and retail dial/strap %s",ready?"ready":"unavailable");
        }
        if(!ready)return false;
        if(depth && width==color.Width && height==color.Height)return true;
        D3D10_TEXTURE2D_DESC d{};
        d.Width=color.Width;d.Height=color.Height;d.SampleDesc=color.SampleDesc;
        d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_D16_UNORM;d.BindFlags=D3D10_BIND_DEPTH_STENCIL;
        ComPtr<ID3D10Texture2D> tex;
        if(FAILED(dev->CreateTexture2D(&d,nullptr,&tex)) ||
           FAILED(dev->CreateDepthStencilView(tex.Get(),nullptr,depth.ReleaseAndGetAddressOf())))return false;
        width=d.Width;height=d.Height;
        return true;
    }
};
