#include <VrOptions.h>
#ifdef BF2VR_DIAGNOSTICS
#include <RotationTrace.h>
#include <WeaponProbe.h>
#endif
#include <VisualOverrides.h>
#include <BF2Service.h>
#include <Runtime.h>
#include <fstream>
static bool recentered=false;
void BF2VR::BF2Service::ResetCameraAnchor(bool) {recentered=true;}
#include <MenuInput.h>
#include <SquareSource.h>
#include <Logging.h>
#include <DxgiProbe.h>
#include <safetyhook.hpp>
#include <iostream>
#include <stdexcept>
SafetyHookInline hook;
int callbacks = 0;
HRESULT Present(IDXGISwapChain* chain, UINT interval, UINT flags) {
    ++callbacks;
    return hook.unsafe_call<HRESULT>(chain, interval, flags);
}
namespace BF2VR { void Logging::Log(const std::string& text,int){std::cout<<text<<"\n";} }
IDXGISwapChain* resizeChain=nullptr;
WNDPROC nativeTestWindow=nullptr;LPARAM observedMouse=0;
LRESULT CALLBACK TestMenuWindow(HWND h,UINT message,WPARAM w,LPARAM l) {
    if(message==WM_SIZE && resizeChain) {
        resizeChain->ResizeBuffers(0,LOWORD(l),HIWORD(l),DXGI_FORMAT_UNKNOWN,0);
        return 0;
    }
    if(message==WM_MOUSEMOVE)observedMouse=l;
    return CallWindowProcW(nativeTestWindow,h,message,w,l);
}
SafetyHookInline drawAuditHook,indexedAuditHook,instancedAuditHook,indexedInstancedAuditHook;
SafetyHookInline resourceAuditHook;bool resourceArguments=false;
void TestResources(ID3D11DeviceContext* c,UINT first,UINT count,ID3D11ShaderResourceView* const* views) {resourceArguments=first==3 && count==1 && views && !views[0];resourceAuditHook.unsafe_call<void>(c,first,count,views);}
unsigned drawCalls=0;bool drawArguments=true;
void TestDraw(ID3D11DeviceContext* c,UINT n,UINT start) { ++drawCalls;drawArguments &= n==0 && start==7;drawAuditHook.unsafe_call<void>(c,n,start); }
void TestIndexed(ID3D11DeviceContext* c,UINT n,UINT start,INT base) { ++drawCalls;drawArguments &= n==0 && start==9 && base==-3;indexedAuditHook.unsafe_call<void>(c,n,start,base); }
void TestInstanced(ID3D11DeviceContext* c,UINT n,UINT instances,UINT start,UINT first) { ++drawCalls;drawArguments &= n==0 && instances==0 && start==5 && first==11;instancedAuditHook.unsafe_call<void>(c,n,instances,start,first); }
void TestIndexedInstanced(ID3D11DeviceContext* c,UINT n,UINT instances,UINT start,INT base,UINT first) { ++drawCalls;drawArguments &= n==0 && instances==0 && start==13 && base==-2 && first==17;indexedInstancedAuditHook.unsafe_call<void>(c,n,instances,start,base,first); }
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
int main() {
    try {
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        require(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
            D3D11_SDK_VERSION, &device, nullptr, nullptr)), "create software D3D11 device");
        BF2VR::DxgiProbe probe, live;
        require(SUCCEEDED(probe.Create(device.Get())), "capture real DXGI method");
        require(SUCCEEDED(live.Create(device.Get())), "create independent live swapchain");
        require(BF2VR::MatchesGameSwapchain(live.chain.Get(), device.Get(), live.window), "accept matching device and window");
        require(!BF2VR::MatchesGameSwapchain(live.chain.Get(), device.Get(), probe.window), "reject unrelated window");
        auto result = safetyhook::InlineHook::create(probe.PresentAddress(), reinterpret_cast<void*>(Present), safetyhook::InlineHook::StartDisabled);
        require(result.has_value(), "install real DXGI Present hook");
        hook = std::move(*result);
        require(hook.enable().has_value(), "enable after storing trampoline");
        for (int i = 0; i < 4; ++i) require(SUCCEEDED(live.chain->Present(0, DXGI_PRESENT_TEST)), "independent swapchain Present");
        require(callbacks == 4, "probe target intercepts real Present calls");
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;device->GetImmediateContext(&context);
        auto** methods=*reinterpret_cast<void***>(context.Get());
        auto install=[](SafetyHookInline& h,void* target,void* callback) {
            auto made=safetyhook::InlineHook::create(target,callback,safetyhook::InlineHook::StartDisabled);
            require(made.has_value(),"draw method hook creation");h=std::move(*made);
            require(h.enable().has_value(),"draw method hook enabled after storage");
        };
        install(drawAuditHook,methods[13],reinterpret_cast<void*>(TestDraw));
        install(indexedAuditHook,methods[12],reinterpret_cast<void*>(TestIndexed));
        install(instancedAuditHook,methods[21],reinterpret_cast<void*>(TestInstanced));
        install(indexedInstancedAuditHook,methods[20],reinterpret_cast<void*>(TestIndexedInstanced));
        install(resourceAuditHook,methods[8],reinterpret_cast<void*>(TestResources));
        ID3D11ShaderResourceView* emptyView=nullptr;context->PSSetShaderResources(3,1,&emptyView);
        require(resourceArguments,"PS resource hook preserves slot/count/resource-array calling convention");
        resourceAuditHook.reset();
        context->Draw(0,7);context->DrawIndexed(0,9,-3);
        context->DrawInstanced(0,0,5,11);context->DrawIndexedInstanced(0,0,13,-2,17);
        require(drawCalls==4 && drawArguments,"actual context methods preserve all draw call arguments");
        drawAuditHook.reset();indexedAuditHook.reset();instancedAuditHook.reset();indexedInstancedAuditHook.reset();
        nativeTestWindow=reinterpret_cast<WNDPROC>(GetWindowLongPtrW(probe.window,GWLP_WNDPROC));
        require(SetWindowLongPtrW(probe.window,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(TestMenuWindow))!=0,"install hidden test window handler");
        BF2VR::MenuInput::Initialize(probe.window);
        require(GetWindowLongPtrW(probe.window,GWLP_WNDPROC)!=reinterpret_cast<LONG_PTR>(TestMenuWindow),"native menu input window hook installed");
        BF2VR::SquareSource square;
        resizeChain=probe.chain.Get();
        auto verifySize=[&](unsigned side) {
            RECT bounds{};
            require(GetWindowRect(probe.window,&bounds) && bounds.left==(16-int(side))/2 &&
                bounds.top==(16-int(side))/2,"centred window and original position restored");
            Microsoft::WRL::ComPtr<ID3D11Texture2D> buffer;
            require(SUCCEEDED(resizeChain->GetBuffer(0,IID_PPV_ARGS(&buffer))),"DXGI square buffer");
            D3D11_TEXTURE2D_DESC desc{};buffer->GetDesc(&desc);
            RECT client{};
            require(desc.Width==side && desc.Height==side && GetClientRect(probe.window,&client) &&
                client.right==side && client.bottom==side,"client and DXGI sizes match");
        };
        require(!square.Request(probe.window,1),"reject exclusive mode");
        square.windowed=true;
        require(square.Request(probe.window,1),"request 2160");
        verifySize(2160);
        for(int i=0;i<4;++i)square.Observe(2160,2160,16,16);
        square.Tick(true,10);require(square.state==square.Waiting,"reject mismatched engine");
        for(int i=0;i<4;++i)square.Observe(2160,2160,2160,2160);
        square.Tick(true,20);require(square.state==square.Active,"confirmed square");
        square.Tick(false,30);verifySize(16);
        for(int i=0;i<4;++i)square.Observe(16,16,16,16);
        square.Tick(false,40);require(square.state==square.Idle,"verified restore");
        require(square.Request(probe.window,50),"repeat request");verifySize(2160);
        square.WatchExit();
        square.ObserveExit(2160,2160,S_OK,0);
        square.ObserveExit(16,16,S_OK,DXGI_PRESENT_TEST);
        require(!square.exitFrames,"ignore square and test presents on shutdown");
        square.Tick(true,5051);verifySize(16);
        square.ObserveExit(16,16,S_OK,0);
        square.ObserveExit(16,16,DXGI_STATUS_OCCLUDED,0);
        require(!square.exitFrames,"occlusion breaks desktop confirmation");
        for(int frame=0;frame<4;++frame) {
            DXGI_SWAP_CHAIN_DESC desc{};
            require(SUCCEEDED(resizeChain->GetDesc(&desc)),"restored chain description");
            square.ObserveExit(desc.BufferDesc.Width,desc.BufferDesc.Height,resizeChain->Present(0,0),0);
        }
        require(square.exitFrames==4,"native Present continues after restoration");
        require(square.state==square.Restoring,"timeout restores desktop");
        resizeChain=nullptr;
        const LPARAM originalMouse=MAKELPARAM(7,9);SendMessageW(probe.window,WM_MOUSEMOVE,0,originalMouse);
        require(observedMouse==originalMouse,"disabled menu mapping passes native mouse message unchanged");
        POINT cursor{0x7fffffff,0x7fffffff};
        require(GetCursorPos(&cursor) && cursor.x!=0x7fffffff && cursor.y!=0x7fffffff,"cursor hook preserves native BOOL and POINT output");
        WorldRenderSettings world{};
        world.aaDisocclusionFactor=.25f;
        world.localReflectionEnable=world.motionBlurEnable=true;
        BF2VR::PostEffects post{};
        constexpr int expectedEffects[]={0,1,1,0,1,1,0,0,1};
        for(int i=0;i<=BF2VR::Runtime::aaRow;++i)
            require(BF2VR::Runtime::effects[i]==expectedEffects[i] &&
                    BF2VR::Runtime::defaultEffect(i)==expectedEffects[i],"VR effect startup and reset values");
        require(BF2VR::Runtime::taaPercent==100,"TAA rejection 1.00");
        BF2VR::VrEffectDefaults visualDefaults;
        for(bool ray:{false,true})for(bool blur:{false,true}) {
            world.motionBlurEnable=blur;post.screenSpaceRaytrace=ray;
            visualDefaults.Update(&world,&post,true);
            visualDefaults.Update(&world,&post,true);
            require(!world.motionBlurEnable && !post.screenSpaceRaytrace && world.localReflectionEnable,"VR effects defaults");
            visualDefaults.Update(&world,&post,true,false,true);
            require(post.screenSpaceRaytrace==ray && !world.motionBlurEnable,"independent ray restore");
            visualDefaults.Update(&world,&post,true);
            visualDefaults.Update(&world,&post,false);
            require(post.screenSpaceRaytrace==ray && world.motionBlurEnable==blur,"restore original effects on shutdown");
        }
        BF2VR::TaaOverride taa;
        require(taa.Update(&world,true) && world.aaDisocclusionFactor==1.f &&
            world.localReflectionEnable && world.motionBlurEnable,"TAA only");
        taa.Update(&world,true);
        taa.Update(nullptr,false);
        taa.Update(&world,false);
        require(world.aaDisocclusionFactor==.25f,"restore original factor after repeated frames");
        taa.Update(&world,true);
        world.aaDisocclusionFactor=.5f;
        taa.Update(&world,false);
        require(world.aaDisocclusionFactor==.5f,"respect external setting change");
        using BF2VR::VrOptions;
        using BF2VR::Runtime;
        const auto dir=std::filesystem::temp_directory_path()/("bf2vr-settings-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
        require(std::filesystem::create_directory(dir),"isolated F7 settings");
#ifdef BF2VR_DIAGNOSTICS
        {
            BF2VR::RotationTrace trace;
            DXGI_SWAP_CHAIN_DESC desc{};
            auto path=dir/"rotation.csv";
            require(SUCCEEDED(live.chain->GetDesc(&desc)) && trace.Start(path),"rotation trace startup");
            trace.draws=12;
            auto row=trace.Begin(live.chain.Get(),desc,0,0,BF2VR::RotationTrace::Clock::now(),true,false);
            require(row.before.index==-1 && row.draws==12 && trace.draws==0,"legacy chain and draw counters");
            trace.BeforeCopy(row,device.Get(),context.Get());
            require(row.waitStatus==0 && !trace.event,"baseline skips GPU wait");
            trace.Finish(row,row.before,S_OK,15,true);
            require(!trace.active && std::filesystem::file_size(path)>0,"rotation trace completion");
            require(trace.Start(path,true),"wait trace starts");
            auto waited=trace.Begin(live.chain.Get(),desc,0,0,BF2VR::RotationTrace::Clock::now(),false,false);
            trace.BeforeCopy(waited,device.Get(),context.Get());
            require(waited.waitStatus==1 || waited.waitStatus==2,"GPU event completed or reached polling limit");
            trace.Finish(waited,waited.before,S_OK,20,true);
            require(!trace.waitEnabled && !trace.event && trace.Start(path) && !trace.waitEnabled,"wait expires after trace");
            trace.Stop();
            std::filesystem::remove(path);
        }
#endif
        VrOptions::Initialize(dir); Runtime::enabled=true;
        auto key=[](WPARAM k){return VrOptions::Key(WM_KEYDOWN,k,0);};
        require(!key('R') && !VrOptions::Update(),"closed overlay passes R through");
        require(key(VK_F7),"open overlay");
        Runtime::cameraFov=112.f;
        const char* names[]={"WorldUnitsPerMeter.txt","MenuScale.txt","HudScale.txt","TurnSpeed.txt","EnableHudAnchors.flag",nullptr,"HorizontalScale.txt"};
        const float defaults[]={1.075f,.375f,.4f,1500.f,1.f,105.f,1.05f};
        for(int row=0;row<7;++row) {
            if(names[row] && row!=4)std::ofstream(dir/names[row])<<"0";
            require(key('R') && key(VK_DOWN) && VrOptions::Update(),"reset targets row at key press");
            if(row==4)require(std::filesystem::exists(dir/names[row]),"anchors default on");
            else if(row==5)require(Runtime::cameraFov==defaults[row],"FOV reset");
            else {
                float saved=0;std::ifstream(dir/names[row])>>saved;
                require(saved==defaults[row],"stored F7 default");
            }
            if(row<5)require(Runtime::cameraFov==112.f,"other settings unchanged");
            require(VrOptions::Key(WM_KEYDOWN,'R',1LL<<30) && !VrOptions::Update(),"ignore R repeat");
        }
        require(key('R') && !VrOptions::Update() && !recentered,"R ignores recenter action");
        key(VK_RETURN);VrOptions::Update();require(recentered,"Enter still recenters");
#ifdef BF2VR_DIAGNOSTICS
        using Profiles=BF2VR::GripProfiles;
        require(Profiles::Read(6)==Profiles::Trim{0,-2,4} && Profiles::Read(7)[1]==-2 && Profiles::Read(7)[2]==-3 &&
                Profiles::Read(8)[2]==2 && Profiles::Read(9)[2]==4 && Profiles::Read(3)[2]==-2,
                "calibrated infantry grip defaults");
        BF2VR::WeaponProbe detector;
        detector.Observe(26481);detector.NextFrame();
        require(key(VK_TAB) && key(VK_RIGHT) && Profiles::Read(0)[0]==1,"weapon horizontal trim");
        key(VK_DOWN);key(VK_LEFT);VrOptions::Update();
        detector.Observe(35433);detector.NextFrame();
        require(Profiles::active==1 && Profiles::Read(1)==Profiles::Default(1),"new blaster independent");
        key(VK_RIGHT);VrOptions::Update();
        Profiles::Set(0,{});Profiles::Set(1,{});
        Profiles::Load(dir/L"WeaponOffsets.txt");
        require(Profiles::Read(0)[0]==1 && Profiles::Read(0)[1]==-1 && Profiles::Read(1)[1]==0 && Profiles::Read(1)[2]==-1,"saved weapon trims");
        detector.Observe(26481);detector.NextFrame();key('R');VrOptions::Update();
        require(Profiles::Read(0)[1]==0 && Profiles::Read(0)[0]==1,"reset one weapon axis");
        detector.NextFrame();key(VK_LEFT);require(Profiles::status==0,"no edits without weapon");
        std::filesystem::remove(dir/L"WeaponOffsets.txt");
        require(key(VK_TAB) && key(VK_LEFT) && !Runtime::effects[0],"unavailable effects ignored");
        Runtime::worldAvailable=true;Runtime::postAvailable=true;
        for(int i=0;i<8;++i) {
            require(Runtime::effects[i]==Runtime::defaultEffect(i),"effect startup");
            key(VK_LEFT);
            if(i==3)require(Runtime::taaPercent==75,"TAA step");
            else require(Runtime::effects[i]==1,"effect disabled");
            key(VK_RIGHT);
            require(!Runtime::effects[i],"restore game setting");
            key('R');
            require(Runtime::effects[i]==Runtime::defaultEffect(i) && Runtime::taaPercent==100,"restore effect");
            key(VK_DOWN);
        }
        BF2VR::AaOverride aa;
        world.postProcessAaMode=8;world.temporalAaJitterCount=8;
        const float rejection=world.aaDisocclusionFactor;
        Runtime::aaAvailable=aa.Update(&world,false);
        key(VK_LEFT);
        require(Runtime::effects[Runtime::aaRow] && aa.Update(&world,true) && world.postProcessAaMode==0,"AA off");
        aa.Update(&world,true);
        require(world.temporalAaJitterCount==8 && world.aaDisocclusionFactor==rejection,"AA isolated");
        key(VK_RIGHT);
        require(!Runtime::effects[Runtime::aaRow] && aa.Update(&world,false) && world.postProcessAaMode==8,"restore TAA");
        key('R');
        require(Runtime::effects[Runtime::aaRow],"reset AA to off");
        world.postProcessAaMode=3;aa.Update(&world,true);aa.Update(&world,false);
        require(world.postProcessAaMode==3,"restore non-TAA mode");
        world.postProcessAaMode=99;
        require(!aa.Update(&world,true) && world.postProcessAaMode==99,"unknown AA ignored");
        BF2VR::DisableEffect<bool> ray;
        bool enabled=true;
        ray.Update(enabled,true);ray.Update(enabled,true);require(!enabled,"disable ray tracing");
        ray.Update(enabled,false);require(enabled,"restore ray tracing");
        taa.Update(&world,true,.75f);taa.Update(&world,true,.25f);taa.Update(&world,false);
        require(world.aaDisocclusionFactor==.5f,"TAA slider retains game value");
        key(VK_TAB);
#else
        key(VK_TAB);
#endif
        require(VrOptions::HandPage(),"glove calibration page");
        key(VK_RIGHT);key(VK_DOWN);key(VK_LEFT);key('R');VrOptions::Update();
        {
            std::ifstream in(dir/L"LeftHandCalibration.txt");
            int x,y,z;
            require((in>>x>>y>>z) && x>-10 && y==0 && z==101,"hand trim saved and reset per axis");
        }
        key(VK_DOWN);key(VK_DOWN);key(VK_LEFT);
        key(VK_DOWN);key(VK_RIGHT);key(VK_DOWN);key(VK_RIGHT);VrOptions::Update();
        {
            std::ifstream in(dir/L"LeftHandCalibration.txt");
            int x,y,z,h,v,d;
            require((in>>x>>y>>z>>h>>v>>d) && x>-10 && h<1 && v>-19 && d>2,"hand translation axes");
        }
        std::filesystem::remove(dir/L"LeftHandCalibration.txt");
        key(VK_TAB);require(VrOptions::RightPage(),"empty right hand");
        key(VK_RIGHT);key(VK_TAB);key(VK_UP);key(VK_LEFT);VrOptions::Update();
        {
            std::ifstream empty(dir/L"RightHandCalibration.txt"),held(dir/L"RightGripCalibration.txt");
            int angle,x,y,z,h,v,d;
            require((empty>>angle) && angle>-10 && (held>>x>>y>>z>>h>>v>>d) &&
                x==0 && y==0 && z==0 && h==0 && v==0 && d<-56,"right hand profiles independent");
        }
        std::filesystem::remove(dir/L"RightHandCalibration.txt");
        std::filesystem::remove(dir/L"RightGripCalibration.txt");
        key(VK_TAB);require(!VrOptions::HandPage(),"return to options");
        key(VK_F7);require(!key('R'),"R released to gameplay");
        VrOptions::Shutdown();Runtime::enabled=false;
        for(auto name:names)if(name)std::filesystem::remove(dir/name);
        std::filesystem::remove(dir);
        BF2VR::MenuInput::Shutdown();
        require(GetWindowLongPtrW(probe.window,GWLP_WNDPROC)==reinterpret_cast<LONG_PTR>(TestMenuWindow),"menu shutdown restores previous window procedure");
        SetWindowLongPtrW(probe.window,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(nativeTestWindow));
        hook.reset();
        std::cout << "DXGI discovery, identity filtering and Present hook checks passed\n";
        return 0;
    } catch (const std::exception& error) { BF2VR::MenuInput::Shutdown();resourceAuditHook.reset();drawAuditHook.reset();indexedAuditHook.reset();instancedAuditHook.reset();indexedInstancedAuditHook.reset();hook.reset(); std::cerr << error.what() << '\n'; return 1; }
}
