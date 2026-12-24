#pragma once
#include <Classes.h>
#include <cmath>
#include <cstddef>
namespace BF2VR {
static_assert(offsetof(WorldRenderSettings,aaDisocclusionFactor)==0x37c);
struct TaaOverride {
    WorldRenderSettings* owner=nullptr;
    float original=0;
    bool Update(WorldRenderSettings* settings,bool enable) {
        if(!settings || !std::isfinite(settings->aaDisocclusionFactor))return false;
        auto& factor=settings->aaDisocclusionFactor;
        if(enable) {
            if(owner!=settings || factor!=1.f)original=factor;
            owner=settings;
            if(factor!=1.f)factor=1.f;
        } else {
            if(settings==owner && factor==1.f)factor=original;
            owner=nullptr;
        }
        return enable;
    }
};
}
