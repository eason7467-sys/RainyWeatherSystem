#pragma once
// Pure C++17 CPU implementation; usable in standalone tests without Unreal.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <vector>

namespace TANormalHeight
{
struct Normal { float x=0, y=0, z=1; }; // Canonical DirectX data, image rows increase downward.
inline Normal Decode(float r,float g,float b,bool flipGreen)
{
    float nx=r*2-1,ny=(g*2-1)*(flipGreen?-1.0f:1.0f),nz=b*2-1;
    if(b<0.02f&&(nx*nx+ny*ny)<=1.05f){
        nz=std::sqrt(std::max(0.0f,1.0f-nx*nx-ny*ny));
    }
    return {nx,ny,nz};
}
struct CurlCheckResult
{
    bool detectedOpenGL=false;
    bool confident=false;
    double curlDX=0;
    double curlGL=0;
};
// Detect whether unflipped image normals follow DirectX (+G down) or OpenGL (+G up)
// using the exact discrete integrability (curl-free) identity on 2x2 cells:
// (q[x+1,y] - q[x,y]) - (p[x,y+1] - p[x,y]) == 0 for the true gradient sign.
inline CurlCheckResult DetectGreenConvention(int w,int h,const std::vector<Normal>&unflippedNormals,bool tileable)
{
    CurlCheckResult res;
    if(w<2||h<2||unflippedNormals.size()!=size_t(w)*h)return res;
    std::vector<double> p(unflippedNormals.size(),0),q(unflippedNormals.size(),0);
    std::vector<uint8_t> valid(unflippedNormals.size(),0);
    for(size_t i=0;i<unflippedNormals.size();++i){
        const auto&n=unflippedNormals[i];
        double len=std::sqrt(n.x*n.x+n.y*n.y+n.z*n.z);
        if(!std::isfinite(len)||len<0.1||n.z<0.05)continue;
        p[i]=-double(n.x)/n.z;
        q[i]=-double(n.y)/n.z;
        valid[i]=1;
    }
    const int xEnd=tileable?w:w-1;
    const int yEnd=tileable?h:h-1;
    double eDX=0,eGL=0;
    size_t count=0;
    for(int y=0;y<yEnd;++y){
        const int y1=(y+1)%h;
        for(int x=0;x<xEnd;++x){
            const int x1=(x+1)%w;
            const size_t i00=size_t(y)*w+x;
            const size_t i10=size_t(y)*w+x1;
            const size_t i01=size_t(y1)*w+x;
            if(!valid[i00]||!valid[i10]||!valid[i01])continue;
            const double dp_dy=p[i01]-p[i00];
            const double dq_dx=q[i10]-q[i00];
            const double cDX=dq_dx-dp_dy;
            const double cGL=-dq_dx-dp_dy;
            eDX+=cDX*cDX;
            eGL+=cGL*cGL;
            ++count;
        }
    }
    if(count==0)return res;
    res.curlDX=eDX/double(count);
    res.curlGL=eGL/double(count);
    const double eps=1e-12;
    if(res.curlDX+res.curlGL>eps){
        if(res.curlGL<res.curlDX*0.85){res.detectedOpenGL=true;res.confident=true;}
        else if(res.curlDX<res.curlGL*0.85){res.detectedOpenGL=false;res.confident=true;}
    }
    return res;
}
struct Options
{
    bool tileable=true, invert=false;
    float strength=1;
    int maxCycles=100;
    double tolerance=0.0001;
};
struct Result
{
    int width=0, height=0, cycles=0, invalid=0;
    double relativeResidual=0;
    bool cancelled=false, converged=false;
    std::string error;
    std::vector<float> raw;
    std::vector<uint16_t> pixels;
};
struct Level
{
    int w=0,h=0;
    std::vector<double> x,b,tmp;
    Level(int W,int H):w(W),h(H),x(size_t(W)*H,0),b(x.size(),0),tmp(x.size(),0){}
};
inline void ZeroMean(std::vector<double>& a)
{
    double mean=0; for(double v:a) mean+=v;
    mean/=double(a.size()); for(double&v:a) v-=mean;
}
inline double Neighbors(const Level& l,const std::vector<double>& a,int x,int y,bool wrap,int&degree)
{
    double sum=0;degree=0;
    auto add=[&](int xx,int yy){
        if(wrap){xx=(xx+l.w)%l.w;yy=(yy+l.h)%l.h;}
        if(xx>=0&&xx<l.w&&yy>=0&&yy<l.h){sum+=a[size_t(yy)*l.w+xx];++degree;}
    };
    add(x-1,y);add(x+1,y);add(x,y-1);add(x,y+1);return sum;
}
inline void Smooth(Level&l,bool wrap,int iterations)
{
    for(int k=0;k<iterations;++k){
        for(int y=0;y<l.h;++y)for(int x=0;x<l.w;++x){
            int d=0;size_t i=size_t(y)*l.w+x;
            double n=Neighbors(l,l.x,x,y,wrap,d);
            l.tmp[i]=l.x[i]*0.2+0.8*(l.b[i]+n)/double(d);
        }
        l.x.swap(l.tmp);
    }
}
inline double Residual(Level&l,bool wrap,std::vector<double>* out=nullptr)
{
    double r2=0;
    if(out)out->resize(l.x.size());
    for(int y=0;y<l.h;++y)for(int x=0;x<l.w;++x){
        int d=0;size_t i=size_t(y)*l.w+x;
        double n=Neighbors(l,l.x,x,y,wrap,d);
        double r=l.b[i]-(double(d)*l.x[i]-n);
        r2+=r*r;if(out)(*out)[i]=r;
    }
    return std::sqrt(r2/double(l.x.size()));
}
inline double Sample(const Level&l,double x,double y,bool wrap)
{
    int ix=int(std::floor(x)),iy=int(std::floor(y));double fx=x-ix,fy=y-iy;
    auto at=[&](int xx,int yy){
        if(wrap){xx=(xx%l.w+l.w)%l.w;yy=(yy%l.h+l.h)%l.h;}
        else{xx=std::clamp(xx,0,l.w-1);yy=std::clamp(yy,0,l.h-1);}
        return l.x[size_t(yy)*l.w+xx];
    };
    return (at(ix,iy)*(1-fx)+at(ix+1,iy)*fx)*(1-fy)+(at(ix,iy+1)*(1-fx)+at(ix+1,iy+1)*fx)*fy;
}
inline bool Cycle(std::vector<Level>&levels,size_t index,bool wrap,const std::function<bool()>&cancel)
{
    if(cancel&&cancel())return false;
    Level&l=levels[index];
    if(index+1==levels.size()){Smooth(l,wrap,80);ZeroMean(l.x);return true;}
    Smooth(l,wrap,5);
    std::vector<double> residual;Residual(l,wrap,&residual);
    Level&c=levels[index+1];std::fill(c.x.begin(),c.x.end(),0);
    // Full-weighting at grid-point positions. Coarse operator has spacing twice the fine one.
    for(int y=0;y<c.h;++y)for(int x=0;x<c.w;++x){
        int sx=std::min(2*x,l.w-1),sy=std::min(2*y,l.h-1);
        auto at=[&](int xx,int yy){
            if(wrap){xx=(xx+l.w)%l.w;yy=(yy+l.h)%l.h;}
            else{xx=std::clamp(xx,0,l.w-1);yy=std::clamp(yy,0,l.h-1);}
            return residual[size_t(yy)*l.w+xx];
        };
        double r=0;for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx)
            r+=at(sx+dx,sy+dy)*(dx==0?2:1)*(dy==0?2:1);
        c.b[size_t(y)*c.w+x]=r*0.25;
    }
    ZeroMean(c.b);
    if(!Cycle(levels,index+1,wrap,cancel))return false;
    for(int y=0;y<l.h;++y)for(int x=0;x<l.w;++x)
        l.x[size_t(y)*l.w+x]+=Sample(c,x*0.5,y*0.5,wrap);
    Smooth(l,wrap,5);ZeroMean(l.x);return true;
}
inline Result Integrate(int w,int h,const std::vector<Normal>&normals,const Options&o,
    std::function<bool()>cancel={},std::function<void(float)>progress={})
{
    Result result;result.width=w;result.height=h;
    if(w<2||h<2||w>4096||h>4096||normals.size()!=size_t(w)*h){result.error="Unsupported image dimensions";return result;}
    if(!std::isfinite(o.strength)||o.strength<0||o.maxCycles<1||o.tolerance<=0){result.error="Invalid conversion settings";return result;}
    std::vector<double>p(normals.size()),q(normals.size());
    for(size_t i=0;i<normals.size();++i){
        if((i%65536)==0&&cancel&&cancel()){result.cancelled=true;return result;}
        const auto&n=normals[i];double length=std::sqrt(n.x*n.x+n.y*n.y+n.z*n.z);
        if(!std::isfinite(length)||length<0.1||n.z<-0.35){++result.invalid;p[i]=q[i]=0;continue;}
        // Clamp near-grazing normals on steep bevels so Poisson integration stays well-conditioned.
        const double nz=std::max(double(n.z),0.12);
        p[i]=-double(n.x)/nz/w;q[i]=-double(n.y)/nz/h;
    }
    if(result.invalid>int(normals.size()*90/100)){result.error="More than 90% invalid normals; check tangent-space input";return result;}
    std::vector<Level>levels;
    for(int W=w,H=h;;W=(W+1)/2,H=(H+1)/2){levels.emplace_back(W,H);if(W<=4||H<=4)break;}
    Level&fine=levels[0];
    // Graph least squares: minimize sum((h[j]-h[i])-averageGradient)^2.
    for(int y=0;y<h;++y)for(int x=0;x<w;++x){
        size_t i=size_t(y)*w+x;
        if(x+1<w||o.tileable){size_t j=size_t(y)*w+(x+1)%w;double g=(p[i]+p[j])*0.5;fine.b[i]-=g;fine.b[j]+=g;}
        if(y+1<h||o.tileable){size_t j=size_t((y+1)%h)*w+x;double g=(q[i]+q[j])*0.5;fine.b[i]-=g;fine.b[j]+=g;}
    }
    ZeroMean(fine.b);double base=0;for(double v:fine.b)base+=v*v;base=std::sqrt(base/fine.b.size());
    if(base>1e-14){
        for(int cycle=0;cycle<o.maxCycles;++cycle){
            if(!Cycle(levels,0,o.tileable,cancel)){result.cancelled=true;return result;}
            result.cycles=cycle+1;result.relativeResidual=Residual(fine,o.tileable)/base;
            if(progress)progress(float(cycle+1)/float(o.maxCycles));
            if(!std::isfinite(result.relativeResidual)||result.relativeResidual>1e6){result.error="Solver diverged";return result;}
            if(result.relativeResidual<=o.tolerance){result.converged=true;break;}
        }
    }else result.converged=true;
    if(cancel&&cancel()){result.cancelled=true;return result;}
    auto mm=std::minmax_element(fine.x.begin(),fine.x.end());double lo=*mm.first,range=*mm.second-lo;
    result.raw.reserve(normals.size());result.pixels.reserve(normals.size());
    for(double v:fine.x){
        result.raw.push_back(float(v));
        double normalized=range>1e-10?(v-lo)/range:0.5;
        double adjusted=std::clamp(0.5+(normalized-0.5)*o.strength,0.0,1.0);
        if(o.invert)adjusted=1-adjusted;
        result.pixels.push_back(uint16_t(std::lround(adjusted*65535)));
    }
    return result;
}
}
