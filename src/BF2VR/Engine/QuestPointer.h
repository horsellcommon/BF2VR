#pragma once
#include <CameraAnchor.h>
#include <algorithm>
#include <optional>
#include <cstdint>

namespace BF2VR {
// Compare physical cursor positions before inverse menu scaling. Only
// movement away from the last commanded point counts as external input.
class MenuPointerOwner {
    bool initialized=false,controller=false,held=false;
    int expectedX=0,expectedY=0;
    Vec4 reference{};
    uint64_t lastMotion=0,mouseUntil=0;
public:
    void Reset() { *this=MenuPointerOwner{}; }
    void Expect(int x,int y) { expectedX=x;expectedY=y; }
    bool Update(int x,int y,const Vec4& direction,bool click,bool mouseButton,uint64_t now) {
        const bool pressed=click && !held;
        held=click;
        const bool external=initialized && (x!=expectedX || y!=expectedY);
        Expect(x,y);
        if(!initialized || external || mouseButton) {
            initialized=true;
            controller=false;
            reference=direction;
            if(external || mouseButton)mouseUntil=now+650;
            return false;
        }
        if(now<mouseUntil) { reference=direction;return false; }
        const float dx=direction.x-reference.x,dy=direction.y-reference.y,dz=direction.z-reference.z;
        // Chord lengths of unit directions: ~2 degrees to wake, ~0.4 to stay active.
        const float threshold=controller?.007f:.035f;
        if(pressed || (!click && dx*dx+dy*dy+dz*dz>=threshold*threshold)) {
            controller=true;reference=direction;lastMotion=now;
        }
        if(controller && !click && now-lastMotion>=450) {
            controller=false;reference=direction;
        }
        return controller;
    }
};

// Aiming the right controller on entry establishes the neutral direction.
class QuestPointer {
    bool calibrated=false,armed=false;
    float yaw0=0.f,pitch0=0.f;
public:
    struct Sample {float x,y;bool click;};
    void Reset() {calibrated=armed=false;}
    std::optional<Sample> Update(const Vec4& backward,bool down,float scale) {
        if(!std::isfinite(backward.x) || !std::isfinite(backward.y) || !std::isfinite(backward.z)) {
            Reset();return {};
        }
        const float yaw=std::atan2(-backward.x,backward.z);
        const float pitch=std::atan2(-backward.y,std::hypot(backward.x,backward.z));
        if(!calibrated) {yaw0=yaw;pitch0=pitch;calibrated=true;}
        if(!down)armed=true;
        const float turn=std::remainder(yaw-yaw0,6.2831853f);
        const float x=std::clamp(.5f+turn*scale/1.2f,.001f,.999f);
        const float y=std::clamp(.5f-(pitch-pitch0)*scale/.8f,.001f,.999f);
        return Sample{x,y,armed && down};
    }
};
}
