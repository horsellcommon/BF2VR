#pragma once
#include <Classes.h>
#include <cmath>
#include <cstddef>
namespace BF2VR {
static_assert(offsetof(WorldRenderSettings,aaDisocclusionFactor)==0x37c);
struct TaaOverride {
    WorldRenderSettings* owner=nullptr;
    float original=0,last=1.f;
    bool Update(WorldRenderSettings* settings,bool enable,float desired=1.f) {
        if(!settings || !std::isfinite(settings->aaDisocclusionFactor))return false;
        auto& factor=settings->aaDisocclusionFactor;
        if(enable) {
            if(!std::isfinite(desired) || desired<0 || desired>1)return false;
            if(owner!=settings || factor!=last)original=factor;
            owner=settings;
            if(factor!=desired)factor=desired;
            last=desired;
        } else {
            if(settings==owner && factor==last)factor=original;
            owner=nullptr;
        }
        return enable;
    }
};
struct PostEffects {
    char pad[0xc4];
    int32_t forceDofEnable;
    float forceDofBlurFactor;
    char pad2[0x249-0xcc];
    bool screenSpaceRaytrace;
    char pad3[0x260-0x24a];
    bool lensDistortion;
};
static_assert(offsetof(PostEffects,screenSpaceRaytrace)==0x249 && offsetof(PostEffects,lensDistortion)==0x260);
static_assert(offsetof(WorldRenderSettings,localReflectionEnable)==0x573 &&
              offsetof(WorldRenderSettings,motionBlurEnable)==0x1ac &&
              offsetof(WorldRenderSettings,skyLightingEnable)==0x1e8 &&
              offsetof(WorldRenderSettings,outdoorLightEnable)==0x510);
template<class T> struct DisableEffect {
    T* owner=nullptr;
    T original{};
    void Update(T& field,bool disable) {
        if(disable) {
            if(owner!=&field || field!=T{})original=field;
            owner=&field;
            if(field!=T{})field=T{};
        } else {
            if(owner==&field && field==T{})field=original;
            owner=nullptr;
        }
    }
};
static_assert(offsetof(WorldRenderSettings,postProcessAaMode)==0x374 &&
              offsetof(WorldRenderSettings,temporalAaJitterCount)==0x378);
struct AaOverride {
    // Frostbite PostProcessAAMode_None = 0, PostProcessAAMode_TemporalAA = 8.
    DisableEffect<int32_t> mode;
    bool Update(WorldRenderSettings* world,bool disable) {
        if(!world || world->postProcessAaMode<0 || world->postProcessAaMode>8)return false;
        mode.Update(world->postProcessAaMode,disable);
        return true;
    }
};
struct VrEffectDefaults {
    DisableEffect<bool> ray,blur;
    void Update(WorldRenderSettings* world,PostEffects* post,bool active,
                bool disableRay=true,bool disableBlur=true) {
        if(world)blur.Update(world->motionBlurEnable,active && disableBlur);
        if(post)ray.Update(post->screenSpaceRaytrace,active && disableRay);
    }
};
}
