#pragma once
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace fc2vr::binocular_geometry {
struct Plane {float x,y,z,d;};
struct Edge {std::uint32_t face[2], vertex[2];};
constexpr unsigned MaxFaces=128,MaxEdges=256,MaxMono=MaxFaces+MaxEdges;
static_assert(sizeof(Plane)==16 && sizeof(Edge)==16);

inline bool ValidPlane(const Plane& p) {
    const double norm=double(p.x)*p.x+double(p.y)*p.y+double(p.z)*p.z;
    return norm>0.998 && norm<1.002 && std::isfinite(p.d);
}
inline unsigned JoinAll(const Plane* l,std::uint32_t nl,const Plane* r,std::uint32_t nr,Plane* joined) {
    std::memcpy(joined,l,nl*sizeof(Plane));
    unsigned n=nl;
    for(unsigned j=0;j<nr;++j) {
        unsigned i=0;
        for(;i<n;++i) {
            auto& p=joined[i];
            if(p.x==r[j].x && p.y==r[j].y && p.z==r[j].z) {
                if(r[j].d>p.d)p.d=r[j].d;
                break;
            }
        }
        if(i==n)joined[n++]=r[j];
    }
    for(unsigned i=0;i<n;++i) {
        auto& p=joined[i];p.d+=0.025f+16.f*FLT_EPSILON*(std::fabs(p.d)+8192.f);
        if(!std::isfinite(p.d))return 0;
    }
    return n;
}

// The source and target halfspaces are native float[] interpreted over R3.
// Given a point satisfying all retained planes, a nonnegative combination of
// three retained normals implies the target halfspace if its combined lower
// bound exceeds the target offset. This certificate has no visibility range.
struct D3 {double x,y,z;};
inline D3 Normal(const Plane& p){return {p.x,p.y,p.z};}
inline D3 Cross(D3 a,D3 b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
inline double Dot3(D3 a,D3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
inline bool SameNormal(const Plane& a,const Plane& b){return a.x==b.x && a.y==b.y && a.z==b.z;}
inline double Signed(const Plane& p,const float* point) {
    return double(p.x)*point[0]+double(p.y)*point[1]+double(p.z)*point[2]-double(p.d);
}
inline Plane Inward(Plane p) {
    p.d+=0.030f+16.f*FLT_EPSILON*(std::fabs(p.d)+8192.f);
    return p;
}
inline bool Certificate(const Plane& target,const Plane& a,const Plane& b,const Plane& c) {
    const D3 t=Normal(target),an=Normal(a),bn=Normal(b),cn=Normal(c);
    const D3 bc=Cross(bn,cn),ct=Cross(cn,an),ab=Cross(an,bn);
    const double det=Dot3(an,bc);
    if(std::fabs(det)<0.005)return false;
    // Unit components <=1.002. For |det|>=.005 and coefficients <=32, the
    // error in each binary64 determinant/quotient is below 1e-10 even with
    // cancellation (six unit triple products per determinant).
    constexpr double err=1.e-10;
    const double x=Dot3(t,bc)/det,y=Dot3(t,ct)/det,z=Dot3(t,ab)/det;
    if(!(x>err && y>err && z>err && x<32 && y<32 && z<32))return false;
    const double offsets=std::fabs(a.d)+std::fabs(b.d)+std::fabs(c.d);
    const double bound=x*a.d+y*b.d+z*c.d;
    return bound-double(target.d)>0.004+err*(1.+offsets)*2.;
}
inline bool Proven(const Plane& target,const Plane* retained,unsigned n,unsigned a,unsigned b) {
    for(unsigned i=0;i<n;++i)
        if(SameNormal(target,retained[i]) && retained[i].d>=target.d)return true;
    for(unsigned i=0;i<n;++i)
        if(i!=a && i!=b && Certificate(target,retained[a],retained[b],retained[i]))return true;
    return false;
}
inline Plane Angular(const Plane& s,const Plane& cap,const Plane& neighbor) {
    // The small angular tightening produces a well-conditioned interior proof
    // even for non-coplanar eyes and finite-precision native planes.
    constexpr double h=0.00020,w=0.00016;
    const double x=s.x-h*cap.x-w*neighbor.x,y=s.y-h*cap.y-w*neighbor.y,
                 z=s.z-h*cap.z-w*neighbor.z,d=s.d-h*cap.d-w*neighbor.d;
    const double length=std::sqrt(x*x+y*y+z*z);
    return Inward({float(x/length),float(y/length),float(z/length),float(d/length)});
}
inline unsigned BuildStereoVolume(const Plane* facePlanes,unsigned faceCount,const Edge* edgeRows,unsigned edgeCount,
                                  const float origins[2][3],const Plane* left,unsigned nl,
                                  const Plane* right,unsigned nr,Plane* output) {
    if(nl!=nr || nl<4 || nl>64)return JoinAll(left,nl,right,nr,output);
    if(!facePlanes || !faceCount || faceCount>MaxFaces || !edgeRows)return JoinAll(left,nl,right,nr,output);
    int faceCap[MaxFaces];unsigned caps=0;
    for(unsigned f=0;f<faceCount;++f) {
        const auto& face=facePlanes[f];
        const double l=Signed(face,origins[0]),r=Signed(face,origins[1]);
        if(!ValidPlane(face) || (l<0)!=(r<0) || std::fabs(l)<0.02 || std::fabs(r)<0.02)
            return JoinAll(left,nl,right,nr,output);
        faceCap[f]=-1;
        if(l<0 || faceCount==1) {
            if(caps>=nl || !SameNormal(left[caps],right[caps]) || left[caps].d!=right[caps].d)
                return JoinAll(left,nl,right,nr,output);
            faceCap[f]=int(caps);
            output[caps]=Inward(left[caps]);++caps;
        }
    }
    if(!caps || nl<caps+3)return JoinAll(left,nl,right,nr,output);
    unsigned capFor[64]{},n=caps;
    Plane choice[64];
    for(unsigned j=0;j<edgeCount;++j) {
        const auto& row=edgeRows[j];unsigned cap=0;
        if(faceCount>1) {
            if(row.face[0]>=faceCount || row.face[1]>=faceCount)return JoinAll(left,nl,right,nr,output);
            const int a=faceCap[row.face[0]],b=faceCap[row.face[1]];
            if((a>=0)==(b>=0))continue;
            cap=unsigned(a>=0?a:b);
        }
        if(n>=nl)return JoinAll(left,nl,right,nr,output);
        // For H>=0 behind the cap, S_R is a positive scaling of S_L-kH.
        // From H(R)<0, S_L(R)<0 chooses the more restrictive right plane.
        // Geometry proposes this choice; the independent implication test
        // decides whether the two stored native restrictions can be removed.
        choice[n]=Signed(left[n],origins[1])<0 ? right[n] : left[n];
        capFor[n++]=cap;
    }
    if(n!=nl)return JoinAll(left,nl,right,nr,output);
    for(unsigned j=caps;j<n;++j) {
        unsigned k=(j+1<n)?j+1:caps;
        // Choose a third plane that spans 3D with this edge and cap.
        const D3 cross=Cross(Normal(choice[j]),Normal(output[capFor[j]]));
        double best=std::fabs(Dot3(cross,Normal(choice[k])));
        for(unsigned m=caps;m<n;++m)if(m!=j) {
            const double span=std::fabs(Dot3(cross,Normal(choice[m])));
            if(span>best){k=m;best=span;}
        }
        output[j]=Angular(choice[j],left[capFor[j]],choice[k]);
        if(!ValidPlane(output[j]))return JoinAll(left,nl,right,nr,output);
    }
    unsigned used=n;
    for(unsigned j=caps;j<n;++j) {
        const Plane* pair[2]={left+j,right+j};
        for(const auto* p:pair) {
            if(Proven(*p,output,n,j,capFor[j]))continue;
            bool present=false;
            for(unsigned k=n;k<used;++k)if(SameNormal(*p,output[k])) {
                if(output[k].d<Inward(*p).d)output[k].d=Inward(*p).d;
                present=true;break;
            }
            if(!present) {
                if(used+1>=nl+nr-caps)return JoinAll(left,nl,right,nr,output);
                output[used++]=Inward(*p);
            }
        }
    }
    // When this shape has no profitable certificate, keep the original pair.
    if(used>=nl+nr-caps)return JoinAll(left,nl,right,nr,output);
    return used;
}
} // namespace fc2vr::binocular_geometry
