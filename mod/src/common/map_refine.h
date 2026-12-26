#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace fc2vr::paper {
// Map type 0 selects the district, 1 a sector. Leave special maps native.
constexpr bool Matches(int mode,int id) {
    return id>=0 && id<20 && (mode==-1 || mode==(id%10!=0 ? 1 : 0));
}

struct Pixel { uint8_t c[4]; };

inline Pixel expand565(unsigned p) {
    unsigned r=p>>11, g=(p>>5)&63, b=p&31;
    return {{uint8_t((r<<3)|(r>>2)),uint8_t((g<<2)|(g>>4)),uint8_t((b<<3)|(b>>2)),255}};
}

// Decode just the requested scanline of a block-aligned DXT1 crop.
inline void decode(const uint8_t* blocks,int row,Pixel* out,int width) {
    for(int x=0;x<width;x+=4,blocks+=8) {
        unsigned a=blocks[0]+256u*blocks[1], b=blocks[2]+256u*blocks[3];
        Pixel p[4]={expand565(a),expand565(b),{},{}};
        for(int k=0;k<4;++k) {
            int l=p[0].c[k],r=p[1].c[k];
            p[2].c[k]=a>b?(2*l+r+1)/3:(l+r)/2;
            p[3].c[k]=a>b?(l+2*r+1)/3:0;
        }
        unsigned bits=blocks[4+row];
        for(int i=0;i<4;++i,bits>>=2) out[x+i]=p[bits&3];
    }
}

// Quarter-pixel cubic with slightly increased edge contrast. Limit ringing
// around thin dark lettering, keeping uniform paper and solid ink unchanged.
inline Pixel quarter(Pixel a,Pixel b,Pixel c,Pixel d) {
    Pixel p{};
    for(int k=0;k<4;++k) {
        int x=b.c[k], y=c.c[k];
        int v=(29*x+7*y-3*a.c[k]-d.c[k]+16)>>5;
        p.c[k]=uint8_t(std::clamp(v,std::max(0,std::min(x,y)-6),std::min(255,std::max(x,y)+6)));
    }
    return p;
}

struct Refine {
    std::vector<Pixel> pixels,lines;
    int next=0, decoded=-1;
    bool Step(const uint8_t* src,int pitch,int n,int rows) {
        if(lines.empty()) {
            lines.resize(11*n);
            pixels.reserve(4*n*n);
        }
        auto line=[&](int y){return lines.data()+n+2*n*(std::clamp(y,0,n-1)%5);};
        int end=std::min(n,next+rows);
        pixels.resize(4*n*end);
        for(;next<end;++next) {
            while(decoded<std::min(next+2,n-1)) {
                ++decoded;
                Pixel* s=lines.data();
                decode(src+(decoded/4)*pitch,decoded%4,s,n);
                Pixel* h=line(decoded);
                for(int x=0;x<n;++x) {
                    Pixel a=s[std::max(0,x-1)],b=s[x],c=s[std::min(n-1,x+1)];
                    h[2*x]=quarter(c,b,a,s[std::max(0,x-2)]);
                    h[2*x+1]=quarter(a,b,c,s[std::min(n-1,x+2)]);
                }
            }
            for(int side=0;side<2;++side) {
                int dir=side?1:-1;
                auto a=line(next-dir),b=line(next),c=line(next+dir),d=line(next+2*dir);
                auto dst=pixels.data()+(2*next+side)*2*n;
                for(int x=0;x<2*n;++x) dst[x]=quarter(a[x],b[x],c[x],d[x]);
            }
        }
        return next==n;
    }
};
}
