#pragma once
#include <CameraAnchor.h>
#include <atomic>
#include <algorithm>
#include <cstdint>
namespace BF2VR {
// The final shot precedes automatic cooling. Only permit the local particle
// filter after a burst, and leave the near tracer and flash interval alone.
struct CoolingWindow {
    uintptr_t weapon{};
    uint64_t last{};
    unsigned burst{};
    void Shot(uintptr_t id,uint64_t now){
        burst=(weapon==id && now-last<=400)?(std::min)(burst+1,3u):1;
        last=now;weapon=id;
    }
    bool Active(uintptr_t id,uint64_t now)const{
        return id && id==weapon && burst>=3 && now-last>=96 && now-last<3000;
    }
};
#ifdef BF2VR_DIAGNOSTICS
inline std::atomic<uint64_t> ventUntil{};
inline std::atomic<int> boreMm{0};
inline std::atomic<uint64_t> triggerDown{},fireSent{},firstShotMs{},dispatchMs{};
#endif
inline void AdjustBore(Matrix4& muzzle,int mm){
    const float d=mm*.001f;
    muzzle.o.x+=d*muzzle.y.x;
    muzzle.o.y+=d*muzzle.y.y;
    muzzle.o.z+=d*muzzle.y.z;
}
// Translate visual positions only, preserving the packed fourth lane.
inline Vec4 OffsetEffect(Vec4 v,const Vec4& delta) {
    v.x+=delta.x;v.y+=delta.y;v.z+=delta.z;
    return v;
}
inline Vec4 EffectPoint(const Matrix4& transform,Vec4 p){
    const auto& m=transform;
    return {m.o.x+p.x*m.x.x+p.y*m.y.x+p.z*m.z.x,
            m.o.y+p.x*m.x.y+p.y*m.y.y+p.z*m.z.y,
            m.o.z+p.x*m.x.z+p.y*m.y.z+p.z*m.z.z,p.w};
}
// A shot inherits its native spread once. Translation never applies to velocity.
inline bool RedirectRifle(const Matrix4& socket,const Matrix4& muzzle,Vec4 velocity,Vec4& out){
    if(!ValidRigid(socket)||!ValidRigid(muzzle))return false;
    const auto speed=[](Vec4 v){return std::sqrt(v.x*v.x+v.y*v.y+v.z*v.z);};
    const float v=speed(velocity);
    if(!(v>=690 && v<=710))return false;
    auto local=InverseRigid(socket);
    local.o={};
    auto relative=EffectPoint(local,velocity);
    if(relative.z<.98f*v)return false;
    auto rotation=muzzle;
    rotation.o={};
    auto next=EffectPoint(rotation,relative);
    const float len=speed(next);
    if(!(len>.9f*v && len<1.1f*v))return false;
    out={next.x*v/len,next.y*v/len,next.z*v/len,velocity.w};
    return true;
}
// Diagnostic selection applies to new shots only. Both effects always spawn.
constexpr bool TrackShotEffect(unsigned mode,bool flash){
    return mode<=3 && (mode & (flash?2u:1u))!=0;
}
// Bit 0 follows the travelling effect, bit 1 follows the muzzle parameters.
constexpr unsigned BoltPreviewParts(bool f5,bool f6){
    return (f6?0u:1u)|(f5?0u:2u);
}
struct WeaponRay {
    Vec4 origin{},direction{};
    Vec4 At(float distance) const {
        return {origin.x+distance*direction.x,origin.y+distance*direction.y,origin.z+distance*direction.z,1};
    }
};
// Transform any native weapon socket, including vents, with the same rigid
// motion as the rendered model. Keep roll and the socket's own orientation.
struct WeaponPlacement {
    Matrix4 model{},muzzle{};
    Matrix4 Attach(const Matrix4& nativeModel,const Matrix4& socket) const {
        return ComposeRigid(model,ComposeRigid(InverseRigid(nativeModel),socket));
    }
    // Resolve in world space at the matching eye pose. Dynamic attachment
    // offsets are relative to the selected bone, never to the camera.
    bool EffectPose(unsigned bone,const Matrix4& eye,const Matrix4& local,Matrix4& result) const {
        constexpr unsigned weaponBone=6, muzzleBone=12;
        if((bone!=weaponBone && bone!=muzzleBone)||!ValidRigid(eye)||!ValidRigid(local))return false;
        const auto& anchor=bone==muzzleBone?muzzle:model;
        if(!ValidRigid(anchor))return false;
        const auto pose=ComposeRigid(ComposeRigid(eye,anchor),local);
        if(!ValidRigid(pose))return false;
        result=pose;
        return true;
    }
    WeaponRay Ray() const {
        const auto& z=muzzle.z;
        const float length=std::sqrt(z.x*z.x+z.y*z.y+z.z*z.z);
        return {muzzle.o,{z.x/length,z.y/length,z.z/length,0}};
    }
};
inline bool PlaceWeapon(const Matrix4& grip,const Matrix4& model,const Matrix4& muzzle,WeaponPlacement& out) {
    if(!ValidRigid(grip)||!ValidRigid(model)||!ValidRigid(muzzle))return false;
    const auto tip=ComposeRigid(InverseRigid(model),muzzle);
    if(!ValidRigid(tip)||tip.o.z<.03f||tip.o.z>2.f||std::abs(tip.o.x)>.25f||
       std::abs(tip.o.y)>.35f||tip.z.z<.95f)return false;
    // Match the model shader's grip anchor and X/Z reversal.
    constexpr Matrix4 anchor{{-1,0,0,0},{0,1,0,0},{0,0,-1,0},{0,.035f,-.030f,1}};
    const auto placed=ComposeRigid(grip,anchor);
    out={placed,ComposeRigid(placed,tip)};
#ifdef BF2VR_DIAGNOSTICS
    AdjustBore(out.muzzle,boreMm.load());
#endif
    return ValidRigid(out.muzzle);
}
inline bool MakeWeaponRay(const Matrix4& grip,const Matrix4& model,const Matrix4& muzzle,WeaponRay& result) {
    WeaponPlacement placement;
    if(!PlaceWeapon(grip,model,muzzle,placement))return false;
    result=placement.Ray();
    return true;
}
// Store the native emitter in grip space once. Never accumulate frame deltas.
inline bool FollowFlash(const Matrix4& grip,const Matrix4& local,Matrix4& pose){
    if(!ValidRigid(grip)||!ValidRigid(local))return false;
    auto next=ComposeRigid(grip,local);
    if(!ValidRigid(next))return false;
    next.o.w=pose.o.w;
    pose=next;
    return true;
}
// Estimate travel of the barrel tip, including wrist rotation, without
// changing the stored transform or the shot. Reject tracking discontinuities.
inline bool LeadFlash(const Matrix4& previous,const Matrix4& local,float dt,float lead,Vec4& origin){
    if(!(dt>=.004f && dt<=.06f && lead>0 && lead<=.04f)||!ValidRigid(previous)||!ValidRigid(local))return false;
    const auto prev=EffectPoint(previous,local.o);
    const float x=origin.x-prev.x,y=origin.y-prev.y,z=origin.z-prev.z;
    const float distance=std::sqrt(x*x+y*y+z*z);
    if(!(distance>.0005f && distance<6.f*dt))return false;
    const float k=(std::min)({lead/dt,1.5f,.075f/distance});
    origin.x+=k*x;origin.y+=k*y;origin.z+=k*z;
    return true;
}
inline bool NearTrail(const WeaponRay& ray,float focal,float* points){
    const auto& a=ray.origin;
    if(!(a.z<-.05f && focal>0))return false;
    const float t=ray.direction.z>0 ? (std::min)(.65f,(-.05f-a.z)/ray.direction.z) : .65f;
    const auto b=ray.At(t);
    points[0]=-focal*a.x/a.z;points[1]=-focal*a.y/a.z;
    points[2]=-focal*b.x/b.z;points[3]=-focal*b.y/b.z;
    return true;
}
// Until a native hit query is available, use the same distant point for both eyes.
inline bool PreviewAim(const WeaponRay& ray,float focal,Vec2& ndc) {
    if(!std::isfinite(focal)||focal<=0)return false;
    const auto p=ray.At(25.f);
    if(!std::isfinite(p.x)||!std::isfinite(p.y)||!std::isfinite(p.z))return false;
    if(p.z>=-.001f){ndc={8,8};return true;}
    ndc={-focal*p.x/p.z,-focal*p.y/p.z};
    return std::isfinite(ndc.x)&&std::isfinite(ndc.y);
}
}
