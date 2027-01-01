#include <ViewPairTrial.h>
#include <WeaponInput.h>
#include <QuestPointer.h>
#include <QuestGamepad.h>
#include <FrameCycle.h>
#include <Types.h>
#include <CameraAnchor.h>
#include <AimProjection.h>
#include <WeaponRay.h>
#include <WorldScale.h>
#include <limits>
#include <cmath>
#include <iostream>
#include <stdexcept>
void require(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
int main() {
    try {
        {
            BF2VR::ViewRecord source{};
            BF2VR::ViewPairTrial trial{};
            require(!trial.prepare(&source),"reject unconfigured viewport");
            uint16_t side=2160;
            std::memcpy(source.bytes+0xf1c,&side,2);
            std::memcpy(source.bytes+0xf1e,&side,2);
            require(trial.prepare(&source),"square single-view input");
            trial.views[1].bytes[0]=1;
            require(!source.bytes[0] && !trial.views[0].bytes[0],"independent input storage");
            for(auto i:{0x9e0,0xf00,0xf10,0xf18,0xf20}) {
                source.bytes[i]=1;
                require(!trial.prepare(&source),"reject nonstandard input");
                source.bytes[i]=0;
            }
            require(trial.distinct(0x1000,0x1450,0x1450,0x1000,0x1228) &&
                !trial.distinct(0x1000,0x1450,0x1450,0x1000,0x1000) &&
                !trial.distinct(0x1000,0x1450,0x1228,0x1000,0x1228),"two valid output slots");
        }
        {
            BF2VR::ThrowMotion motion;
            Vec4 speed{};
            for(int ms:{1,12,34,46,67,89,101,114,130}) {
                const float t=ms*.001f;
                motion.Record(ms*1000000LL,{.2f-2*t,1.3f+3*t,-4*t,1});
                motion.Record(ms*1000000LL,{0,0,0,1});
            }
            require(motion.Velocity(speed) && std::abs(speed.x+2)<.001f &&
                std::abs(speed.y-3)<.001f && std::abs(speed.z+4)<.001f,"throw slope at variable frame times");
            motion.Record(141000000,{3,0,0,1});
            require(!motion.Velocity(speed),"reject throw tracking jump");
            for(int ms:{200,216,232,248})motion.Record(ms*1000000LL,{.1f,1,0,1});
            require(motion.Velocity(speed) && std::abs(speed.x)<.001f,"stationary drop");
            motion.Record(400000000,{.1f,1,0,1});
            require(!motion.Velocity(speed),"reject stale throw");
        }
        {
            BF2VR::VentTap tap;
            auto sample=[&](int ms,float y,float x=0,float squeeze=1,bool enabled=true,float right=0){
                return tap.Update(enabled,squeeze,{x,y,0,1},{0,right,0,1},int64_t(ms)*1000000);
            };
            require(!sample(10,.25f) && !sample(40,.20f) && sample(70,.16f),"air tap vents");
            require(!sample(70,.16f) && !sample(100,.25f) && !sample(130,.16f),"no duplicate or bounce");
            require(!sample(900,.25f) && !sample(930,.16f,.12f),"off-axis miss");
            require(!sample(960,.25f) && !sample(990,.16f,0,.3f),"open palm ignored");
            require(!sample(1020,.25f) && !sample(1050,.20f,0,1,false) && !sample(1080,.16f),"lost tracking cancels");
            require(!sample(1110,.25f) && !sample(1140,.25f,0,1,true,.09f),"raising right hand alone ignored");
            require(!sample(1170,.25f) && !sample(1300,.16f),"stale frame ignored");
            require(!sample(1330,.25f) && !sample(1360,.181f) && !sample(1390,.176f),"slow placement ignored");
            require(!sample(1420,.25f) && sample(1450,.16f),"rearm after lifting");
            BF2VR::CoolingWindow cooling;
            for(auto ms:{2000,2100,2200})cooling.Shot(1,ms);
            require(cooling.Active(1,2400) && !sample(2400,.22f,.18f,.7f) &&
                !sample(2430,.17f,.14f,.7f) && sample(2460,.14f,.09f,.7f),"diagonal tap during burst VFX window");
        }
        {
            BF2VR::WeaponInput input;
            BF2VR::WeaponInput::Pose grip{0,0,0,0,0,0,1};
            require(input.Update(0,false,false,&grip),"initial tracking");
            require(!input.Update(100,true,false,&grip),"mouse takes control");
            grip.x=.005f;grip.qw=-1;
            require(!input.Update(500,false,false,&grip),"desk jitter ignored");
            grip.x=.05f;
            require(input.Update(600,false,false,&grip),"pickup");
            require(input.Update(5000,false,false,&grip),"steady aim");
            require(!input.Update(5100,true,false,nullptr),"missing grip");
            require(!input.Update(5500,false,false,&grip),"reacquire resting grip");
            require(input.Update(5600,false,true,&grip),"controller button");
        }
#ifdef BF2VR_DIAGNOSTICS
        {
            const auto wide=fromFOV(-1.26f,1.26f,.9163f,-.9163f);
            const auto left=fromFOV(-.94248f,.69813f,.76794f,-.95993f);
            const auto right=fromFOV(-.69813f,.94248f,.76794f,-.95993f);
            Matrix4 a{},b{};
            require(sourceTrial(wide,left,a) && sourceTrial(wide,right,b) &&
                a.x.x==b.x.x && a.x.x>wide.x.x*1.7f && a.y.y==wide.y.y &&
                a.z.w==wide.z.w && a.o.z==wide.o.z,"source trial preserves depth and vertical FOV");
            XrFovf f{};
            require(fovFromProjection(a,f) && f.angleLeft<-.94248f && f.angleRight>.94248f &&
                std::abs(f.angleUp-.9163f)<1e-5f,"trial covers both eyes");
            require(!sourceTrial(left,right,b) && !sourceTrial(fromFOV(-.89f,.89f,.48f,-.48f),left,b),"skip asymmetric or startup view");
        }
#endif
        for(bool leftFirst:{true,false}) {
            BF2VR::QuestTriggers triggers;
            auto tick=[&](int mask){return triggers.Update(true,mask&1?1.f:0.f,mask&2?1.f:0.f);};
            int first=leftFirst?1:2;
            auto startup=tick(3);
            require(!startup.aim && !startup.fire,"ignore held triggers at startup");
            tick(0);
            auto single=tick(first);
            require(single.aim==leftFirst && single.fire!=leftFirst,"immediate trigger press");
            auto both=tick(3);
            require(both.aim && both.fire,"independent triggers in either order");
            auto release=tick(0);
            require(!release.aim && !release.fire,"immediate release");
            both=tick(3);
            require(both.aim && both.fire,"simultaneous aim and fire");
            require(triggers.Update(true,.45f,.4f).fire,"trigger hysteresis");
            triggers.Update(false,0,0);
            require(!tick(3).fire,"no shot returning from F7");
            for(int i=0;i<5;++i)require(!tick(0).fire && tick(2).fire,"rapid fire taps");
        }
        BF2VR::QuestWalk walk;
        walk.Update(true,-.7f,.8f);require(walk.x==-1 && walk.y==1,"diagonal walking");
        walk.Update(true,-.28f,.12f);require(walk.x==-1 && !walk.y,"stick hysteresis");
        walk.Update(false,1,1);require(!walk.x && !walk.y,"release walk on focus loss");
        BF2VR::QuestAbilities ab;
        require(!ab.Update(true,false,false,0) && !ab.Update(true,true,false,1) &&
            ab.Update(true,true,true,50)==3 && !ab.Update(true,false,true,90),"middle ability only");
        require(!ab.Update(true,false,false,100) && !ab.Update(true,true,false,111) &&
            ab.Update(true,false,false,125)==1,"short left tap");
        require(!ab.Update(true,false,true,150) && ab.Update(true,false,true,230)==2 &&
            !ab.Update(true,false,true,350),"right hold only once");
        ab.Update(false,false,false,400);
        require(!ab.Update(true,true,true,430),"no ability on menu exit");
        BF2VR::FrameCycle cycle;
        for (int frame = 0; frame < 100; ++frame) {
            require(cycle.eye == 0 && !cycle.begun, "pair starts at left");
            cycle.begun = cycle.acquired = true;
            require(cycle.eye == 0, "left ownership before release");
            require(!cycle.ReleaseEye() && cycle.eye == 1 && cycle.begun && !cycle.acquired, "left release advances to right");
            cycle.acquired = true;
            require(cycle.eye == 1, "right ownership before release");
            require(cycle.ReleaseEye() && cycle.eye == 0 && !cycle.begun && !cycle.acquired, "right completes pair");
        }
        cycle.eye = 1; cycle.begun = cycle.acquired = true; cycle.Reset();
        require(cycle.eye == 0 && !cycle.begun && !cycle.acquired, "restart resets ownership");
        XrView view{XR_TYPE_VIEW}; view.pose.orientation.w = 1; view.pose.position = {1,2,3};
        auto matrix = fromOpenXR(view);
        require(matrix.x.x == 1 && matrix.y.y == 1 && matrix.z.z == 1 && matrix.o.w == 1, "identity rotation");
        require(matrix.o.x == 1 && matrix.o.y == 2 && matrix.o.z == 3, "position preserved");
        auto projection = fromFOV(-.7f,.7f,.7f,-.7f);
        require(std::isfinite(projection.x.x) && projection.x.x > 0 && projection.z.x == 0, "symmetric projection");
        // Native generator forward depth becomes reversed depth downstream.
        // Verify near/far behavior survives an asymmetric XR FOV replacement.
        Matrix4 native{};
        const float nearPlane = .06f, farPlane = 1000.f;
        native.x.x = .8f; native.y.y = 1.9f;
        native.z.z = -farPlane/(farPlane-nearPlane);
        native.o.z = -farPlane*nearPlane/(farPlane-nearPlane);
        native.z.w = -1.f;
        const float left=-.9f, right=.65f, up=.8f, down=-.7f;
        auto xr = fromFOV(left,right,up,down);
        auto adapted = withXrFov(native, xr);
        const auto square=fromFOV(-.9163f,.9163f,.9163f,-.9163f);
        for(float side:{-1.f,1.f}) {
            auto eye=xr;
            eye.z.x*=side;
            const auto off=eyeProjection(square,eye,true,true);
            XrFovf f{};
            require(fovFromProjection(off,f) && std::abs(f.angleUp-.9163f)<1.e-5f &&
                    std::abs(f.angleDown+.9163f)<1.e-5f && off.z.x==0 && off.z.y==0 &&
                    off.x.x==square.x.x && off.z.z==square.z.z && off.o.z==square.o.z,
                    "AA off retains centred 105 degree framing and depth for both eyes");
            for(auto other:{eyeProjection(square,eye,false,true),eyeProjection(square,eye,true,false)})
                require(other.z.x==eye.z.x && other.z.y==eye.z.y && other.x.x==eye.x.x &&
                        other.y.y==eye.y.y,"TAA and headset FOV fallback retain asymmetric projection");
        }
        require(adapted.z.z == native.z.z && adapted.o.z == native.o.z &&
                adapted.z.w == native.z.w && adapted.o.w == native.o.w,
                "XR FOV preserves native depth and homogeneous W");
        auto reversedDepth = [&](float distance) {
            float z = -distance;
            float clipZ = z*adapted.z.z + adapted.o.z;
            float clipW = z*adapted.z.w + adapted.o.w;
            return (clipW-clipZ)/clipW;
        };
        require(std::abs(reversedDepth(nearPlane)-1.f)<1e-5f &&
                std::abs(reversedDepth(farPlane))<1e-5f,
                "engine conversion maps near to one and far to zero");
        auto horizontal = [&](float angle) { return std::tan(angle)*adapted.x.x-adapted.z.x; };
        auto vertical = [&](float angle) { return std::tan(angle)*adapted.y.y-adapted.z.y; };
        require(std::abs(horizontal(left)+1.f)<1e-5f && std::abs(horizontal(right)-1.f)<1e-5f &&
                std::abs(vertical(down)+1.f)<1e-5f && std::abs(vertical(up)-1.f)<1e-5f,
                "asymmetric headset frustum boundaries map to clip edges");
        XrFovf recovered{};
        require(fovFromProjection(xr,recovered) && std::abs(recovered.angleLeft-left)<1e-5f &&
                std::abs(recovered.angleRight-right)<1e-5f && std::abs(recovered.angleUp-up)<1e-5f &&
                std::abs(recovered.angleDown-down)<1e-5f, "recover asymmetric FOV from projection");
        Matrix4 invalid{}; require(!fovFromProjection(invalid,recovered), "reject zero focal scales");
        auto pose=[](float yaw,float x,float y,float z) {
            XrView v{XR_TYPE_VIEW};v.pose.orientation={0,std::sin(yaw/2),0,std::cos(yaw/2)};
            v.pose.position={x,y,z};return fromOpenXR(v);
        };
        BF2VR::StartupLift lift,manual,expired;
        require(!lift.Sample(1,.75f,false),"desk reference");
        manual.Sample(1,.75f,true);manual.Cancel();
        expired.Sample(1,.75f,true);
        int corrections=0;
        for(int i=1;i<100;++i) {
            const double t=1+i*.05;
            const float y=i<15?.92f:i<20?1.5f:1.24f;
            if(lift.Sample(t,y,i>30)) {
                require(i>=46,"wait for stable tracked lift");
                ++corrections;
            }
            require(!manual.Sample(t,y,true) && !expired.Sample(t+121,y,true),"respect manual recenter and expiry");
        }
        require(corrections==1,"desk lift corrected exactly once");
        BF2VR::CameraAnchor anchor;
        const auto base=pose(1.5707963f,10,2,8), center=pose(.4f,1,1.7f,3);
        const auto eyeOffset=pose(0,-.032f,0,0);
        Matrix4 followed{};
        require(anchor.Apply(base,BF2VR::ComposeRigid(center,eyeOffset),center,followed), "native camera follow setup");
        require(BF2VR::SameRigid(followed,BF2VR::ComposeRigid(base,eyeOffset)),
                "initial headset height and orientation do not replace native camera");
        const auto relativeTurn=pose(.3f,.1f,0,0);
        const auto eyeNow=BF2VR::ComposeRigid(center,BF2VR::ComposeRigid(relativeTurn,eyeOffset));
        require(anchor.Apply(base,eyeNow,center,followed), "relative head turn");
        const auto expected=BF2VR::ComposeRigid(base,BF2VR::ComposeRigid(relativeTurn,eyeOffset));
        require(BF2VR::SameRigid(followed,expected), "head motion rotates and translates in native camera space");
        for(int i=0;i<20;++i) {
            auto candidate=followed;candidate.x.w=std::numeric_limits<float>::quiet_NaN();
            require(anchor.Apply(candidate,eyeNow,center,followed) && BF2VR::SameRigid(followed,expected),
                    "repeated camera callbacks and native padding do not compound head motion");
        }
        const auto turnedBase=pose(3.1415926f,15,4,-7);
        require(anchor.Apply(turnedBase,eyeNow,center,followed) &&
                BF2VR::SameRigid(followed,BF2VR::ComposeRigid(turnedBase,BF2VR::ComposeRigid(relativeTurn,eyeOffset))),
                "character turns and perspective camera-position changes are inherited");
        anchor.Recenter();
        const auto centerNow=BF2VR::ComposeRigid(center,relativeTurn);
        require(anchor.Apply(followed,eyeNow,centerNow,followed) &&
                BF2VR::SameRigid(followed,BF2VR::ComposeRigid(turnedBase,eyeOffset)),
                "recenter preserves native camera and eye separation");
        auto invalidCamera=turnedBase;invalidCamera.o.x=std::numeric_limits<float>::quiet_NaN();
        require(!anchor.Apply(invalidCamera,eyeNow,centerNow,followed), "invalid camera position rejected");
        BF2VR::CameraAnchor scaledAnchor; Matrix4 scaled{};
        require(scaledAnchor.Apply(base,BF2VR::ComposeRigid(center,eyeOffset),center,scaled), "scale reference setup");
        Matrix4 previewEye{};
        require(scaledAnchor.PreviewEye(eyeNow,center,previewEye,1.05f),"preview upcoming flash eye");
        auto localExpected=BF2VR::ComposeRigid(relativeTurn,eyeOffset);
        localExpected.o.x*=1.05f;localExpected.o.y*=1.05f;localExpected.o.z*=1.05f;
        require(scaledAnchor.Apply(scaled,eyeNow,center,scaled,1.05f) &&
                BF2VR::SameRigid(previewEye,scaled) && BF2VR::SameRigid(scaled,BF2VR::ComposeRigid(base,localExpected)),
                "world scale affects relative room motion and eye baseline, preserving native camera");
        require(scaledAnchor.Apply(scaled,eyeNow,center,scaled,1.f) && BF2VR::SameRigid(scaled,expected),
                "live scale reset restores original pose without accumulating offsets");
        require(BF2VR::ParseWorldUnitsPerMeter(" 1.05\n").has_value() && !BF2VR::ParseWorldUnitsPerMeter("1.05 junk") &&
                !BF2VR::ParseWorldUnitsPerMeter("nan") && !BF2VR::ParseWorldUnitsPerMeter("0") && !BF2VR::ParseWorldUnitsPerMeter("3"),
                "world scale config validation");

        XrView aimIdentity{XR_TYPE_VIEW};aimIdentity.pose.orientation.w=1;
        auto aimCamera=fromOpenXR(aimIdentity);auto aimEye=aimCamera;Vec2 aimNdc{};
        {
            const auto moved=BF2VR::OffsetEffect({2,3,4,7},{.5f,-.25f,1,10});
            require(moved.x==2.5f && moved.y==2.75f && moved.z==5 && moved.w==7,"effect preserves payload");
            for(unsigned mode=0;mode<=4;++mode){
                require(BF2VR::TrackShotEffect(mode,false)==(mode==1||mode==3),"bolt preview selection");
                require(BF2VR::TrackShotEffect(mode,true)==(mode==2||mode==3),"flash preview selection");
            }
            require(BF2VR::BoltPreviewParts(false,false)==3 && BF2VR::BoltPreviewParts(true,false)==1 &&
                    BF2VR::BoltPreviewParts(false,true)==2 && BF2VR::BoltPreviewParts(true,true)==0,
                    "independent visual paths");
            BF2VR::CoolingWindow burstWindow;
            burstWindow.Shot(1,100);burstWindow.Shot(1,300);
            require(!burstWindow.Active(1,500),"short burst");
            burstWindow.Shot(1,500);
            require(!burstWindow.Active(1,595) && burstWindow.Active(1,596) &&
                !burstWindow.Active(2,600) && !burstWindow.Active(1,3500),"burstWindow window and weapon");
            burstWindow.Shot(1,1100);
            require(!burstWindow.Active(1,1300),"burst reset");
            BF2VR::WeaponRay rifle{},heavy{},other{};
            auto tip=aimCamera;tip.o={0,.049f,.301f,1};
            float trail[4]{};
            BF2VR::WeaponRay moving{{0,0,-.5f,1},{0,0,-1,0}};
            require(BF2VR::NearTrail(moving,1,trail)&&trail[0]==0,"starting muzzle");
            moving.origin.x=.25f;
            require(BF2VR::NearTrail(moving,1,trail)&&trail[0]==.5f&&trail[2]<.25f,"trail follows current eye muzzle");
            moving.origin.z=.1f;
            require(!BF2VR::NearTrail(moving,1,trail),"no trail behind eye");
            auto longTip=tip;longTip.o={0,.05836f,.87877f,1};
            require(BF2VR::MakeWeaponRay(aimCamera,aimCamera,tip,rifle) &&
                std::abs(rifle.origin.z+.331f)<1e-5f && std::abs(rifle.origin.y-.084f)<1e-5f,"E-11 bore offset");
            require(BF2VR::MakeWeaponRay(aimCamera,aimCamera,longTip,heavy) && heavy.origin.z<rifle.origin.z-.5f,
                    "long barrel extends past E-11");
            require(!BF2VR::MakeWeaponRay(aimCamera,aimCamera,aimCamera,other) &&
                    !BF2VR::MakeWeaponRay(Matrix4{},aimCamera,tip,other),"unknown muzzle and invalid pose");
            auto side=aimCamera;side.x={0,0,1,0};side.z={-1,0,0,0};
            require(BF2VR::MakeWeaponRay(side,side,BF2VR::ComposeRigid(side,tip),other) && other.direction.x==1 &&
                    std::abs(other.origin.x-.331f)<1e-5f,"yaw rotates muzzle and aim together");
            BF2VR::WeaponPlacement placement{};
            auto target=side;target.o={3,4,5,1};
            Vec4 redirected{};
            require(BF2VR::RedirectRifle(tip,target,{3,4,700,7},redirected) &&
                std::abs(redirected.x+700)<.001f && redirected.y==4 && redirected.z==3 &&
                redirected.w==7,"shot preserves spread and speed independent of translation");
            require(BF2VR::BlasterColor("FX/Weapons/Muzzleflashes/Blaster/FX_Blaster_Muzz",true)==0 &&
                BF2VR::BlasterColor("FX/Weapons/Muzzleflashes/Blaster/FX_Blaster_Muzz_Red_Pistol",true)==0 &&
                BF2VR::BlasterColor("FX/Weapons/Muzzleflashes/Blaster/FX_Blaster_Muzz_Red_SniperRifle",true)==0 &&
                BF2VR::BlasterColor("FX/Weapons/Muzzleflashes/Blaster/FX_Blaster_Muzz_Red_Unknown",true)<0,"Imperial flash variants");

            BF2VR::boreProfile=35433;BF2VR::boreTrim=BF2VR::PackBore(35433,-10,30);
            BF2VR::WeaponRay trimmedRay{},stock{};
            require(BF2VR::MakeWeaponRay(aimCamera,aimCamera,tip,trimmedRay),"trimmed muzzle");
            BF2VR::boreProfile=30393;
            require(BF2VR::MakeWeaponRay(aimCamera,aimCamera,tip,stock) &&
                std::abs(trimmedRay.origin.y-stock.origin.y+.010f)<1e-5f &&
                std::abs(trimmedRay.origin.z-stock.origin.z+.030f)<1e-5f,"weapon trim isolation");
            BF2VR::boreTrim=0;BF2VR::boreProfile=0;

            require(BF2VR::LocalShotOrigin(30225,.16f,.001f) &&
                !BF2VR::LocalShotOrigin(20829,.16f,.001f) &&
                !BF2VR::LocalShotOrigin(30225,4.f,.001f),"dart socket gate");
            require(BF2VR::GadgetFlash(20829,"FX/Gadgets/Hunter/FX_Hunter_Muzz") &&
                BF2VR::GadgetFlash(30225,"FX/Gadgets/PingLauncher/FX_PingLauncher_Muzzle") &&
                !BF2VR::GadgetFlash(20829,"FX/Gadgets/PingLauncher/FX_PingLauncher_Muzzle") &&
                !BF2VR::GadgetFlash(26481,"FX/Gadgets/Hunter/FX_Hunter_Muzz"),"exact gadget flash gate");
            require(BF2VR::BlasterFlash("FX/Weapons/Muzzleflashes/Blaster/FX_ClusterShot_Muzz") &&
                BF2VR::BlasterFlash("FX/Weapons/Muzzleflashes/Blaster/FX_Blaster_Muzz_Red_DL18Mod") &&
                !BF2VR::BlasterFlash("FX/Weapons/Tracer/FX_Tracer_ClusterShot") &&
                !BF2VR::BlasterFlash("FX/Weapons/Muzzleflashes/Blaster/FX_Test_MuzzleOther"),"flash family gate");
            {
                BF2VR::WeaponRay visualRay{{0,0,0,1},{0,0,1,0}};
                Matrix4 tilted{};tilted.y={1,0,0,0};
                float best=-1;
                require(BF2VR::BoreCandidate(visualRay,{0,0,.02f,1},best) &&
                        BF2VR::BoreCandidate(visualRay,{0,.01f,.08f,1},best) &&
                        !BF2VR::BoreCandidate(visualRay,{0,.09f,.12f,1},best) &&
                        !BF2VR::BoreCandidate(visualRay,{0,0,.04f,1},best) &&
                        !BF2VR::BoreCandidate(visualRay,{0,0,.5f,1},best),"nearest axis and farthest barrel");
                Matrix4 gripTip{};gripTip.x.x=gripTip.y.y=gripTip.z.z=1;
                auto stockTip=BF2VR::MeshFlashPoint(gripTip,{0,.07f,.6074f,1});
                auto longTip=BF2VR::MeshFlashPoint(gripTip,{0,.07f,.6626f,1});
                require(std::abs(stockTip.z-longTip.z-.0552f)<.00001f &&
                    std::abs(stockTip.y-.105f)<.00001f,"A280 barrel tip in grip space");
                const auto flashBase=BF2VR::FlashBase(visualRay,tilted,16308);
                require(flashBase.x==.005f && flashBase.z==.010f &&
                        BF2VR::FlashBase(visualRay,tilted,10992).x==0 &&
                        visualRay.origin.z==0,"visual flash trim follows grip only");
                require(BF2VR::FlashExtension(16308,.087f)==.087f &&
                        BF2VR::FlashExtension(10992,.058f)==.058f &&
                        BF2VR::FlashExtension(10992,0)==0 &&
                        BF2VR::FlashExtension(25308,-.065f)==0,"variable barrel visual offsets");
                Matrix4 local{};local.z.y=-.99f;local.o.z=.086f;
                require(BF2VR::FlashSocketMatch(local),"forward attachment");
                local.o.z=-.156f;
                require(BF2VR::FlashSocketMatch(local),"rear attachment");
                local.o.x=.04f;
                require(!BF2VR::FlashSocketMatch(local),"lateral rejection");
                local.o.x=.0002f;local.o.y=-.0497f;local.o.z=.0578f;
                require(BF2VR::FlashSocketMatch(local),"low pistol emitter");
                local.o.x=.02f;
                require(!BF2VR::FlashSocketMatch(local),"off axis low emitter");
                local.o.x=0;local.o.y=0;local.o.z=.25f;
                require(!BF2VR::FlashSocketMatch(local),"distant rejection");
                local.o.z=0;local.z.y=0;
                require(!BF2VR::FlashSocketMatch(local),"orientation rejection");
            }
            for(float speed:{350.f,500.f,900.f,1400.f,2000.f})
                require(BF2VR::RedirectRifle(tip,target,{0,0,speed,5},redirected) &&
                    std::abs(redirected.x+speed)<.001f && redirected.w==5,"infantry projectile retains speed");
            require(BF2VR::BlasterColor("FX/Weapons/Muzzleflashes/Blaster/FX_Blaster_Muzz_Blue",true)==1 &&
                BF2VR::BlasterColor("FX/Weapons/BlasterBolts/FX_BlasterBolt_Pistol_Red",false)==0 &&
                BF2VR::BlasterColor("FX/Weapons/OverHeat/FX_OverHeat_Weapon_Generic",true)<0,"blaster effect families");
            require(BF2VR::RedirectRifle(tip,target,{0,0,50,0},redirected,30225) &&
                BF2VR::RedirectRifle(tip,target,{30,0,100,0},redirected,20829) &&
                !BF2VR::RedirectRifle(tip,target,{0,0,-50,0},redirected,30225),"ability projectile direction");
            require(!BF2VR::RedirectRifle(tip,target,{0,0,-700,0},redirected) &&
                !BF2VR::RedirectRifle(tip,target,{0,0,50,0},redirected) &&
                !BF2VR::RedirectRifle(tip,Matrix4{},{0,0,700,0},redirected),"reject unrelated shots");
            const auto fx=BF2VR::ComposeRigid(target,BF2VR::InverseRigid(tip));
            auto origin=BF2VR::EffectPoint(fx,tip.o);
            auto distant=tip.o;distant.z+=10;distant.w=7;
            auto endPoint=BF2VR::EffectPoint(fx,distant);
            require(std::abs(origin.x-3)<.001f && std::abs(origin.y-4)<.001f &&
                std::abs(origin.z-5)<.001f && std::abs(endPoint.x+7)<.001f &&
                std::abs(endPoint.z-5)<.001f && endPoint.w==7,"tracked bolt rotates about muzzle");
            auto rolled=aimCamera;rolled.x={0,1,0,0};rolled.y={-1,0,0,0};
            auto emitter=tip;emitter.o.w=7;
            auto hand=side;hand.o={1,2,3,1};
            require(BF2VR::FollowFlash(hand,tip,emitter)&&std::abs(emitter.o.x-.699f)<.0001f &&
                std::abs(emitter.o.y-2.049f)<.0001f && emitter.z.x==-1 && emitter.o.w==7,"moving flash follows grip");
            require(BF2VR::FollowFlash(hand,tip,emitter)&&std::abs(emitter.o.x-.699f)<.0001f &&
                !BF2VR::FollowFlash(Matrix4{},tip,emitter),"flash remains stable and rejects invalid pose");
            auto previousHand=hand;previousHand.o.x-=.02f;
            auto led=emitter.o;
            require(BF2VR::LeadFlash(previousHand,tip,.016f,.016f,led)&&
                std::abs(led.x-emitter.o.x-.02f)<.00001f && led.w==7,"flash advances independently of shot");
            require(!BF2VR::LeadFlash(hand,tip,.016f,.016f,emitter.o)&&
                !BF2VR::LeadFlash(previousHand,tip,0,.016f,emitter.o)&&
                !BF2VR::LeadFlash(aimCamera,tip,.016f,.016f,emitter.o),"reject stationary, repeated and discontinuous poses");
            auto adjusted=rolled;
            BF2VR::AdjustBore(adjusted,-10);
            require(std::abs(adjusted.o.x-rolled.o.x-.01f)<.00001f && adjusted.o.y==rolled.o.y &&
                adjusted.o.z==rolled.o.z && adjusted.z.z==rolled.z.z,"height follows barrel roll without changing angle");
            auto vent=aimCamera;vent.o={.02f,.03f,.10f,1};
            require(BF2VR::PlaceWeapon(rolled,side,BF2VR::ComposeRigid(side,longTip),placement),"rolled heavy");
            const auto socket=placement.Attach(side,BF2VR::ComposeRigid(side,vent));
            require(std::abs(socket.o.x+.065f)<1e-5f && std::abs(socket.o.y+.02f)<1e-5f &&
                    std::abs(socket.o.z+.13f)<1e-5f && socket.y.x==-1,"vent follows roll at its own socket");
            require(BF2VR::SameRigid(placement.muzzle,placement.Attach(side,BF2VR::ComposeRigid(side,longTip))),
                    "muzzle attachment agrees with barrel");
            auto eyeL=aimCamera,eyeR=aimCamera;eyeL.o.x=-.032f;eyeR.o.x=.032f;
            BF2VR::WeaponPlacement l{},r{};
            require(BF2VR::PlaceWeapon(BF2VR::ComposeRigid(BF2VR::InverseRigid(eyeL),rolled),aimCamera,tip,l) &&
                    BF2VR::PlaceWeapon(BF2VR::ComposeRigid(BF2VR::InverseRigid(eyeR),rolled),aimCamera,tip,r) &&
                    BF2VR::SameRigid(BF2VR::ComposeRigid(eyeL,l.muzzle),BF2VR::ComposeRigid(eyeR,r.muzzle)),
                    "both eyes recover one world muzzle");
            Matrix4 manual{},cooling{},disruption{},offsetVent{};
            require(l.EffectPose(12,eyeL,aimCamera,manual) && r.EffectPose(12,eyeR,aimCamera,cooling) &&
                    BF2VR::SameRigid(manual,cooling) && BF2VR::SameRigid(manual,BF2VR::ComposeRigid(eyeL,l.muzzle)),
                    "cooling effects use one world muzzle across eyes");
            require(l.EffectPose(6,eyeL,aimCamera,disruption) && BF2VR::SameRigid(disruption,BF2VR::ComposeRigid(eyeL,l.model)) &&
                    !BF2VR::SameRigid(disruption,manual),"weapon body effect stays off muzzle");
            require(l.EffectPose(12,eyeL,vent,offsetVent) && BF2VR::SameRigid(offsetVent,BF2VR::ComposeRigid(manual,vent)) &&
                    !l.EffectPose(13,eyeL,vent,manual) && !l.EffectPose(12,Matrix4{},vent,manual) &&
                    BF2VR::SameRigid(manual,cooling),"preserve dynamic offset and reject unsupported sockets");
            Vec2 left{},right{};rifle.origin.x=.032f;
            require(BF2VR::PreviewAim(rifle,1,left),"left barrel preview");
            rifle.origin.x=-.032f;
            require(BF2VR::PreviewAim(rifle,1,right) && left.x>0 && right.x==-left.x &&
                    right.y==left.y,"stereo barrel preview");
        }
        auto aimProjection=fromFOV(-.785398163f,.785398163f,.785398163f,-.785398163f);
        require(BF2VR::CharacterAimNdc(aimCamera,aimEye,aimProjection,aimNdc) && std::abs(aimNdc.x)<1e-5f && std::abs(aimNdc.y)<1e-5f,"neutral headset keeps native character aim centered");
        XrView headTurn{XR_TYPE_VIEW};headTurn.pose.orientation={0,std::sin(.175f),0,std::cos(.175f)};aimEye=fromOpenXR(headTurn);
        require(BF2VR::CharacterAimNdc(aimCamera,aimEye,aimProjection,aimNdc) && std::abs(aimNdc.x-std::tan(.35f))<1e-4f,"reticle moves opposite headset view while character aim remains fixed");
        auto zoomProjection=aimProjection;zoomProjection.x.x*=3.23195f;zoomProjection.y.y*=3.23195f;Vec2 zoomAim{};
        require(BF2VR::CharacterAimNdc(aimCamera,aimEye,zoomProjection,zoomAim) && std::abs(zoomAim.x/aimNdc.x-3.23195f)<1e-4f,"aim mapping uses current zoom projection instead of fixed FOV");
        auto aimParent=fromOpenXR(headTurn);auto turnedAimEye=BF2VR::ComposeRigid(aimParent,aimEye);Vec2 turnedAim{};
        require(BF2VR::CharacterAimNdc(aimParent,turnedAimEye,aimProjection,turnedAim) && std::abs(turnedAim.x-aimNdc.x)<1e-5f,"character turns preserve relative headset aim offset");
        float hudMapping[12]{};
        require(BF2VR::CharacterHudReprojection(aimCamera,aimEye,aimProjection,zoomProjection,hudMapping),"character-relative marker mapping accepts current zoom projection");
        const float mappedCenter=hudMapping[2]/hudMapping[10];
        require(std::abs(mappedCenter-zoomAim.x)<1e-4f,"world marker at native aim center agrees with zoomed reticle direction");
        require(BF2VR::CharacterHudReprojection(aimCamera,aimCamera,aimProjection,aimProjection,hudMapping) && std::abs(hudMapping[0]-1)<1e-5f && std::abs(hudMapping[5]-1)<1e-5f && std::abs(hudMapping[10]-1)<1e-5f,"neutral marker reprojection preserves screen coordinates");
        auto headsetLeft=aimProjection,headsetRight=aimProjection;
        headsetLeft.z.x=-.24f;headsetRight.z.x=.24f;
        Vec2 leftAim{},rightAim{};
        require(BF2VR::CharacterAimNdc(aimCamera,aimCamera,
                    BF2VR::HudImageProjection(aimProjection,headsetLeft,true),leftAim) &&
                BF2VR::CharacterAimNdc(aimCamera,aimCamera,
                    BF2VR::HudImageProjection(aimProjection,headsetRight,true),rightAim) &&
                std::abs(leftAim.x)<1e-5f && std::abs(rightAim.x)<1e-5f,
                "symmetric submission does not inherit opposite headset lens offsets");
        require(&BF2VR::HudImageProjection(aimProjection,headsetRight,false)==&headsetRight &&
                &BF2VR::HudImageProjection(Matrix4{},headsetRight,true)==&headsetRight,
                "headset projection is used for headset submission or invalid native FOV");
        auto badAim=aimCamera;badAim.x.x=std::numeric_limits<float>::quiet_NaN();
        require(!BF2VR::CharacterAimNdc(badAim,aimEye,aimProjection,aimNdc),"invalid camera cannot drive aim overlay");
        float q = std::sqrt(.5f);
        require(eulerFromQuat({0,0,q,q}).x > 1.5f && eulerFromQuat({0,0,-q,q}).x < -1.5f, "Euler singularity signs");
        auto offset = rotateAround({.25f,.2f,-1.f}, {}, 0);
        require(offset.x == .25f && offset.y == .2f && offset.z == -1.f, "relative HUD offset");
        using Pad=BF2VR::QuestGamepad;
    require(
                Pad::Axis(-.6f)==-.6f && Pad::Axis(std::numeric_limits<float>::quiet_NaN())==0.f,
                "Quest analog controls retain valid values and sanitize invalid input");
        BF2VR::QuestHold perspective;
        require(!perspective.Update(true,false) && perspective.Update(true,true) &&
                perspective.Update(true,true) && !perspective.Update(true,false),
                "perspective key stays down until the physical stick is released");
        require(perspective.Update(true,true) && !perspective.Update(false,true) &&
                !perspective.Update(true,true),"focus loss releases and disarms the perspective key");
        BF2VR::QuestPress pauseGrip;
        require(!pauseGrip.Update(true,true) && !pauseGrip.Update(true,false) &&
                pauseGrip.Update(true,true) && !pauseGrip.Update(true,true),
                "left grip pause emits one event per press");
        require(!pauseGrip.Update(false,true) && !pauseGrip.Update(true,true),
                "holding grip across focus changes cannot open the menu");
        BF2VR::MenuPointerOwner owner;
        const Vec4 still{0,0,1,0},jitter{.003f,0,1,0},turn{.06f,0,.9982f,0};
        require(!owner.Update(10,10,still,false,false,0) &&
                !owner.Update(10,10,jitter,false,false,20),"idle hand leaves mouse alone");
        require(owner.Update(10,10,turn,false,false,50),"deliberate controller wake");
        owner.Expect(25,30);
        require(owner.Update(25,30,turn,false,false,80),"ignore our own cursor warp");
        require(!owner.Update(25,30,turn,false,false,501),"idle timeout");
        require(owner.Update(25,30,turn,true,false,502),"fresh trigger wakes pointer");
        require(!owner.Update(26,30,turn,true,false,510),"mouse immediately wins during drag");
        require(!owner.Update(26,30,still,true,false,1250),"held trigger cannot steal cursor");
        require(!owner.Update(26,30,turn,false,true,1260) &&
                !owner.Update(26,30,still,false,false,1500),"mouse drag and grace period");
        require(owner.Update(26,30,turn,false,false,2000),"intentional motion resumes controller");
        owner.Reset();
        require(!owner.Update(26,30,turn,false,false,2010),"menu reopen starts without warping");
        BF2VR::QuestPointer pointer;
        auto sample=pointer.Update({0,0,1,0},true,.25f);
        require(sample && sample->x==.5f && sample->y==.5f && !sample->click,
                "opening the menu with the trigger held cannot click");
        sample=pointer.Update({-.4f,-.2f,.89f,0},false,.25f);
        require(sample && sample->x>.5f && sample->y<.5f && !sample->click,
                "controller aim moves the same screen cursor right and up");
        sample=pointer.Update({-.4f,-.2f,.89f,0},true,.25f);
        require(sample && sample->click,"trigger clicks once armed by release");
        pointer.Reset();
        sample=pointer.Update({0,0,1,0},true,.25f);
        require(sample && !sample->click,"tracking loss disarms a held trigger");
        BF2VR::QuestSprint sprint;
        sprint.Update(true,false,false,0);
        require(!sprint.Update(true,true,false,10) && !sprint.Update(true,false,true,30) &&
                sprint.Update(true,false,true,65) && sprint.Update(true,false,true,210),"sprint stays held past the old pulse");
        require(!sprint.Update(true,true,true,220) && !sprint.Update(true,true,true,300),"second click stops sprint");
        sprint.Update(true,false,false,310);
        sprint.Update(true,true,false,320);
        sprint.Update(true,false,true,630);
        require(!sprint.Update(true,false,true,700),"stale sprint expires");
        sprint.Update(true,true,false,800);
        sprint.Update(false,false,false,810);
        sprint.Update(true,true,true,820);
        require(!sprint.Update(true,true,true,880),"focus loss cancels pending sprint");
        sprint.Update(true,false,true,900);
        require(sprint.Update(true,true,true,920) && sprint.Update(true,false,true,3000) &&
                !sprint.Update(true,false,false,3100),"stick release ends sustained sprint");
        require(!sprint.Update(true,false,true,3200) && !sprint.Update(true,false,true,3300) &&
                sprint.Update(true,true,true,3400) && !sprint.Update(false,true,true,3500),
                "moving again requires a fresh click and focus loss releases Shift");
        BF2VR::QuestMouseLook filtered;
        for(int i=0;i<90;++i) {
            auto turn=filtered.Update(true,i<45?.9f:-.9f,.14f,.012f,1500.f);
            require(turn.y==0 && turn.x!=0,"minor vertical drift suppressed in both directions");
        }
        auto diagonal=filtered.Update(true,.65f,.65f,.02f,1500.f);
        require(diagonal.x>0 && diagonal.y<0,"intentional diagonal aiming retained");
        BF2VR::QuestMouseLook mouseLook;
        auto delta=mouseLook.Update(true,1.f,0.f,.01f,700.f);
        require(delta.x==7 && delta.y==0,"right stick X turns toward the stick");
        delta=mouseLook.Update(true,0.f,1.f,.01f,700.f);
        require(delta.x==0 && delta.y==-7,"upward stick movement looks up");
        require(mouseLook.Update(true,.1f,0.f,.03f,700.f).x==0 &&
                mouseLook.Update(false,1.f,0.f,.03f,700.f).x==0,
                "deadzone and focus loss suppress look input");
        require(mouseLook.Update(true,1.f,0.f,1.f,700.f).x<=25,
                "a stalled frame cannot create a large look jump");
        std::cout << "Core regression checks passed\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

