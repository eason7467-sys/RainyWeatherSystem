#pragma once
#include <algorithm>
#include <cmath>
namespace PuddleMask
{
enum class BrushShape { Round, Irregular, Long, Bent, Double, Broken };
// Coordinates already rotated by the caller. No trigonometry for circular/oval lobes.
inline float BrushAlphaAligned(BrushShape shape,double x,double y,float softness)
{
    double d=0;
    switch(shape)
    {
    case BrushShape::Round:d=std::sqrt(x*x+y*y);break;
    case BrushShape::Irregular:{const double r=std::sqrt(x*x+y*y);if(r==0)return 1;const double c=x/r,s=y/r,c3=c*c*c;const double sin3=3*s-4*s*s*s,cos3=4*c3-3*c,cos5=16*c3*c*c-20*c3+5*c;d=r/(.82+.1*(sin3*.9210609940028851+cos3*.3894183423086505)+.06*cos5);break;}
    case BrushShape::Long:{const double a=x/.96,b=y/.38;d=std::sqrt(a*a+b*b);break;}
    case BrushShape::Bent:{const double a=x/.9,b=(y-.26*std::cos(x*2.7))/.32;d=std::sqrt(a*a+b*b);break;}
    case BrushShape::Double:{double a=(x+.39)/.58,b=(y+.12)/.65,c=(x-.39)/.58,e=(y-.12)/.65;d=std::sqrt(std::min(a*a+b*b,c*c+e*e));break;}
    default:{double a=(x+.48)/.35,b=(y+.3)/.32,c=(x-.26)/.5,e=(y+.15)/.4,f=(x+.1)/.32,g=(y-.5)/.28;d=std::sqrt(std::min({a*a+b*b,c*c+e*e,f*f+g*g}));break;}
    }
    if(d>=1)return 0;if(softness<=0)return 1;
    const float t=std::clamp(float((1-d)/softness),0.f,1.f);return t*t*(3-2*t);
}
inline float BrushAlpha(BrushShape shape,double x,double y,float softness,double radians=0)
{
    const double c=std::cos(radians),s=std::sin(radians),xx=x*c+y*s;
    return BrushAlphaAligned(shape,xx,-x*s+y*c,softness);
}
}
