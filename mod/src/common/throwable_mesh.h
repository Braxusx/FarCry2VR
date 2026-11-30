#pragma once
#include <cmath>
#include <vector>
namespace fc2vr::throwing {
struct Vertex {float x,y,z,r,g,b;};
// A presentation mesh only. Inventory, projectile, fuse and collisions stay in
// the native gadget strategy. Dimensions are metres in the grip frame.
inline std::vector<Vertex> Mesh(int kind,bool pouch) {
    std::vector<Vertex> out;out.reserve(1800);
    auto tri=[&](Vertex a,Vertex b,Vertex c){out.push_back(a);out.push_back(b);out.push_back(c);};
    auto box=[&](float x,float y,float z,float sx,float sy,float sz,float r,float g,float b) {
        Vertex v[8];for(int i=0;i<8;++i)v[i]={x+(i&1?sx:-sx),y+(i&2?sy:-sy),z+(i&4?sz:-sz),r,g,b};
        const int face[6][4]={{0,2,3,1},{4,5,7,6},{0,4,6,2},{1,3,7,5},{0,1,5,4},{2,6,7,3}};
        for(auto& f:face){tri(v[f[0]],v[f[1]],v[f[2]]);tri(v[f[0]],v[f[2]],v[f[3]]);}
    };
    if(pouch)box(0,-.035f,.022f,.054f,.060f,.020f,.19f,.20f,.12f);
    const int rings=kind==2?6:10,segments=20;
    const float bottleY[]={-.055f,-.05f,.065f,.09f,.13f,.14f,.145f};
    const float bottleR[]={.022f,.032f,.032f,.013f,.013f,.012f,.002f};
    auto at=[&](int ring,int segment) {
        const float a=float(segment)*6.2831853f/segments;
        const float t=float(ring)*3.14159265f/rings;
        const float radius=kind==2?bottleR[ring]:.034f*std::sin(t);
        const float y=kind==2?bottleY[ring]:-.038f*std::cos(t);
        const float light=.66f+.22f*std::cos(a)+.12f*std::sin(t);
        return Vertex{radius*std::cos(a),y,-.025f+radius*std::sin(a),.26f*light,(kind==2?.33f:.31f)*light,.13f*light};
    };
    for(int i=0;i<rings;++i)for(int j=0;j<segments;++j){auto a=at(i,j),b=at(i,j+1),c=at(i+1,j),d=at(i+1,j+1);tri(a,c,b);tri(c,d,b);}
    if(kind==2)box(.006f,.15f,-.025f,.008f,.025f,.006f,.57f,.51f,.36f);
    else {box(0,.04f,-.025f,.014f,.007f,.016f,.24f,.25f,.20f);box(.027f,.006f,-.025f,.004f,.039f,.010f,.31f,.32f,.27f);}
    return out;
}
}
