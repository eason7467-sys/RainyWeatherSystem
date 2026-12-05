#pragma once
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>
namespace TAMaterialBridge
{
inline std::vector<std::string> HeightSiblingCandidates(const std::string& sourceName)
{
    size_t roleStart = std::string::npos;
    size_t roleEnd = 0;
    bool normalRole = false;
    size_t tokenStart = 0;
    while (tokenStart < sourceName.size())
    {
        size_t tokenEnd = sourceName.find_first_of("_-", tokenStart);
        if (tokenEnd == std::string::npos)
        {
            tokenEnd = sourceName.size();
        }
        std::string token = sourceName.substr(tokenStart, tokenEnd - tokenStart);
        std::transform(token.begin(), token.end(), token.begin(), [](char c)
        {
            return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
        });
        const bool isNormal = token == "normal" || token == "nor" || token == "norm" || token == "n"
            || token == "normaldx" || token == "normalgl";
        const bool isColor = token == "basecolor" || token == "albedo" || token == "diff"
            || token == "diffuse" || token == "color" || token == "colour";
        if (isNormal || isColor)
        {
            roleStart = tokenStart;
            roleEnd = tokenEnd;
            normalRole = isNormal;
        }
        tokenStart = tokenEnd + 1;
    }
    if (roleStart == std::string::npos)
    {
        return {};
    }

    std::vector<std::string> suffixes{sourceName.substr(roleEnd)};
    if (normalRole && roleEnd < sourceName.size())
    {
        const size_t conventionStart = roleEnd + 1;
        size_t conventionEnd = sourceName.find_first_of("_-", conventionStart);
        if (conventionEnd == std::string::npos)
        {
            conventionEnd = sourceName.size();
        }
        std::string convention = sourceName.substr(conventionStart, conventionEnd - conventionStart);
        std::transform(convention.begin(), convention.end(), convention.begin(), [](char c)
        {
            return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
        });
        if (convention == "dx" || convention == "gl" || convention == "directx" || convention == "opengl")
        {
            suffixes.push_back(sourceName.substr(conventionEnd));
        }
    }
    std::vector<std::string> candidates;
    for (const auto& suffix : suffixes)
    {
        for (const char* role : {"height", "heightmap", "disp", "displace", "displacement"})
        {
            const std::string name = sourceName.substr(0, roleStart) + role + suffix;
            if (std::find(candidates.begin(), candidates.end(), name) == candidates.end())
            {
                candidates.push_back(name);
            }
        }
    }
    return candidates;
}

inline float DecodeDataSRGB(float value, int channel, bool decode)
{
    if (!decode || channel == 3)
    {
        return value;
    }
    return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
}

inline float Scalar(float r,float g,float b,float a,int channel,bool invert)
{
    const float values[]={r,g,b,a};float v=values[std::clamp(channel,0,3)];
    if(!std::isfinite(v))return 0;return std::clamp(invert?1-v:v,0.0f,1.0f);
}
inline bool SameAspect(int w,int h,int otherW,int otherH)
{
    return w>0&&h>0&&otherW>0&&otherH>0&&std::abs(double(w)/h-double(otherW)/otherH)<=0.001;
}
inline bool RestoreMatches(const std::string&currentPath,const std::string&expectedPath,
    const std::string&currentState,const std::string&expectedState,
    const std::string&currentSlot,const std::string&expectedSlot)
{
    return !expectedPath.empty()&&!expectedState.empty()&&currentPath==expectedPath&&currentState==expectedState&&currentSlot==expectedSlot;
}
}
