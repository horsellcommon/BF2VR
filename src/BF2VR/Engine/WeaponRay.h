#pragma once
#include <CameraAnchor.h>
#include <atomic>
#include <array>
#include <string_view>
#include <algorithm>
#include <cstdint>
namespace BF2VR {
// Opt-in offline comparison. No projectile writes.
inline std::atomic_bool throwProbe{false},abilityProbe{false};
inline std::atomic_uint64_t abilityStart{};
inline std::atomic_int abilitySlot{};
inline std::atomic_uint64_t throwStart{};
struct ThrowMotion {
    struct Sample {int64_t ns; Vec4 position;};
    std::array<Sample,24> samples{};
    unsigned count=0;
    void Record(int64_t t,Vec4 p) {
        if(t<=0 || !std::isfinite(p.x+p.y+p.z)){count=0;return;}
        if(count) {
            auto& last=samples[count-1];
            if(t==last.ns)return;
            const double dt=double(t-last.ns)*1e-9;
            if(dt<0 || dt>.05 || std::hypot(p.x-last.position.x,p.y-last.position.y,p.z-last.position.z)>dt*18+.015)count=0;
        }
        unsigned skip=0;
        while(skip<count && (count-skip>=samples.size() || t-samples[skip].ns>100000000))++skip;
        if(skip){for(unsigned i=skip;i<count;++i)samples[i-skip]=samples[i];count-=skip;}
        samples[count++]={t,p};
    }
    bool Velocity(Vec4& v) const {
        v={};
        if(count<3 || samples[count-1].ns-samples[0].ns<30000000)return false;
        // Least-squares slope on actual OpenXR times, independent of frame rate.
        double mean=0,xx=0,x=0,y=0,z=0;
        for(unsigned i=0;i<count;++i)mean+=double(samples[i].ns-samples[0].ns)*1e-9/count;
        for(unsigned i=0;i<count;++i){
            double t=double(samples[i].ns-samples[0].ns)*1e-9-mean;
            xx+=t*t;x+=t*samples[i].position.x;y+=t*samples[i].position.y;z+=t*samples[i].position.z;
        }
        if(xx<=0)return false;
        v={float(x/xx),float(y/xx),float(z/xx),0};
        return true;
    }
};
// OpenXR tracking space, metres. Detect a non-contact downward tap above
// the right grip, independent of camera movement, wrist roll and world scale.
struct VentTap {
    Vec4 previous{},lastLeft{};
    int64_t last=0,blockedUntil=0;
    bool armed=false;
    bool Update(bool enabled,float squeeze,Vec4 left,Vec4 right,int64_t now) {
        const Vec4 p{left.x-right.x,left.y-right.y,left.z-right.z,0};
        const float radius2=p.x*p.x+p.z*p.z;
        if(!enabled || !(squeeze>=.65f) || !(radius2<.22f*.22f) ||
           !(p.y>0 && p.y<.65f) || now<=0 || now<blockedUntil){
            armed=false;last=0;return false;
        }
        if(now==last)return false;
        const float dt=float(now-last)*1e-9f;
        if(!last || dt<=0 || dt>.075f || std::abs(lastLeft.y-left.y)>5.f*dt ||
           std::abs(previous.y-p.y)>6.f*dt)armed=false;
        // Accept a diagonal stroke entering over the grip after crossing the top.
        const bool crossed=armed && p.y<=.18f && radius2<=.115f*.115f;
        const bool hit=crossed &&
            lastLeft.y-left.y>=.25f*dt && previous.y-p.y>=.20f*dt;
        if(crossed || p.y<=.09f)armed=false;
        if(p.y>=.21f)armed=true;
        previous=p;lastLeft=left;last=now;
        if(hit)blockedUntil=now+650000000;
        return hit;
    }
};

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

inline std::atomic<uint64_t> ventUntil{};
inline std::atomic<int> boreMm{0};
inline std::atomic<unsigned> boreProfile{};
inline std::atomic<uint64_t> boreTrim{};
constexpr uint64_t PackBore(unsigned id,int height,int length){
    return (uint64_t(id)<<32)|(uint64_t(uint16_t(height))<<16)|uint16_t(length);
}
#ifdef BF2VR_DIAGNOSTICS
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
// Accept only the standard blaster families. Special effects need separate verification.
constexpr int BlasterColor(std::string_view path,bool flash){
    if(flash && path=="FX/Weapons/Muzzleflashes/Blaster/FX_Blaster_Muzz")return 0;
    const std::string_view root=flash?"FX/Weapons/Muzzleflashes/Blaster/FX_Blaster_Muzz_":"FX/Weapons/BlasterBolts/FX_BlasterBolt_";
    if(!path.starts_with(root))return -1;
    path.remove_prefix(root.size());
    if(flash){
        for(std::string_view suffix:{"_Pistol","_SniperRifle","_LMG"})
            if(path.ends_with(suffix)){path.remove_suffix(suffix.size());break;}
    }else{
        auto split=path.find_last_of('_');
        if(split!=path.npos)path.remove_prefix(split+1);
    }
    if(path=="Red")return 0;
    if(path=="Blue")return 1;
    if(path=="Green")return 2;
    if(path=="Yellow")return 3;
    return -1;
}
constexpr bool BlasterFlash(std::string_view name){
    constexpr std::string_view root="FX/Weapons/Muzzleflashes/Blaster/";
    if(!name.starts_with(root))return false;
    name.remove_prefix(root.size());
    const auto split=name.find("_Muzz");
    if(!split || split==name.npos || name.find('/')!=name.npos)return false;
    const auto suffix=name.substr(split+5);
    return suffix.empty() || suffix.starts_with("_");
}
// Use only the axial part of the local emitter for variable-length barrels.
inline float FlashExtension(unsigned profile,float z){
    return (profile==16308 || profile==10992) && std::abs(z)<=.23f ? z : 0.f;
}
inline bool FlashSocketMatch(const Matrix4& local){
    const auto& p=local.o;
    if(!(local.z.y<-.97f))return false;
    if(p.x*p.x+p.y*p.y+p.z*p.z<.015f*.015f)return true;
    // An attachment can place the emitter on either side of the muzzle plane.
    // Keep a tight radial gate and require alignment with the local bore.
    const bool verticalMount=p.x*p.x<.01f*.01f && p.y>=-.06f && p.y<=-.035f;
    return (p.x*p.x+p.y*p.y<.035f*.035f || verticalMount) && p.z>=-.23f && p.z<=.23f;
}
inline constexpr bool GadgetFlash(unsigned profile,std::string_view path){
    return (profile==20829 && path=="FX/Gadgets/Hunter/FX_Hunter_Muzz") ||
           (profile==30225 && path=="FX/Gadgets/PingLauncher/FX_PingLauncher_Muzzle");
}
inline bool LocalShotOrigin(unsigned profile,float tipSquared,float startSquared){
    constexpr float limit=.065f*.065f;
    return tipSquared<limit || (profile==30225 && startSquared<limit && tipSquared<1.f);
}
// A shot inherits its native spread once. Translation never applies to velocity.
inline constexpr bool IsAssaultAbility(unsigned profile){return profile==20829 || profile==30225;}
inline bool RedirectRifle(const Matrix4& socket,const Matrix4& muzzle,Vec4 velocity,Vec4& out,unsigned profile=0){
    if(!ValidRigid(socket)||!ValidRigid(muzzle))return false;
    const auto speed=[](Vec4 v){return std::sqrt(v.x*v.x+v.y*v.y+v.z*v.z);};
    const float v=speed(velocity);
    // Candidate range for fast infantry bolts. Retain native speed and spread.
    if(!(v>=(profile==30225?1.f:profile==20829?25.f:250.f) && v<=2500))return false;
    auto local=InverseRigid(socket);
    local.o={};
    auto relative=EffectPoint(local,velocity);
    if(relative.z<(profile==20829?.90f:.98f)*v)return false;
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
inline Vec4 MeshFlashPoint(const Matrix4& grip,Vec4 tip){
    // Same bone-6 anchor and X/Z reversal as the first-person shader.
    return EffectPoint(grip,{-tip.x,tip.y+.035f,-tip.z-.030f,1});
}
inline bool BoreCandidate(const WeaponRay& ray,Vec4 point,float& distance){
    const float x=point.x-ray.origin.x,y=point.y-ray.origin.y,z=point.z-ray.origin.z;
    const float along=x*ray.direction.x+y*ray.direction.y+z*ray.direction.z;
    if(!(along>=-.035f && along<=.32f && along>distance &&
          x*x+y*y+z*z-along*along<.045f*.045f))return false;
    distance=along;
    return true;
}
inline Vec4 FlashBase(const WeaponRay& ray,const Matrix4& grip,unsigned profile){
    auto base=ray.At(.010f);
    if(profile==16308){
        base.x+=.005f*grip.y.x;
        base.y+=.005f*grip.y.y;
        base.z+=.005f*grip.y.z;
    }
    return base;
}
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

    AdjustBore(out.muzzle,boreMm.load());
    const auto trim=boreTrim.load();
    if(trim && (trim>>32)==boreProfile.load()){
        AdjustBore(out.muzzle,int16_t(trim>>16));
        const float extension=.001f*int16_t(trim);
        out.muzzle.o.x+=extension*out.muzzle.z.x;
        out.muzzle.o.y+=extension*out.muzzle.z.y;
        out.muzzle.o.z+=extension*out.muzzle.z.z;
    }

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
