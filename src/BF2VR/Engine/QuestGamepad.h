#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace BF2VR {
struct QuestGamepad {
    static constexpr uint32_t Jump=0x20, Crouch=0x80, Sprint=0x400;
    static constexpr uint32_t LeftAbility=0x10000, RightAbility=0x20000;
    static constexpr uint32_t Mask=Jump|Crouch|Sprint|LeftAbility|RightAbility;
    static uint32_t Buttons(bool jump,bool sprint,bool left,bool right,bool crouch) {
        return (jump?Jump:0)|(sprint?Sprint:0)|(left?LeftAbility:0)|(right?RightAbility:0)|
            (crouch?Crouch:0);
    }
    static float Trigger(float value) {
        return std::isfinite(value)?std::clamp(value,0.f,1.f):0.f;
    }
    static float Axis(float value) {
        return std::isfinite(value)?std::clamp(value,-1.f,1.f):0.f;
    }
};

class QuestPress {
    bool armed=false;
public:
    bool Update(bool active,bool pressed) {
        if(!active) {armed=false;return false;}
        if(!pressed) {armed=true;return false;}
        const bool click=armed;
        armed=false;
        return click;
    }
};

class QuestHold {
    bool armed=false;
public:
    bool Update(bool active,bool pressed) {
        if(!active)armed=false;
        else if(!pressed)armed=true;
        return active && pressed && armed;
    }
};

// Reserve a short interval for the second trigger before sending a mouse
// press. Once aim or fire starts, adding the other trigger never vents.
class QuestTriggers {
    enum Phase { WaitRelease, Ready, Pending, Normal, Vent } phase=WaitRelease;
    unsigned previous=0;
    uint64_t start=0;
public:
    static constexpr uint64_t chordMs=50;
    struct Output { bool aim=false,fire=false,reload=false; };
    Output Update(bool active,float left,float right,uint64_t now) {
        if(!active || !std::isfinite(left) || !std::isfinite(right)) {
            phase=WaitRelease;previous=0;return {};
        }
        const unsigned buttons=(left>((previous&1)?.40f:.55f)?1u:0u) |
                               (right>((previous&2)?.35f:.55f)?2u:0u);
        const unsigned old=previous;
        previous=buttons;
        if(!buttons) {
            const bool tap=phase==Pending;
            phase=Ready;
            return {tap && old==1,tap && old==2,false};
        }
        if(phase==WaitRelease || phase==Vent)return {};
        if(phase==Ready) {phase=Pending;start=now;}
        if(phase==Pending) {
            if(buttons==3 && now-start<=chordMs) {
                phase=Vent;
                return {false,false,true};
            }
            if(now-start<chordMs && (!old || old==buttons))return {};
            phase=Normal;
        }
        return {bool(buttons&1),bool(buttons&2),false};
    }
};

struct QuestWalk {
    int x=0,y=0;
    static int Direction(float v,int old) {
        v=QuestGamepad::Axis(v);
        if(v>=.35f)return 1;
        if(v<=-.35f)return -1;
        return v*old>.23f?old:0;
    }
    void Update(bool active,float horizontal,float vertical) {
        x=active?Direction(horizontal,x):0;
        y=active?Direction(vertical,y):0;
    }
};

class QuestAbilities {
    int pending=0;
    bool armed=false;
    uint64_t start=0;
public:
    // Return one pulse per press. Ignore held buttons after leaving a menu.
    int Update(bool active,bool left,bool right,uint64_t now) {
        if(!active){pending=0;armed=false;return 0;}
        const int buttons=(left?1:0)|(right?2:0);
        if(!buttons){int tap=pending;pending=0;armed=true;return tap;}
        if(!armed)return 0;
        if(buttons==3){pending=0;armed=false;return 3;}
        if(!pending){pending=buttons;start=now;}
        if(now-start<80 && pending==buttons)return 0;
        int result=pending;pending=0;armed=false;return result;
    }
};

class QuestSprint {
    QuestPress click;
    bool moving=false, pending=false, sprinting=false;
    uint64_t forwardSince=0, clickedAt=0;
public:
    bool Update(bool active,bool pressed,bool forward,uint64_t now) {
        const bool edge=click.Update(active,pressed);
        if(!active){moving=pending=sprinting=false;return false;}
        if(!forward && moving) pending=sprinting=false;
        if(forward && !moving) forwardSince=now;
        moving=forward;
        if(pending && now-clickedAt>300)pending=false;
        if(edge) {
            if(sprinting || pending) pending=sprinting=false;
            else {pending=true;clickedAt=now;}
        }
        if(pending && moving && now-forwardSince>=35) {
            pending=false;
            sprinting=true;
        }
        return sprinting;
    }
};

class QuestMouseLook {
    float carryX=0.f,carryY=0.f;
public:
    struct Delta { int x=0,y=0; };
    Delta Update(bool allowed,float x,float y,float seconds,float speed) {
        x=QuestGamepad::Axis(x);
        y=QuestGamepad::Axis(y);
        // Suppress incidental pitch during yaw. Fade back to the original
        // response between slopes 0.18 and 0.35, preserving diagonal aim.
        const float ax=std::abs(x);
        if(ax>0.f) {
            const float blend=std::clamp((std::abs(y)/ax-.18f)/.17f,0.f,1.f);
            y*=blend;
            if(blend==0.f)carryY=0.f;
        }
        const float length=std::hypot(x,y);
        constexpr float deadzone=.16f;
        if(!allowed || length<=deadzone || !std::isfinite(seconds) || seconds<=0.f ||
            !std::isfinite(speed) || speed<=0.f) {
            carryX=carryY=0.f;
            return {};
        }
        const float strength=(std::min(length,1.f)-deadzone)/(1.f-deadzone);
        const float scale=strength*strength*std::min(seconds,.035f)*speed/length;
        carryX+=x*scale;
        carryY-=y*scale;
        const Delta move{static_cast<int>(carryX),static_cast<int>(carryY)};
        carryX-=static_cast<float>(move.x);
        carryY-=static_cast<float>(move.y);
        return move;
    }
};

}
