#pragma once
#include <cmath>
#include <cstdint>

namespace BF2VR {
// Rest pose is in tracking space so looking around cannot wake a parked grip.
struct WeaponInput {
    struct Pose { float x,y,z,qx,qy,qz,qw; };
    Pose rest{};
    bool controller=true, parked=false;
    uint64_t lastDesktop=0;
    bool Update(uint64_t now,bool desktop,bool controls,const Pose* pose) {
        if(desktop) {
            controller=false;
            parked=false;
            lastDesktop=now;
        }
        if(!pose) { parked=false; return false; }
        if(controller)return true;
        if(!parked || now-lastDesktop<150) {
            rest=*pose;
            parked=true;
            return false;
        }
        const auto& p=*pose;
        const float x=p.x-rest.x,y=p.y-rest.y,z=p.z-rest.z;
        const float dot=p.qx*rest.qx+p.qy*rest.qy+p.qz*rest.qz+p.qw*rest.qw;
        // Three centimetres or ten degrees, ignoring quaternion sign changes.
        controller=controls || x*x+y*y+z*z>.0009f || std::abs(dot)<.9961947f;
        return controller;
    }
};
}
