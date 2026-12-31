#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace BF2VR {
struct QuestGamepad {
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

// Require neutral after focus changes, then report both triggers immediately.
class QuestTriggers {
    bool armed=false;
public:
    struct Output { bool aim=false,fire=false; };
private:
    Output state{};
public:
    Output Update(bool active,float left,float right) {
        if(!active || !std::isfinite(left) || !std::isfinite(right)) {
            armed=false;state={};return {};
        }
        if(!armed) {
            armed=left<=.40f && right<=.35f;
            return {};
        }
        state={left>(state.aim?.40f:.55f),right>(state.fire?.35f:.55f)};
        return state;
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
