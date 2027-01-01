#include <Logging.h>
#include <SceneComposite.h>
#include <PairCapture.h>
#include <LightingCapture.h>
#include <RendererHost.h>
#include <FrameBlitter.h>
#include <EyeReadback.h>
#ifdef BF2VR_DIAGNOSTICS
#include <EyeStripTrace.h>
#include <FlashTrace.h>
#include <FlashAnchor.h>
#endif
#include <DrawAudit.h>
#include <HudTransform.h>
#include <HudMenuGuard.h>
#include <MenuCoordinates.h>
#include <MenuShader.h>
#include <HudStartup.h>
#include <MarkerGeometryAudit.h>
#include <WeaponProbe.h>
#include <UiAnchorTransform.h>
#include <array>
#include <algorithm>
#include <vector>
#include <iostream>
#include <stdexcept>
namespace BF2VR { void Logging::Log(const std::string& message, int) { std::cout << message << "\n"; } }
using Microsoft::WRL::ComPtr;
void require(bool value, const char* text) { if (!value) throw std::runtime_error(text); }
int main() {
    try {
        D3D11_DEPTH_STENCIL_DESC depthState{};
        require(BF2VR::HudOverlayDepthIndependent(false,nullptr) &&
                BF2VR::HudOverlayDepthIndependent(true,&depthState),
                "HUD overlay accepts an attached but inactive depth view");
        depthState.DepthEnable=TRUE;
        require(!BF2VR::HudOverlayDepthIndependent(true,&depthState) &&
                !BF2VR::HudOverlayDepthIndependent(true,nullptr),
                "HUD overlay rejects active and default depth testing");
        depthState.DepthEnable=FALSE;depthState.StencilEnable=TRUE;
        require(!BF2VR::HudOverlayDepthIndependent(true,&depthState),
                "HUD overlay rejects active stencil testing");
        BF2VR::HudStartupSelection startup;
        require(startup.Choose(0,0,-1,-1)==-1 && startup.Choose(1,0,9,-1)==9 &&
                startup.Choose(2,1,10,9)==9 && startup.Choose(2,2,10,10)==-1 &&
                startup.Choose(2,0,10,-1)==-1,"late HUD target and ambiguous layouts");
        require(!BF2VR::HudStartupSelection::NeedsRediscovery(10,9,9) &&
                !BF2VR::HudStartupSelection::NeedsRediscovery(10,8,8) &&
                BF2VR::HudStartupSelection::NeedsRediscovery(10,7,9) &&
                BF2VR::HudStartupSelection::NeedsRediscovery(10,9,7),
                "HUD discovery tolerates short gaps and retries after producer or binding loss");
        require(BF2VR::HudStartupSelection::Matches(29,3440,1440,3440,1440), "native full-resolution sRGB HUD eligible");
        require(!BF2VR::HudStartupSelection::Matches(29,1720,720,3440,1440) &&
                !BF2VR::HudStartupSelection::Matches(28,3440,1440,3440,1440), "particle and final colour targets rejected");
        require(!startup.Confirm(10) && !startup.Confirm(10) && startup.Confirm(10), "startup requires three complete frames");
        require(!startup.Confirm(0) && !startup.Confirm(10) && !startup.Confirm(10), "ambiguous or missing UI resets confirmation");
        require(!startup.Confirm(20) && !startup.Confirm(20) && startup.Confirm(20), "replacement target must independently settle");
        for(double factor:{.25,.375,.4,.5,.75,1.0}) {
            const double nativeX=720,nativeY=610,width=3440,height=1440;
            BF2VR::MenuPoint display{width*.5+factor*(nativeX-width*.5),height*.5+factor*(nativeY-height*.5)};
            const auto source=BF2VR::MenuPointToNative(display,width,height,factor);
            require(source && std::abs(source->x-nativeX)<1e-6 && std::abs(source->y-nativeY)<1e-6,
                    "menu pointer inverse matches rendered button at every supported trial scale");
        }
        require(!BF2VR::MenuPointToNative({0,0},3440,1440,.5), "outside shrunken menu cannot activate native buttons");
        require(!BF2VR::MenuPointToNative({1,1},3440,1440,0), "invalid menu scale rejected");
        BF2VR::HudMenuGuard menu;
        require(!menu.Observe(false,true,false), "unknown background state bypasses HUD scaling");
        require(menu.Observe(true,true,false), "focused hidden gameplay cursor allows scaling");
        require(!menu.Observe(true,true,true), "visible menu cursor preserves native visuals and hit boxes");
        require(!menu.Observe(false,true,false), "another app cursor cannot re-enable paused UI scaling");
        require(!menu.Observe(true,false,false), "cursor query error bypasses scaling");
        require(menu.Observe(true,true,false), "return to gameplay re-enables HUD scaling");
        ComPtr<ID3D11Device> device; ComPtr<ID3D11DeviceContext> context;
        require(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
            &device, nullptr, &context)), "software D3D11 device");
        {
            using namespace BF2VR::NativeEye;
            Override setting{};
            float scale=1.f;
            auto ratio=TrialScale(2160,2160,2900,3104);
            require(ratio>1.43f && ratio<1.44f && !TrialScale(3440,1440,2900,3104) &&
                !TrialScale(1000,1000,2900,3104), "bounded square trial");
            require(setting.Step(&scale,scale,ratio) && scale==ratio &&
                setting.Step(&scale,scale,-1) && scale==1.f,"restore resolution");
            setting.Step(&scale,scale,ratio);
            scale=1.2f;
            require(!setting.Step(&scale,scale,-1) && scale==1.2f,"preserve external change");
            Pair pair{};
            require(SUCCEEDED(Allocate(device.Get(),96,112,pair)), "allocate separate eye targets");
            BF2VR::RendererHost host;
            BF2VR::EyeCopy args{pair[0].texture.Get(),DXGI_FORMAT_R8G8B8A8_UNORM,
                pair[1].output.Get(),96,112,false,0};
            auto folder=std::filesystem::current_path();
            require(host.Copy(args)==S_FALSE,"embedded fallback");
            for(int pass=0;pass<3;++pass) {
                require(host.Reload(folder,device.Get(),context.Get())==S_OK,"load renderer shadow");
                require(FAILED(host.Reload(folder/"nonexistent",device.Get(),context.Get())) &&
                    host.Copy(args)==S_OK,"failed replacement keeps working renderer");
            }
            host.Stop();
            require(host.Copy(args)==S_FALSE,"renderer stopped");
            auto left=pair[0].texture.Get();
            require(left!=pair[1].texture.Get(), "distinct eyes");
            require(FAILED(Allocate(device.Get(),0,112,pair)) && left==pair[0].texture.Get(), "failed resize preserves pair");
            Census c{};
            context->OMSetRenderTargets(1,pair[0].output.GetAddressOf(),nullptr);
            context->PSSetShaderResources(0,1,pair[1].input.GetAddressOf());
            for(int i=0;i<140;++i) c.Draw(context.Get(),3);
            auto& pass=c.passes[0];
            require(c.used==128 && pass.color.w==96 && pass.color.h==112 &&
                pass.inputs[0].id==2 && pass.color.id==1, "bounded pass sampling and resource identity");
            context->ClearState();
            require(SUCCEEDED(Allocate(device.Get(),64,64,pair)), "square desktop");
            D3D11_TEXTURE2D_DESC d{};
            pair[0].texture->GetDesc(&d);
            d.Width=d.Height=88;
            d.Format=DXGI_FORMAT_R10G10B10A2_TYPELESS;
            d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            ComPtr<ID3D11Texture2D> scene;
            ComPtr<ID3D11ShaderResourceView> view;
            D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Format=DXGI_FORMAT_R10G10B10A2_UNORM;
            srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
            srv.Texture2D.MipLevels=1;
            require(SUCCEEDED(device->CreateTexture2D(&d,nullptr,&scene)) &&
                SUCCEEDED(device->CreateShaderResourceView(scene.Get(),&srv,&view)), "scene input");
            context->OMSetRenderTargets(1,pair[0].output.GetAddressOf(),nullptr);
            context->PSSetShaderResources(0,1,view.GetAddressOf());
            context->PSSetShaderResources(1,1,pair[1].input.GetAddressOf());
            D3D11_VIEWPORT vp{0,0,64,64,0,1};
            context->RSSetViewports(1,&vp);
            Composite trialOutput{};
            bool redirected=false;
            trialOutput.Replay(context.Get(),7,1,[&]{
                ComPtr<ID3D11RenderTargetView> bound;
                context->OMGetRenderTargets(1,&bound,nullptr);
                redirected=bound.Get()==trialOutput.target.output.Get();
            });
            ComPtr<ID3D11RenderTargetView> restored;
            context->OMGetRenderTargets(1,&restored,nullptr);
            UINT n=1;
            context->RSGetViewports(&n,&vp);
            require(redirected && trialOutput.side==88 && trialOutput.Matches(7,1) &&
                !trialOutput.Matches(8,1) && !trialOutput.Matches(7,0) &&
                restored.Get()==pair[0].output.Get() && vp.Width==64,"fresh eye and desktop restoration");
            using namespace BF2VR::PairCapture;
            require(Classify(DXGI_FORMAT_R10G10B10A2_TYPELESS,DXGI_FORMAT_R11G11B10_FLOAT,true,3)==Stage::Lighting &&
                Classify(DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R10G10B10A2_UNORM,false,6)==Stage::ToneMap &&
                Classify(DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT,false,6)==Stage::Ignore,
                "distinguish scene passes from bloom pyramid");
            BF2VR::PairCapture::Trace probe{};
            BF2VR::PairCapture::trigger=123;
            probe.Draw(context.Get());
            require(!probe.used,"skip wrong scene size");
            d.Width=d.Height=2160;
            d.BindFlags|=D3D11_BIND_RENDER_TARGET;
            ComPtr<ID3D11Texture2D> large;
            ComPtr<ID3D11ShaderResourceView> input;
            ComPtr<ID3D11RenderTargetView> clear;
            D3D11_RENDER_TARGET_VIEW_DESC rt{};
            rt.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;
            rt.Format=srv.Format;
            require(SUCCEEDED(device->CreateTexture2D(&d,nullptr,&large)) &&
                SUCCEEDED(device->CreateShaderResourceView(large.Get(),&srv,&input)) &&
                SUCCEEDED(device->CreateRenderTargetView(large.Get(),&rt,&clear)),"paired scene fixture");
            for(int j=0;j<2;++j) {
                float rgba[4]={float(j),0,0,1};
                context->ClearRenderTargetView(clear.Get(),rgba);
                context->PSSetShaderResources(0,1,input.GetAddressOf());
                probe.Draw(context.Get());
            }
            require(probe.used==2 && probe.samples[0].resource==probe.samples[1].resource,"reused texture");
            for(int j=0;j<2;++j) {
                auto* staging=probe.samples[j].staging.Get();
                D3D11_MAPPED_SUBRESOURCE mapped{};
                require(SUCCEEDED(context->Map(staging,0,D3D11_MAP_READ,0,&mapped)),"read pair sample");
                for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x)
                    require((reinterpret_cast<unsigned*>(static_cast<unsigned char*>(mapped.pData)+mapped.RowPitch*y)[x]&1023u)==unsigned(j)*1023u,"preserved earlier draw");
                context->Unmap(staging,0);
            }
            for(int n=0;n<10;++n)probe.Present(context.Get());
            require(!probe.frame && !probe.used,"bounded trace releases resources");
            namespace LC=BF2VR::LightingCapture;
            LC::Pair capture;
            LC::pixels.resize(4*LC::imagePixels);
            LC::enabled=true;
            d.Format=DXGI_FORMAT_R11G11B10_FLOAT;
            d.MipLevels=3;
            ComPtr<ID3D11Texture2D> hdr;
            ComPtr<ID3D11RenderTargetView> hdrView;
            require(SUCCEEDED(device->CreateTexture2D(&d,nullptr,&hdr)) &&
                SUCCEEDED(device->CreateRenderTargetView(hdr.Get(),nullptr,&hdrView)),"HDR output");
            context->OMSetRenderTargets(1,hdrView.GetAddressOf(),nullptr);
            capture.AfterDraw(context.Get(),123,0);
            capture.Present(context.Get(),0);
            require(!capture.sealed && !capture.count,"reject isolated output");
            for(int j=0;j<2;++j) {
                float rgba[4]={float(j),0,0,1};
                if(j==1) {
                    capture.Boundary(context.Get(),false,123,1,hdrView.Get(),true);
                    require(capture.switches==1,"first target transition");
                    for(int t=1;t<12;++t)capture.Boundary(context.Get(),false,123,1,hdrView.Get(),true);
                    const float intermediate[4]={.5f,0,0,1};
                    context->ClearRenderTargetView(hdrView.Get(),intermediate);
                    capture.Boundary(context.Get(),false,123,1,pair[0].output.Get());
                    require(capture.switches==12,"ignore unrelated clear");
                    capture.Boundary(context.Get(),false,123,1,hdrView.Get(),true);
                    require(capture.switches==13 && !capture.capped,"retain late first-eye pass");
                    const float black[4]={};
                    context->ClearRenderTargetView(hdrView.Get(),black);
                    capture.Boundary(context.Get(),false,123,1);
                }
                context->ClearRenderTargetView(hdrView.Get(),rgba);
                capture.AfterDraw(context.Get(),123,1);
            }
            context->OMSetRenderTargets(0,nullptr,nullptr);
            ComPtr<ID3D11ShaderResourceView> toneInput;
            require(SUCCEEDED(device->CreateShaderResourceView(hdr.Get(),nullptr,&toneInput)),"tone input");
            context->PSSetShaderResources(0,1,toneInput.GetAddressOf());
            capture.Boundary(context.Get(),true,123,1);
            capture.Present(context.Get(),1);
            context->Flush();
            for(int i=0;i<45 && !LC::ready;++i) {
                Sleep(5);
                capture.Present(context.Get(),2+i);
            }
            require(LC::ready && LC::pixels[2160*2160-1]==0 && LC::pixels[2160*2160]==960 &&
                LC::lateSaved && LC::pixels[2*LC::imagePixels]==896 && LC::pixels.back()==960,"same-target HDR draws preserved independently");
            LC::ready=false;
            context->ClearState();
            LC::ExposureGate gate;
            ComPtr<ID3D11Texture2D> second;
            ComPtr<ID3D11RenderTargetView> secondView;
            require(SUCCEEDED(device->CreateTexture2D(&d,nullptr,&second)) &&
                    SUCCEEDED(device->CreateRenderTargetView(second.Get(),nullptr,&secondView)),"second exposure fixture");
            const float dim[4]={.25f,.25f,.25f,1}, bright[4]={1,1,1,1};
            context->ClearRenderTargetView(hdrView.Get(),dim);
            context->ClearRenderTargetView(secondView.Get(),bright);
            for(int i=0;i<45 && gate.ratio==0;++i) {
                require(!gate.Check(context.Get(),hdr.Get(),second.Get()),"reject unmatched exposure");
                context->Flush();Sleep(5);
            }
            require(gate.ratio==4,"measure HDR imbalance");
            context->ClearRenderTargetView(secondView.Get(),dim);
            for(int i=0;i<45 && !gate.ready;++i) {
                gate.Check(context.Get(),hdr.Get(),second.Get());context->Flush();Sleep(5);
            }
            require(gate.ready && gate.ratio==1,"balanced eyes start immediately");
        }
#ifdef BF2VR_DIAGNOSTICS
        {
            namespace FT=BF2VR::FlashTrace;
            FT::MotionGate gate;
            require(!gate.moving(1,100,0,0,0) && !gate.moving(1,190,.01f,0,0) &&
                    gate.moving(1,280,.15f,0,0) && !gate.moving(1,900,.3f,0,0) &&
                    !gate.moving(2,980,.5f,0,0),"moving burst capture gate");
            const UINT values[]={6,28,0,3,6,42,12,4};
            D3D11_BUFFER_DESC desc{};desc.ByteWidth=sizeof(values);desc.MiscFlags=D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
            D3D11_SUBRESOURCE_DATA data{};data.pSysMem=values;
            ComPtr<ID3D11Buffer> buf;
            require(SUCCEEDED(device->CreateBuffer(&desc,&data,&buf)),"indirect argument fixture");
            FT::frame=10;
            for(UINT off:{0u,16u,20u,3u})FT::CaptureArgs(context.Get(),buf.Get(),off);
            require(FT::captured==2 && FT::ReadArgs(context.Get(),0) && FT::records[0].instances==28 &&
                FT::records[1].instances==42 && FT::records[1].instanceStart==4,"two GPU argument ranges and bounds");
            unsigned fixture[41*64]{};fixture[64]=42;fixture[41*64-1]=73;
            desc={};desc.ByteWidth=sizeof(fixture);desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
            data.pSysMem=fixture;buf.Reset();
            require(SUCCEEDED(device->CreateBuffer(&desc,&data,&buf)),"flash fixture");
            FT::Row row{10,2,240,1,6};row.stride=64;row.offset=256;
            FT::CaptureVertices(context.Get(),buf.Get(),row);
            row.start=12;row.offset=512;
            FT::CaptureVertices(context.Get(),buf.Get(),row);
            require(FT::num==1 && FT::ReadVertices(context.Get(),0) && FT::bytes[0][0]==42 &&
                FT::bytes[0][160*64-4]==73,"flash vertex offset and bounds");
            row.stride=96;row.offset=256;row.count=156;
            FT::num=0;
            FT::CaptureVertices(context.Get(),buf.Get(),row);
            row.count=162;
            FT::CaptureVertices(context.Get(),buf.Get(),row);
            require(FT::num==1 && FT::ReadVertices(context.Get(),0) && FT::bytes[0][0]==42,
                    "96-byte particle stream independent offset and bounds");
            row.stride=64;
            BF2VR::FlashAnchor anchor;
            require(anchor.Initialize(device.Get(),context.Get()),"flash shader");
            // Replay both aligned and independently based particle buffers.
            for(unsigned start:{6u,786u,480u,660u})
            for(unsigned n:{136u,160u}){
                for(unsigned i=0;i<n;++i){
                    auto* v=fixture+64+i*16;
                    v[0]=0;v[12]=i<80?0x5d6469f8:i<120?0x65dc71ea:i<132?0x622d6df8:i<136?0x51085c38:0x71df7e21;
                    v[15]=0x38003c00;
                    {
                        bool center=i>=132 && i<136;
                        if(start==480)v[12]=0x12345678;v[13]=center?0x38000000:0x3c000000;
                        v[15]=center?0x38003c00:0x3c00;
                    }
                }
                context->UpdateSubresource(buf.Get(),0,nullptr,fixture,0,0);
                auto* source=buf.Get();UINT stride=64,offset=256;
                context->IASetVertexBuffers(0,1,&source,&stride,&offset);
                auto check=[&]{
                    ComPtr<ID3D11Buffer> moved;UINT s{},o{};
                    context->IAGetVertexBuffers(0,1,&moved,&s,&o);
                    FT::num=0;row.start=start;row.offset=0;row.count=n/4*6;
                    FT::Corrected(context.Get(),row.count);
                    require(FT::num==1 && FT::draws[0].texture==~uintptr_t{},"corrected draw capture");
                    require(o==0 && FT::num==1 && FT::ReadVertices(context.Get(),0) &&
                        FT::bytes[0][3]==0x3e && FT::bytes[0][(n-1)*64+3]==0x3e,"flash translation");
                };
                require(anchor.Run(n/4*6,start,.25f,0,0,check),"flash draw");
                ComPtr<ID3D11Buffer> restored;
                context->IAGetVertexBuffers(0,1,&restored,&stride,&offset);
                require(restored.Get()==source && offset==256,"flash restore");
            }
            require(!BF2VR::FlashAnchor::Matches(60),"ignore distant impact");
            for(unsigned count:{60u,66u,72u,84u,90u})
                require(BF2VR::FlashAnchor::Matches(count,true) && !BF2VR::FlashAnchor::Matches(count),"cluster spark sizes");
            unsigned heavy[212*16]{};
            for(unsigned i=0;i<212;i++){
                heavy[i*16+12]=i<152?0x495a5780:0x38e538e5;
                heavy[i*16+13]=0x3c000000;heavy[i*16+15]=i<152?0x3c00:0x3a723c00;
                if(i>=196)heavy[i*16]=0x40000000;
            }
            ComPtr<ID3D11Buffer> heavyBuffer;
            desc.ByteWidth=sizeof(heavy);data.pSysMem=heavy;
            require(SUCCEEDED(device->CreateBuffer(&desc,&data,&heavyBuffer)),"heavy fixture");
            auto* hv=heavyBuffer.Get();UINT hs=64,ho=0;
            context->IASetVertexBuffers(0,1,&hv,&hs,&ho);
            for(unsigned count:{264u,282u,294u,318u}){
                auto checkHeavy=[&]{
                    ComPtr<ID3D11Buffer> moved;UINT s{},o{};
                    context->IAGetVertexBuffers(0,1,&moved,&s,&o);
                    FT::num=0;row.start=0;row.offset=0;row.count=count;
                    FT::CaptureVertices(context.Get(),moved.Get(),row);
                    require(FT::num==1 && FT::ReadVertices(context.Get(),0) &&
                        FT::bytes[0][151*64+3]==0x3e && (count!=318 || FT::bytes[0][211*64+3]==0x40),"heavy core and separate smoke");
                };
                require(anchor.Run(count,0,.25f,0,0,checkHeavy),"heavy draw");
            }
            for(unsigned profile:{30393u,25308u}){
                const bool green=profile==25308;
                const unsigned core=green?152:132;
                for(unsigned n:{core+4,core+12,core+32}){
                    for(unsigned i=0;i<n;i++){
                        auto* v=heavy+16*i;
                        v[0]=v[1]=0;
                        v[12]=i<core?(green?0x6e00654a:0x5d6469f8):
                            i<core+4?(green?0x5c3e54f4:0x51085c38):0x25722572;
                        v[13]=i<core?0x3c000000:0x38000000;
                        v[15]=i<core?0x3c00:0x38003c00;
                        if(i>=core+4)v[1]=0x3f000000;
                    }
                    context->UpdateSubresource(heavyBuffer.Get(),0,nullptr,heavy,0,0);
                    auto checkSniper=[&]{
                        ComPtr<ID3D11Buffer> moved;UINT stride{},offset{};
                        context->IAGetVertexBuffers(0,1,&moved,&stride,&offset);
                        row.start=0;row.offset=0;row.count=n/4*6;FT::num=0;
                        FT::CaptureVertices(context.Get(),moved.Get(),row);
                        require(FT::num==1 && FT::ReadVertices(context.Get(),0),"specialist readback");
                        for(unsigned j=0;j<n;++j)
                            require(FT::bytes[0][64*j+3]==(j<core+4?0x3e:0),"separate specialist flash from shared effects");
                    };
                    require(anchor.Run(n/4*6,0,.25f,0,0,checkSniper),"specialist draw");
                }
            }
            // A displaced plume must stay attached by its base, even when
            // no particles remain within 5 cm of the original spawn.
            for(unsigned j=0;j<84;j++){
                auto* v=heavy+j*16;
                v[0]=j<40?0x3e000000:j<80?0x3e800000:0x3ec00000;
                v[1]=v[2]=0;v[13]=j<80?0x3c000000:0x38000000;
                v[15]=j<80?0x3c00:0x38003c00;
            }
            context->UpdateSubresource(heavyBuffer.Get(),0,nullptr,heavy,0,0);
            auto checkJet=[&]{
                FT::num=0;FT::Corrected(context.Get(),126);
                require(FT::num==1 && FT::ReadVertices(context.Get(),0),"jet readback");
                float base{},tip{};
                memcpy(&base,FT::bytes[0],4);memcpy(&tip,FT::bytes[0]+80*64,4);
                require(base==.25f && tip==.5f,"moving jet anchored at base");
            };
            require(anchor.Run(126,0,.25f,0,0,checkJet),"moving jet draw");
            float endpoint[]={.45f,0,0},spawn[]={0,0,0};
            for(unsigned j=0;j<4;j++){
                auto* v=heavy+16*j;
                v[0]=0x3e000000;v[12]=v[13]=0x3c003c00;
            }
            context->UpdateSubresource(heavyBuffer.Get(),0,nullptr,heavy,0,0);
            spawn[0]=-.30f; // ring is 42.5 cm from spawn on the last visible frame
            for(bool special:{false,true}){
                auto checkSprite=[&]{
                    FT::num=0;FT::Corrected(context.Get(),6);
                    require(FT::num==1 && FT::ReadVertices(context.Get(),0),"sprite readback");
                    float x{};memcpy(&x,FT::bytes[0],4);
                    require(std::abs(x-(special?.45f:.125f))<.0001f,"cluster sprite isolation");
                };
                require(anchor.Run(6,0,.25f,0,0,checkSprite,nullptr,spawn,special?endpoint:nullptr),"sprite draw");
            }
            // Exercise both companion layers with the luminous core intact.
            for(unsigned mode:{1u,2u,3u}){
                unsigned plume[88*16]{};
                for(unsigned j=0;j<88;j++){
                    auto* v=plume+j*16;
                    v[13]=j<80?0x3c000000:0x38000000;
                    v[15]=j<80?0x3c00:j<84?0x3a723c00:0x38003c00;
                    if(j>=80)v[1]=j<84?0x3d000000:0x3d800000;
                    if(j>=84)v[2]=(j%2)?0xbc800000:0x3c800000;
                }
                D3D11_BOX range{0,0,0,sizeof(plume),1,1};
                context->UpdateSubresource(heavyBuffer.Get(),0,&range,plume,0,0);
                float zero[3]{};
                auto checkLayer=[&]{
                    FT::num=0;FT::Corrected(context.Get(),132);
                    require(FT::num==1 && FT::ReadVertices(context.Get(),0),"companion readback");
                    for(unsigned j:{0u,80u,84u}){
                        float y{};memcpy(&y,FT::bytes[0]+64*j+4,4);
                        if(j==84){
                            float z{};memcpy(&z,FT::bytes[0]+64*j+8,4);
                            require(z==(mode>=2?0.f:.015625f),"centre sprite width");
                        }
                        bool hidden=(mode==1 && j==80)||(mode==2 && j==84)||(mode==3 && j>=80);
                        require(y==(hidden?0.f:j==0?-.0625f:j==80?-.03125f:0.f),"isolate cluster companion");
                    }
                };
                require(anchor.Run(132,0,.25f,0,0,checkLayer,nullptr,zero,endpoint,false,endpoint,mode),"cluster companion draw");
            }
            auto hiddenRing=[&]{
                FT::num=0;FT::Corrected(context.Get(),6);
                require(FT::num==1 && FT::ReadVertices(context.Get(),0),"hidden ring readback");
                for(unsigned j=1;j<4;j++)require(!memcmp(FT::bytes[0],FT::bytes[0]+64*j,12),"ring collapsed");
            };
            heavy[0]=0x3e800000;
            context->UpdateSubresource(heavyBuffer.Get(),0,nullptr,heavy,0,0);
            require(anchor.Run(6,0,.25f,0,0,hiddenRing,nullptr,spawn,endpoint,true),"ring probe");
            for(unsigned j=0;j<4;j++){
                memcpy(heavy+16*(4+j),heavy+16*j,64);
                heavy[16*j]=0x40000000;
            }
            context->UpdateSubresource(heavyBuffer.Get(),0,nullptr,heavy,0,0);
            auto mixedRings=[&]{
                FT::num=0;FT::Corrected(context.Get(),12);
                require(FT::num==1 && FT::ReadVertices(context.Get(),0),"mixed ring readback");
                require(!memcmp(FT::bytes[0],heavy,256),"distant ring preserved");
                for(unsigned j=5;j<8;j++)require(!memcmp(FT::bytes[0]+256,FT::bytes[0]+64*j,12),"second local ring collapsed");
            };
            require(anchor.Run(12,0,.25f,0,0,mixedRings,nullptr,spawn,endpoint,true),"batched ring probe");
            // Replay the five-quad tail without any luminous core.
            for(unsigned stride:{64u,96u}){
                unsigned tail[20*24]{};
                for(unsigned j=0;j<20;++j){
                    auto* v=tail+j*(stride/4);
                    v[0]=j<4?0x40000000:0;
                    v[1]=j%2?0x3e000000:0xbe000000;
                    v[12]=0x3c003c00;v[13]=0x32353c00;
                    v[15]=j<16?0x3a723c00:0x38003c00;
                }
                D3D11_BOX box{0,0,0,sizeof(tail),1,1};
                context->UpdateSubresource(heavyBuffer.Get(),0,&box,tail,0,0);
                context->IASetVertexBuffers(0,1,&hv,&stride,&ho);
                auto readTail=[&]{
                    FT::num=0;FT::Corrected(context.Get(),30);
                    require(FT::num==1 && FT::ReadVertices(context.Get(),0),"late companion readback");
                    for(unsigned j=0;j<20;++j){
                        float y{};memcpy(&y,FT::bytes[0]+j*stride+4,4);
                        require(y==((j>=4 && j<16)?0.f:(j%2?.125f:-.125f)),"local tail isolation");
                    }
                };
                require(anchor.Run(30,0,.25f,0,0,readTail,nullptr,spawn,endpoint,true,endpoint,3),"late companion draw");
            }
            // Replay a late orange sprite beside a distant copy and a different material.
            for(unsigned stride:{64u,96u}){
                unsigned embers[12*24]{};
                for(unsigned j=0;j<12;j++){
                    auto* v=embers+j*(stride/4);
                    v[0]=j<4?0x40000000:0x3f400000;
                    v[1]=j%2?0x3d800000:0xbd800000;
                    v[12]=j>=8?0x5791609c:0x5791609b;
                    v[13]=0x38004d7b;v[15]=0x38003c00;
                }
                D3D11_BOX box{0,0,0,sizeof(embers),1,1};
                context->UpdateSubresource(heavyBuffer.Get(),0,&box,embers,0,0);
                context->IASetVertexBuffers(0,1,&hv,&stride,&ho);
                float at[3]{};
                auto checkEmber=[&]{
                    FT::num=0;FT::Corrected(context.Get(),18);
                    require(FT::num==1 && FT::ReadVertices(context.Get(),0),"ember readback");
                    for(unsigned j=0;j<12;j++){
                        float y{};memcpy(&y,FT::bytes[0]+j*stride+4,4);
                        require(y==((j>=4 && j<8)?0.f:(j%2?.0625f:-.0625f)),"local orange ember only");
                    }
                };
                require(anchor.Run(18,0,.25f,0,0,checkEmber,nullptr,at,endpoint,true,endpoint,3),"late ember draw");
            }
            context->ClearState();
            FT::ventMode=true;
            for(unsigned i=0;i<20;++i){
                auto* v=fixture+64+i*16;
                v[0]=i>=16?0x40000000:0;v[1]=v[2]=v[14]=0;
                v[12]=0x593d5c00;v[13]=0x38005577;v[15]=0x38003c00;
                if(i<4){v[12]=0x256e256e;v[13]=0x34cc256e;v[15]=0x39993c00;}
                else if(i<8){v[12]=0x3f363f36;v[13]=0x3f36;v[15]=0x3c003c00;}
                else if(i<12)v[12]=0;
            }
            context->UpdateSubresource(buf.Get(),0,nullptr,fixture,0,0);
            auto* native=buf.Get();UINT step=64,begin=256;
            context->IASetVertexBuffers(0,1,&native,&step,&begin);
            BF2VR::FlashAnchor::Vent pose{{0,0,0,1},{1,0,0,0},{0,1,0,0},{0,0,1,0}};
            auto checkVent=[&]{
                ComPtr<ID3D11Buffer> moved;UINT s{},o{};
                context->IAGetVertexBuffers(0,1,&moved,&s,&o);
                FT::num=0;row.start=1776;row.offset=0;row.count=30;
                FT::CaptureVertices(context.Get(),moved.Get(),row);
                require(FT::num==1 && FT::ReadVertices(context.Get(),0),"vent readback");
                for(unsigned i=0;i<20;++i){
                    float x{};memcpy(&x,FT::bytes[0]+64*i,4);
                    require(x==(i>=16?2.f:(i>=8&&i<12?0.f:.25f)),"local vent filtering");
                }
            };
            require(anchor.Run(30,1776,.25f,0,0,checkVent,&pose),"vent draw");
            FT::num=0;row.count=42;row.offset=256;row.start=786;
            FT::CaptureVertices(context.Get(),buf.Get(),row);
            row.count=43;FT::CaptureVertices(context.Get(),buf.Get(),row);
            require(FT::num==1 && FT::ReadVertices(context.Get(),0),"vent quad range");
            FT::ventMode=false;
            FT::num=0;row.count=1542;row.offset=0;row.stride=96;
            desc.ByteWidth=1028*96;
            ComPtr<ID3D11Buffer> ring;
            require(SUCCEEDED(device->CreateBuffer(&desc,nullptr,&ring)),"large particle ring");
            FT::CaptureVertices(context.Get(),ring.Get(),row);
            require(FT::num==2 && FT::draws[0].count==1536 && FT::draws[1].count==6 &&
                    FT::draws[1].offset==1024*96,"split large particle draw at quad boundary");
            // Local cluster spans the recorder chunk boundary in a 96-byte stream.
            unsigned mixed[1028*24]{};
            for(unsigned j=0;j<1028;j++){
                auto* v=mixed+j*24;
                v[0]=j<948?0x40000000:0;
                v[13]=0x3c000000;v[15]=0x3c00;v[23]=0x12345678;
            }
            context->UpdateSubresource(ring.Get(),0,nullptr,mixed,0,0);
            auto* wide=ring.Get();step=96;begin=0;
            context->IASetVertexBuffers(0,1,&wide,&step,&begin);
            auto checkRing=[&]{
                FT::num=0;FT::Corrected(context.Get(),1542);
                require(FT::num==2 && FT::ReadVertices(context.Get(),0),"large flash readback");
                for(unsigned j=0;j<1028;j++){
                    auto* p=FT::bytes[j/1024]+96*(j%1024);
                    float x{};unsigned tail{};
                    memcpy(&x,p,4);memcpy(&tail,p+92,4);
                    require(x==(j<948?2.f:.25f) && tail==0x12345678,"wide flash isolation");
                }
            };
            require(anchor.Run(1542,0,.25f,0,0,checkRing),"wide flash draw");
            FT::num=0;FT::vertices.Reset();
            FT::frame=0;FT::captured=0;FT::staging.Reset();
        }
#endif
        BF2VR::FrameBlitter blitter;
        require(SUCCEEDED(blitter.Initialize(device.Get(), context.Get())), "isolated blitter setup");
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = 32; desc.Height = 16; desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; desc.SampleDesc.Count = 1; desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> output; ComPtr<ID3D11RenderTargetView> target;
        require(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &output)), "output texture");
        require(SUCCEEDED(device->CreateRenderTargetView(output.Get(), nullptr, &target)), "output view");
        for (UINT size : {16u,8u}) {
            desc.Width = size; desc.Height = size/2; desc.BindFlags = 0;
            std::vector<unsigned> pixels(size * size/2);
            for (UINT y = 0; y < size/2; ++y) for (UINT x = 0; x < size; ++x)
                pixels[y*size+x] = x < size/2 ? 0xff0000ff : 0xff00ff00;
            D3D11_SUBRESOURCE_DATA data{pixels.data(), size*4, 0};
            ComPtr<ID3D11Texture2D> input;
            require(SUCCEEDED(device->CreateTexture2D(&desc, &data, &input)), "input without SRV binding");
            D3D11_VIEWPORT original{1,2,3,4,0,1}; context->RSSetViewports(1, &original);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
            auto* rtv = target.Get(); context->OMSetRenderTargets(1, &rtv, nullptr);
            require(SUCCEEDED(blitter.Copy(input.Get(), desc.Format, target.Get(), 32, 16)), "scaled frame copy");
#ifdef BF2VR_DIAGNOSTICS
            {
                D3D11_TEXTURE2D_DESC td{};
                td.Width=32;td.Height=16;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
                td.Format=DXGI_FORMAT_R8G8B8A8_TYPELESS;td.BindFlags=D3D11_BIND_RENDER_TARGET;
                ComPtr<ID3D11Texture2D> xrTexture;
                require(SUCCEEDED(device->CreateTexture2D(&td,nullptr,&xrTexture)),"typeless XR resource");
                D3D11_RENDER_TARGET_VIEW_DESC vd{};
                vd.Format=DXGI_FORMAT_R8G8B8A8_UNORM;vd.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;
                ComPtr<ID3D11RenderTargetView> xrView;
                require(SUCCEEDED(device->CreateRenderTargetView(xrTexture.Get(),&vd,&xrView)),"typed XR view");
                const float greenFill[]={0,1,0,1};
                context->ClearRenderTargetView(xrView.Get(),greenFill);
                BF2VR::EyeStripTrace trace,afterPresent;
                auto path=std::filesystem::temp_directory_path()/("bf2vr-strip-"+std::to_string(GetCurrentProcessId())+".bin");
                auto postPath=path; postPath+=".after";
                require(trace.Start(path) && afterPresent.Start(postPath),"start strip captures");
                for(unsigned i=0;i<606;++i) {
                    require(SUCCEEDED(trace.Sample(device.Get(),context.Get(),xrView.Get(),i%2,i,i%2,i,false)), "strip readback");
                    const float black[]={0,0,0,1};
                    context->ClearRenderTargetView(xrView.Get(),black);
                    require(SUCCEEDED(afterPresent.SampleTexture(device.Get(),context.Get(),xrTexture.Get(),vd.Format,
                            0,i,0,i+1,false)), "second sample in same frame");
                    context->ClearRenderTargetView(xrView.Get(),greenFill);
                    // Only the test waits. Flush alone can leave every staging slot busy on WARP.
                    if(i==0) {
                        BF2VR::EyePixels sync;
                        require(SUCCEEDED(BF2VR::ReadEyePixels(device.Get(),context.Get(),xrView.Get(),sync)),
                                "wait for first test strip");
                    } else if(i%4==0)context->Flush();
                }
                require(!trace.Active() && std::filesystem::file_size(path)>8,"strip capture drained");
                std::ifstream captured(path,std::ios::binary);
                captured.seekg(8+6*sizeof(uint64_t));
                require(captured.get()==255,"typeless XR green strip");
                captured.close();
                require(!afterPresent.Active(),"post-Present capture drained");
                std::ifstream post(postPath,std::ios::binary);
                post.seekg(8+6*sizeof(uint64_t));
                require(post.get()==0,"second capture independent of first and later writes");
                post.close();
                std::filesystem::remove(postPath);
                std::filesystem::remove(path);
            }
#endif
            BF2VR::EyePixels diagnostic;
            require(SUCCEEDED(BF2VR::ReadEyePixels(device.Get(),context.Get(),target.Get(),diagnostic)), "diagnostic texture readback");
            require(diagnostic.width==32 && diagnostic.height==16 && diagnostic.rgb.size()==32*16*3 && diagnostic.alpha.size()==32*16,
                    "readback dimensions and packed row size");
            const size_t red=(8*32+4)*3, green=(8*32+27)*3;
            require(diagnostic.rgb[red]==255 && diagnostic.rgb[red+1]==0 && diagnostic.rgb[red+2]==0 &&
                    diagnostic.rgb[green]==0 && diagnostic.rgb[green+1]==255 && diagnostic.rgb[green+2]==0 && diagnostic.alpha[8*32+4]==255 && diagnostic.alpha[8*32+27]==255,
                    "diagnostic preserves pixel colours and row pitches");
#ifdef BF2VR_DIAGNOSTICS
            const auto originalRed=diagnostic.rgb[(8*32+15)*3];
            require(SUCCEEDED(blitter.Copy(input.Get(),desc.Format,target.Get(),32,16,1.f,nullptr,true)) &&
                SUCCEEDED(BF2VR::ReadEyePixels(device.Get(),context.Get(),target.Get(),diagnostic)) &&
                diagnostic.rgb[(8*32+15)*3]<originalRed && diagnostic.rgb[red]==255 && diagnostic.rgb[green+1]==255,
                "centre crop spreads the central transition over twice the pixels");
            require(SUCCEEDED(blitter.Copy(input.Get(),desc.Format,target.Get(),32,16)), "restore full width");
#endif
            const auto audit=BF2VR::SnapshotDraw(context.Get(),1,6,2);
            require(audit.kind==1 && audit.count==6 && audit.instances==2 && audit.width==32 && audit.height==16, "HUD discovery captures target dimensions");
#ifdef BF2VR_DIAGNOSTICS
            require(audit.viewport.TopLeftX==1 && audit.viewport.TopLeftY==2 && audit.viewport.Width==3 && audit.viewport.Height==4,
                    "draw audit captures actual target and viewport without rebinding");
#endif
            UINT count = 1; D3D11_VIEWPORT restored{}; context->RSGetViewports(&count, &restored);
            require(count == 1 && restored.TopLeftX == 1 && restored.TopLeftY == 2 && restored.Width == 3 && restored.Height == 4, "viewport restored");
            D3D11_PRIMITIVE_TOPOLOGY topology{}; context->IAGetPrimitiveTopology(&topology);
            require(topology == D3D11_PRIMITIVE_TOPOLOGY_LINELIST, "topology restored");
            ComPtr<ID3D11RenderTargetView> restoredTarget; context->OMGetRenderTargets(1, &restoredTarget, nullptr);
            require(restoredTarget.Get() == target.Get(), "render target restored");
            context->OMSetRenderTargets(0, nullptr, nullptr);
            D3D11_TEXTURE2D_DESC stagingDesc{}; output->GetDesc(&stagingDesc);
            stagingDesc.Usage = D3D11_USAGE_STAGING; stagingDesc.BindFlags = 0; stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> staging;
            require(SUCCEEDED(device->CreateTexture2D(&stagingDesc, nullptr, &staging)), "readback texture");
            context->CopyResource(staging.Get(), output.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            require(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "GPU readback");
            auto* row = reinterpret_cast<const unsigned*>(static_cast<const char*>(mapped.pData) + 8*mapped.RowPitch);
            const bool correct = row[4] == 0xff0000ff && row[27] == 0xff00ff00;
            context->Unmap(staging.Get(), 0);
            require(correct, "left/right pixels preserved while scaling and resizing source");
#ifdef BF2VR_DIAGNOSTICS
            const float shot[]={.03125f,-.0625f,.78125f,-.0625f};
            require(SUCCEEDED(blitter.Copy(input.Get(),desc.Format,target.Get(),32,16,1,nullptr,false,-1,shot)),"shot overlay");
            context->CopyResource(staging.Get(),output.Get());
            require(SUCCEEDED(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped)), "shot readback");
            row=reinterpret_cast<const unsigned*>(static_cast<const char*>(mapped.pData)+8*mapped.RowPitch);
            const bool lit=row[16]!=row[31] && row[20]!=row[31];
            context->Unmap(staging.Get(),0);
            require(lit,"shot origin and trail illuminated");
            // Pixel (20,8) is 20 reference pixels above the tracer, outside its halo.
            const float offset[]={.28125f,-.099537f,.78125f,-.099537f};
            auto flashPixel=[&](float strength){
                require(SUCCEEDED(blitter.Copy(input.Get(),desc.Format,target.Get(),32,16,1,nullptr,false,-1,offset,strength)),"flash pass");
                context->CopyResource(staging.Get(),output.Get());
                require(SUCCEEDED(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped)),"flash readback");
                auto pixel=reinterpret_cast<const unsigned*>(static_cast<const char*>(mapped.pData)+8*mapped.RowPitch)[20];
                context->Unmap(staging.Get(),0);
                return pixel;
            };
            const auto dark=flashPixel(0),bright=flashPixel(1);
            require((bright&255u)>(dark&255u)+45 && flashPixel(0)==dark,"flash visible beyond trail and clears");
#endif
        }

        {
#ifdef BF2VR_DIAGNOSTICS
            BF2VR::VisibilityProbe parts;
            std::istringstream selected("2 192 29010 1 2 3 28506 0 4 5 6");
            require(parts.Start(selected,100) && parts.Matches({28506,0,4,5,6},4099) &&
                !parts.Matches({28506,0,4,5,7},101) && !parts.Matches({192,0,1,2,3},101) &&
                !parts.Matches({192,29010,1,2,3},4100),"exact mesh identity and automatic expiry");
            std::istringstream incomplete("2 192 29010 1 2 3");
            require(!parts.Start(incomplete,200) && !parts.Matches({192,29010,1,2,3},201),"reject incomplete selection");
#endif
            BF2VR::WeaponMotion tracking;
            Matrix4 head{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}},delta{};
            auto grip=head;grip.o={.2f,-.15f,-.4f,1};
            require(tracking.Sample(head,head,grip,1,delta) && BF2VR::SameRigid(delta,head),"neutral grip");
            grip.o.x+=.1f;
            require(tracking.Sample(head,head,grip,1.075f,delta) && std::abs(delta.o.x-.1075f)<1e-5f,"scaled grip translation");
            grip.o.x=.2f;
            grip.x={0,1,0,0};grip.y={-1,0,0,0};
            for(float x:{-.032f,.032f}) {
                auto eye=head;eye.o.x=x;
                require(tracking.Sample(head,eye,grip,1,delta),"rotated grip");
                auto pivot=BF2VR::ComposeRigid(BF2VR::InverseRigid(eye),tracking.reference);
                require(BF2VR::SameRigid(BF2VR::ComposeRigid(eye,BF2VR::ComposeRigid(delta,pivot)),grip),"stereo pivot");
            }
            require(!tracking.Sample(head,head,Matrix4{},1,delta),"invalid grip ignored");
            tracking={};grip=head;
            require(tracking.Sample(head,head,grip,1,delta,100000000),"filter starts neutral");
            grip.o={.01f,.01f,-.01f,1};
            require(tracking.Sample(head,head,grip,1,delta,140000000) &&
                    delta.o.x==.01f && delta.o.y==.01f && delta.o.z==-.01f,"unfiltered grip translation");
            auto firstEye=delta;
            require(tracking.Sample(head,head,grip,1,delta,140000000) && BF2VR::SameRigid(firstEye,delta),"one filter update per pair");
            using Motion=BF2VR::WeaponMotion;
            grip.x={0,1,0,0};grip.y={-1,0,0,0};
            require(tracking.Sample(head,head,grip,1,delta,170000000) && delta.x.y>0 &&
                delta.x.y<1 && BF2VR::ValidRigid(delta),"smooth rotation without reversing wrist");
            Motion::requestedMode=Motion::TranslationOnly|Motion::Raw;
            require(tracking.Sample(head,head,grip,1,delta,200000000) && delta.x.x==1 &&
                delta.o.x==.01f && delta.o.y==.01f,"isolate raw translation");
            Motion::requestedMode=Motion::MirrorX|Motion::TranslationOnly|Motion::Raw;
            require(tracking.Sample(head,head,grip,1,delta,200000000) && delta.o.x==.01f,
                "mode unchanged in second eye");
            require(tracking.Sample(head,head,grip,1,delta,230000000) && delta.o.x==-.01f &&
                delta.o.y==.01f,"opposite direction trial");
            Motion::requestedMode=Motion::FixedPivot;
            for(float reach:{-.3f,-.75f}) {
                tracking={};grip=head;grip.o={.19f,-.3f,reach,1};
                require(tracking.Sample(head,head,grip,1,delta,100000000),"neutral virtual pivot");
                grip.y={0,0,1,0};grip.z={0,-1,0,0};
                grip.o.x+=.08f;
                for(float x:{-.032f,.032f}) {
                    auto eye=head;eye.o.x=x;
                    require(tracking.Sample(head,eye,grip,1,delta,130000000),"pitch around virtual grip");
                    auto point=head;point.o=Motion::Pivot(Motion::pivotCm.load());
                    auto local=BF2VR::ComposeRigid(BF2VR::InverseRigid(eye),point);
                    auto moved=BF2VR::ComposeRigid(eye,BF2VR::ComposeRigid(delta,local));
                    require(std::abs(moved.o.x-point.o.x-.08f)<1e-5f &&
                            std::abs(moved.o.y-point.o.y)<1e-5f && std::abs(moved.o.z-point.o.z)<1e-5f &&
                            moved.y.z>0 && moved.y.z<1,"pitch keeps grip stable at either reach");
                }
            }
            Motion::requestedMode=Motion::Absolute|Motion::FixedPivot;
            tracking={};grip=head;grip.o={.35f,-.5f,-.65f,1};
            auto anchor=head;anchor.o=Motion::Pivot(Motion::pivotCm.load());
            require(tracking.Sample(head,head,grip,1,delta,100000000) &&
                BF2VR::SameRigid(BF2VR::ComposeRigid(delta,anchor),grip),"desk startup without calibration");
            grip.o.x+=.002f;
            require(tracking.Sample(head,head,grip,1,delta,120000000) &&
                tracking.filtered.o.x>.35f && tracking.filtered.o.x<.351f,"small tremor damped");
            auto shifted=head;shifted.o.x=.15f;
            require(tracking.Sample(shifted,shifted,grip,1,delta,140000000) &&
                BF2VR::SameRigid(BF2VR::ComposeRigid(shifted,BF2VR::ComposeRigid(delta,anchor)),tracking.filtered),
                "head movement does not drag grip");
            require(tracking.Sample(head,head,anchor,1,delta,500000000) &&
                BF2VR::SameRigid(delta,head),"tracking recovery at natural position");
            Motion::requestedMode=Motion::Absolute|Motion::ModelGrip|Motion::WorldProjection;
            for(float yaw:{-1.57f,-.7f,0.f,.7f,1.57f}) {
                tracking={};grip=head;grip.o={.21f,-.24f,-.52f,1};
                grip.x={std::cos(yaw),0,-std::sin(yaw),0};
                grip.z={std::sin(yaw),0,std::cos(yaw),0};
                for(float side:{-.032f,.032f}) {
                    auto eye=head;eye.o.x=side;
                    require(tracking.Sample(head,eye,grip,1.075f,delta,100000000),"absolute stereo grip");
                    auto recovered=delta;
                    recovered.o.x/=1.075f;recovered.o.y/=1.075f;recovered.o.z/=1.075f;
                    require(BF2VR::SameRigid(BF2VR::ComposeRigid(eye,recovered),grip),
                        "both eyes recover the same grip at every yaw");
                }
            }
            Motion::requestedMode=Motion::Absolute|Motion::ModelGrip|Motion::FixedPivot;
            const auto savedPivot=Motion::pivotCm.exchange(Motion::Pack(0,4,0));
            tracking={};grip=head;grip.x={0,1,0,0};grip.y={-1,0,0,0};
            require(tracking.Sample(head,head,grip,1,delta,100000000) &&
                std::abs(delta.o.x+.04f)<1e-5f && std::abs(delta.o.y)<1e-5f,
                "grip trim follows controller roll");
            Motion::pivotCm=Motion::Pack(0,5,1);
            tracking={};
            require(tracking.Sample(head,head,head,1,delta,200000000) &&
                std::abs(delta.o.y-.05f)<1e-5f && std::abs(delta.o.z-.01f)<1e-5f,
                "controller trim up and back");
            Motion::pivotCm=savedPivot;
            Motion::requestedMode=0;
            using Probe=BF2VR::WeaponProbe;
            unsigned primaryCount=0;
            for(const auto& part:BF2VR::infantrySections) {
                auto* first=BF2VR::FirstSection(part.count,part.start);
                require(BF2VR::MatchSection(first,part.stride,part.offset,part.vertexBytes,
                            part.indexBytes,part.format)==&part,"exact infantry section lookup");
                require(!BF2VR::MatchSection(first,part.stride,part.offset,part.vertexBytes,
                            part.indexBytes+1,part.format),"reject unrelated index buffer");
                require(!Probe::ArmStride(part.count,part.start),"weapon section separate from arms");
                if(part.primary) {
                    ++primaryCount;
                    const int profile=BF2VR::GripProfiles::Find(part.primary);
                    require(profile>=0 && BF2VR::GripProfiles::WeaponName(profile) &&
                            part.primary==part.count,"named global calibration");
                }
            }
            require(primaryCount==18 && !BF2VR::FirstSection(41073,0) &&
                    !BF2VR::FirstSection(42417,0),"all unlocks and no Imperial body draws");
            require(Probe::ArmStride(11736)==52 && Probe::ArmStride(17346,11736)==52 &&
                    !Probe::ArmStride(17346) && !Probe::ArmStride(11736,1),"Imperial arm sections");
            // Primary grip-bearing draw for each faction in class order.
            constexpr unsigned defaults[][4]={
                {26481,35433,13437,30393}, {18468,23106,14919,51315},
                {34788,29769,22536,26508}, {46089,41955,28506,41799},
                {42204,37932,15999,57507}, {16401,46443,15285,16620}
            };
            require(Probe::ArmStride(14502)==44 && Probe::ArmStride(27246)==64 &&
                    Probe::ArmStride(36504)==64 && Probe::ArmStride(9165)==52 &&
                    Probe::ArmStride(21387)==56 && Probe::ArmStride(56640,21388)==56 &&
                    !Probe::ArmStride(56640) && !Probe::ArmStride(42417) && !Probe::ArmStride(13257) &&
                    !Probe::ArmStride(21510),"Clone and Imperial sleeves and gloves preserve body");
            require(Probe::AttachmentSection(96,41464,40,530600,845360,188220) &&
                    Probe::AttachmentSection(96,51316,40,729680,956240,222804),
                    "Imperial and Clone Specialist glass");
            for(const auto& faction:defaults) for(unsigned id:faction) {
                unsigned hits=0;
                require(Probe::ArmStride(24816)==52 && Probe::ArmStride(10029)==52 &&
                    Probe::ArmStride(23724)==52 && Probe::ArmStride(11559)==40 &&
                    !Probe::ArmStride(15864) && !Probe::ArmStride(11250) &&
                    !Probe::ArmStride(28350) && !Probe::ArmStride(24816,1),"Resistance arms only");
            require(Probe::SpecialistSection(false,13524,0) && !Probe::SpecialistSection(false,31524,0) &&
                    Probe::SpecialistSection(true,96,47438) && !Probe::SpecialistSection(true,13524,0) &&
                    !Probe::SpecialistSection(false,96,47438),"separate Specialist torso and glass");
            require(Probe::ArmStride(18168)==52 && Probe::ArmStride(11088)==52 &&
                    Probe::ArmStride(19224)==40 && Probe::ArmStride(4248,19224)==40 &&
                    !Probe::ArmStride(4248,39052),"First Order arms preserve legs");
            require(Probe::HeavyShroud(960,0,BF2VR::GripProfiles::Find(37932)) &&
                    !Probe::HeavyShroud(960,0,BF2VR::GripProfiles::Find(42204)) &&
                    !Probe::HeavyShroud(960,26508,BF2VR::GripProfiles::Find(37932)) &&
                    !Probe::HeavyShroud(960,0,-1),"Heavy shroud restricted to active Heavy");
            require(Probe::Barrel(1152,144)==1 && Probe::Barrel(1152,77304)==2 &&
                    Probe::Barrel(672,0)==4 && Probe::Barrel(672,672)==8 &&
                    !Probe::Barrel(1152,0) && !Probe::Barrel(144,0),"Heavy barrel sections exclude glass");
            for(const auto& a:Probe::attachments) {
                require(Probe::AttachmentSection(a.count,a.start,a.stride,a.offset,a.vertexBytes,a.indexBytes) &&
                        !Probe::AttachmentSection(a.count,a.start,a.stride,a.offset+4,a.vertexBytes,a.indexBytes) &&
                        !Probe::AttachmentSection(a.count,a.start,a.stride,a.offset,a.vertexBytes+4,a.indexBytes),
                        "weapon attachment buffer guards");
            }
            require(Probe::AttachmentSection(240,4200,44,70620,93008,18840) &&
                    Probe::AttachmentSection(72,4440,44,73876,93008,18840) &&
                    Probe::AttachmentSection(96,47438,40,572440,838720,236248) &&
                    !Probe::AttachmentSection(96,47438,40,0,838720,236248) &&
                    !Probe::AttachmentSection(240,4200,44,70620,93008,18842),"Resistance lens sections");
            for(const auto& part:Probe::weapons)if(part.count==id && part.format==24)++hits;
                require(hits==1,"each default infantry grip has one primary draw");
            }
            for(const auto& part:Probe::weapons) {
                require(Probe::Weapon(part.count,part.start)==&part && !Probe::ArmStride(part.count,part.start),
                        "unique weapon layout separate from arms");
            }
            for(unsigned n:{30798,43590,13014,17664,13524,31524,26910,41073,99999})
                require(!Probe::Weapon(n,0),"body and unknown equipment stay native");
            require(!Probe::Weapon(180,30798) && !Probe::Weapon(5142,43590) && !Probe::Weapon(15336,26910)
                    && Probe::Weapon(960,0)->stride==40 && Probe::Weapon(960,26508)->stride==52,
                    "distinguish body sections and shared index counts");
            for(unsigned n:{12072,9741,12312,14736,13527,8622,24204,10716,25854})
                require(BF2VR::WeaponProbe::ArmStride(n)!=0,"confirmed arm mesh");
            for(unsigned n:{192,28506,180,30798,72,46089,5142,43590,96,41955,240,17664,13014,144,41799,720,13524,31524,34788,26910,15336})
                require(!BF2VR::WeaponProbe::ArmStride(n),"retain body and blaster");
            for(float pressure:{0.f,.5f,1.f}) {
                const auto pose=BF2VR::OpenGlove::Curl(pressure);
                for(auto& row:pose) {
                    auto matrix=DirectX::XMLoadFloat3x4(&row);
                    require(std::abs(DirectX::XMVectorGetX(DirectX::XMMatrixDeterminant(matrix))-1)<.0001f,"rigid glove joints");
                    if(!pressure)require(DirectX::XMMatrixIsIdentity(matrix),"open glove at rest");
                }
                if(pressure>0)require(std::abs(pose[3]._11-1)>.01f,"squeeze curls fingers");
            }
            {
                const Vec4 leftHip{-.24f,-.67f,.03f,1},rightHip{.24f,-.67f,.03f,1},chest{0,-.32f,-.13f,1};
                for(int hand=0;hand<2;++hand) {
                    BF2VR::AbilityGrab grab;
                    require(!grab.Update(true,head,chest,1),"ignore held grip on activation");
                    int expected=0;
                    for(auto zone:{leftHip,rightHip,chest}) {
                        grab.Update(true,head,zone,.1f);
                        require(grab.Update(true,head,zone,.8f)==++expected && grab.consumed,"ability grab");
                        require(!grab.Update(true,head,leftHip,.95f),"one action per squeeze");
                    }
                    grab.Update(false,head,chest,0);
                    require(!grab.Update(true,head,chest,1),"no action on focus regain");
                    grab.Update(true,head,chest,0);
                    require(!grab.Update(true,head,chest,1,true),"reserved grip");
                    grab.Update(true,head,chest,0);
                    require(!grab.Update(true,head,{.24f,-.09f,.04f,1},1) &&
                        !grab.Update(true,head,rightHip,1),"shoulder squeeze cannot trigger hip");
                    Matrix4 turned{{0,0,-1,0},{0,1,0,0},{1,0,0,0},{1,1.6f,2,1}};
                    require(grab.Zone(turned,{1,.92f,2.25f,1})==1 &&
                        grab.Zone(turned,{.85f,1.3f,2,1})==3,"yaw relative inventory");
                }
                BF2VR::ShoulderSlot slot;slot.Begin(123);
                Vec4 hand{.24f,-.09f,.04f,1};
                require(!slot.equipped && !slot.Update(true,head,hand,1,10),"start empty, ignore held grip");
                slot.Update(true,head,hand,0,20);
                require(!slot.Update(true,head,hand,1,30) && slot.Update(true,head,hand,1,150) && slot.equipped,"draw over shoulder");
                require(!slot.Update(true,head,hand,1,400) && slot.equipped,"one toggle per squeeze");
                slot.Update(true,head,hand,0,410);
                slot.Update(true,head,hand,1,420);
                require(slot.Update(true,head,hand,1,550) && !slot.equipped,"stow on second squeeze");
                slot.equipped=true;slot.Begin(123);require(slot.equipped,"retain on same player");
                slot.Begin(456);require(!slot.equipped,"new player starts empty");
                require(BF2VR::ValidRigid(BF2VR::WeaponProbe::RightMotion(head,head,1.f)),"right wrist pose");
                BF2VR::SupportGrip support;
                auto palm=head;palm.o.z=-.235f;
                require(!support.Update(true,.2f,head,palm,1) && support.Update(true,.7f,head,palm,1),"support requires squeeze");
                palm.o.x=.14f;
                require(support.Update(true,.4f,head,palm,1) && !support.Update(true,.2f,head,palm,1) &&
                    !support.Update(true,1,head,palm,1),"release and grab hysteresis");
                palm.o.x=0;support.Update(true,1,head,palm,1);
                require(!support.Update(false,1,head,palm,1),"lost support tracking");
                auto wrist=head;wrist.x={std::cos(.01f),std::sin(.01f),0,0};wrist.y={-wrist.x.y,wrist.x.x,0,0};
                auto normal=BF2VR::WeaponMotion::Smooth(head,wrist,.01f);
                auto steady=BF2VR::WeaponMotion::Smooth(head,wrist,.01f,true);
                require(steady.x.y>0 && steady.x.y<normal.x.y,"support damps wrist jitter");
            }
            BF2VR::WeaponProbe probe;
            for(float baseline:{-.032f,.032f}){
                Matrix4 eye{{1,0,0,0},{0,1,0,0},{0,0,1,0},{baseline,1.7f,0,1}};
                Matrix4 grip{{0,1,0,0},{-1,0,0,0},{0,0,1,0},{-.2f,1.6f,-.5f,1}};
                auto m=probe.LeftMotion(eye,grip,1.075f);
                auto other=eye;other.o.x=-baseline;
                auto change=probe.OtherEye(eye,other,1.075f);
                auto paired=BF2VR::ComposeRigid(change,m);
                auto direct=probe.LeftMotion(other,grip,1.075f);
                require(std::abs(paired.o.x-direct.o.x)<1e-5f &&
                        std::abs(paired.o.z-direct.o.z)<1e-5f &&
                        std::abs(paired.x.y-direct.x.y)<1e-5f,"paired palm matches independent eye pose");
                require(std::abs(m.o.x-(-.2f-baseline)*1.075f)<1e-5f &&
                        std::abs(m.o.y+.1075f)<1e-5f && std::abs(m.o.z+.5375f)<1e-5f,
                        "left palm rotation preserves stereo offset");
            }
            {
                auto& mm=BF2VR::LeftGloveTrim::millimetres;
                mm[0]=10;mm[1]=20;mm[2]=30;
                Matrix4 grip{{0,1,0,0},{-1,0,0,0},{0,0,1,0},{0,0,0,1}};
                auto result=BF2VR::LeftGloveTrim::Apply(grip);
                require(std::abs(result.o.x+.02f)<1e-5f && std::abs(result.o.y-.01f)<1e-5f &&
                    std::abs(result.o.z+.03f)<1e-5f,"glove translation follows controller axes");
                for(auto& axis:mm)axis=0;
            }
            std::vector<unsigned short> mixed{0,1,2,2,3,0,4,5,6,0,3,8,6,7,4,7,9,4};
            unsigned components=0;
            require(probe.GroupHands(mixed,components)==9 && components==2 &&
                    mixed==std::vector<unsigned short>{0,1,2,2,3,0,0,3,8,4,5,6,6,7,4,7,9,4},
                    "interleaved glove triangles regroup without changing winding");
            std::vector<unsigned short> trim{0,1,2,2,3,0,4,5,6,7,8,9,9,10,7};
            std::vector<Vec4> coords(11);
            for(int k=7;k<=10;++k)coords[k].x=.4f;
            coords[4].x=coords[5].x=coords[6].x=.39f;
            unsigned moved=0;
            require(probe.GroupHands(trim,components,&coords,&moved)==6 && moved==1,"trim grouped by proximity");
            std::vector<unsigned short> joined{0,1,2,2,3,4};
            require(!probe.GroupHands(joined,components) && components==1,"preserve connected mesh");
            {
                std::vector<Vec4> bind{{.52f,1.07f,.27f,1},{-.52f,1.07f,.27f,1},{.38f,1.14f,.18f,1}};
                std::vector<unsigned short> parts(303,1);
                parts.insert(parts.end(),300,0);parts.insert(parts.end(),300,2);
                require(probe.SplitPalms(parts,bind)==300 && parts.size()==603 &&
                    parts.front()==0 && parts.back()==1,"separate both palms and discard forearm");
                require(!probe.SplitPalms(parts,{}),"reject missing bind positions");
            }
            {
                std::vector<unsigned char> bytes(3*44);
                bytes[14]=37;bytes[58]=83;bytes[102]=34;
                bytes[19]=bytes[63]=bytes[107]=255;
                std::vector<unsigned short> ids{1,1,1,2,2,2,0,0,0};
                require(probe.SplitWristSection(ids,bytes,0,44)==3 && ids.size()==6 &&
                    ids.front()==0 && ids.back()==1,"keep both Clone wrist plates without sleeve");
                bytes[14]=33;bytes[58]=56;bytes[102]=43;
                ids={1,1,1,0,2,0,0,0,0};
                require(probe.SplitDroid(ids,bytes,0)==3 && ids.size()==6 && ids[0]==0 && ids[3]==1,
                    "droid fingers retained and forearm seam removed");
                require(BF2VR::OpenGlove::Curl(0,true)[1]._11==1 &&
                    BF2VR::OpenGlove::Curl(1,true)[1]._11<0,"mechanical finger closure");
                bytes.resize(128);float x=.49f;memcpy(bytes.data(),&x,4);
                x=-x;memcpy(bytes.data()+64,&x,4);
                require(probe.SplitWristSection(ids,bytes,0,64)==3,"Rebel float glove positions");
                std::vector<unsigned char> sleeves(400*64);
                for(int j=0;j<400;++j){
                    float pos[3]={(j%2?-1.f:1.f)*(j<200?.45f:.25f),j<200?1.1f:1.4f,.1f};
                    memcpy(sleeves.data()+j*64,pos,12);
                }
                require(probe.SleeveBounds(sleeves,64),"recognize paired sleeves");
                sleeves[0]=sleeves[1]=sleeves[2]=sleeves[3]=0;
                require(!probe.SleeveBounds(sleeves,64),"exclude torso");
                require(!probe.SplitWristSection(ids,bytes,1,64),"reject truncated glove stream");
            }
            require(probe.IsolateArm(17346,11736,1) && !probe.IsolateArm(11736,0,1) &&
                    probe.IsolateArm(11736,0,2) && !probe.IsolateArm(17346,11736,2),"separate Imperial arm sections");
            probe.NextFrame();
            require(probe.IsolateArm(25854,0,1) && !probe.IsolateArm(25854,0,2),"single droid arm section");
            probe.NextFrame();
            require(SUCCEEDED(probe.Initialize(device.Get(),context.Get())),"weapon shader setup");
            ComPtr<ID3D11DeviceContext1> ctx;require(SUCCEEDED(context.As(&ctx)),"weapon context");
            D3D11_BUFFER_DESC b{};b.ByteWidth=2048;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            ComPtr<ID3D11Buffer> camera;require(SUCCEEDED(device->CreateBuffer(&b,nullptr,&camera)),"camera fixture");
            UINT first=0,count=80;auto* native=camera.Get();
            ctx->VSSetConstantBuffers1(2,1,&native,&first,&count);
            {
                require(probe.InitPalm(),"left glove stream output resources");
                const char code[]="float4 VS(uint id:SV_VertexID):SV_Position{return float4(.2,-.3,.01,.6);}";
                ComPtr<ID3DBlob> blob;ComPtr<ID3D11VertexShader> vs,old;
                require(SUCCEEDED(D3DCompile(code,sizeof(code)-1,nullptr,nullptr,nullptr,"VS","vs_5_0",0,0,&blob,nullptr)) &&
                    SUCCEEDED(device->CreateVertexShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&vs)),"palm fixture");
                ctx->VSGetShader(&old,nullptr,nullptr);
                D3D11_PRIMITIVE_TOPOLOGY prior{};ctx->IAGetPrimitiveTopology(&prior);
                ctx->VSSetShader(vs.Get(),nullptr,0);
                ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                float rows[128][4]{};
                rows[2][0]=rows[3][1]=rows[4][2]=rows[6][0]=rows[7][1]=1;
                rows[9][2]=-1;rows[13][3]=-2;
                ctx->UpdateSubresource(native,0,nullptr,rows,0,0);
                Matrix4 wrist{{0,1,0,0},{-1,0,0,0},{0,0,1,0},{-.1f,.1f,-.4f,1}};
                int calls=0;
                probe.TrackPalm([&]{
                    if(!calls++){ctx->Draw(8673,0);return;}
                    ComPtr<ID3D11Buffer> current;ctx->VSGetConstantBuffers(2,1,&current);
                    std::vector<unsigned char> data;
                    require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),ctx.Get(),current.Get(),data)) &&
                        data.size()==1280,"glove camera readback");
                    float out[80][4];memcpy(out,data.data(),sizeof(out));
                    require(std::abs(out[2][3]+.4f)<.001f && std::abs(out[3][3]+.1f)<.001f &&
                        std::abs(out[4][3]-.2f)<.001f,"animated palm rotates about grip");
                },wrist,.77f,8673);
                require(calls==2,"glove measured and drawn");
                ctx->VSSetShader(old.Get(),nullptr,0);ctx->IASetPrimitiveTopology(prior);
                probe.NextFrame();
            }
#ifdef BF2VR_DIAGNOSTICS
            {
                using Audit=BF2VR::MarkerGeometryAudit;
                const auto folder=std::filesystem::temp_directory_path()/("bf2vr-grip-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
                require(std::filesystem::create_directory(folder),"unique grip fixture");
                D3D11_TEXTURE2D_DESC td{};td.Width=td.Height=4;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
                td.Format=DXGI_FORMAT_R10G10B10A2_UNORM;td.BindFlags=D3D11_BIND_RENDER_TARGET;
                ComPtr<ID3D11Texture2D> rt;ComPtr<ID3D11RenderTargetView> targetView;
                require(SUCCEEDED(device->CreateTexture2D(&td,nullptr,&rt)) &&
                        SUCCEEDED(device->CreateRenderTargetView(rt.Get(),nullptr,&targetView)),"grip target");
                auto* targetPtr=targetView.Get();ctx->OMSetRenderTargets(1,&targetPtr,nullptr);
                auto bd=b;bd.BindFlags=D3D11_BIND_VERTEX_BUFFER|D3D11_BIND_INDEX_BUFFER;
                ComPtr<ID3D11Buffer> geometry;
                require(SUCCEEDED(device->CreateBuffer(&bd,nullptr,&geometry)),"geometry fixture");
                auto* ptr=geometry.Get();UINT stride=40,offset=8;
                ctx->IASetVertexBuffers(0,1,&ptr,&stride,&offset);
                ctx->IASetIndexBuffer(ptr,DXGI_FORMAT_R16_UINT,4);
                Audit::Request(folder,true,true);Audit::Present(device.Get(),ctx.Get());
                Audit::Draw(ctx.Get(),2,30798,1,0,0,0);
                Audit::Draw(ctx.Get(),2,26481,1,984,0,0);
                ctx->Flush();
                for(int i=0;i<100 && !std::filesystem::exists(folder/"draws.csv");++i) {
                    Sleep(1);Audit::Present(device.Get(),ctx.Get());
                }
                std::ifstream stream(folder/"draws.csv");std::string line;
                std::getline(stream,line);std::getline(stream,line);
                require(line.find("0,weapon,26481,984,40,0,8,0,4,57,2:1:0:80")==0 &&
                    !std::getline(stream,line) && std::filesystem::file_size(folder/"buffer-0.bin")==2048,
                    "capture only weapon and preserve geometry offsets");
                stream.close();
                const auto parts=folder/"sections";
                ctx->IASetIndexBuffer(ptr,DXGI_FORMAT_R16_UINT,0);
                Audit::Request(parts,false,false,false,true);Audit::Present(device.Get(),ctx.Get());
                Audit::Draw(ctx.Get(),1,96,1,0,0,0);
                ctx->Flush();
                for(int i=0;i<100 && !std::filesystem::exists(parts/"draws.csv");++i) {
                    Sleep(1);Audit::Present(device.Get(),ctx.Get());
                }
                std::ifstream sections(parts/"draws.csv");
                std::getline(sections,line);std::getline(sections,line);
                require(line=="0,96,0,40,8,2048,2048,24,0,0" &&
                        !std::filesystem::exists(parts/"buffer-1.bin"),"attachment metadata and camera only");
                sections.close();std::filesystem::remove_all(folder);
                ctx->OMSetRenderTargets(0,nullptr,nullptr);ptr=nullptr;
                ctx->IASetVertexBuffers(0,1,&ptr,&stride,&offset);ctx->IASetIndexBuffer(nullptr,DXGI_FORMAT_R16_UINT,0);
            }
#endif
            for(float x:{0.f,158.f}) {
                float rows[128][4]{};rows[2][0]=1;rows[2][3]=-x;rows[37][0]=x;
                rows[6][0]=1.08f;rows[7][1]=1.92f;rows[9][2]=-1;rows[13][3]=x==0?-2.227f:-600.f;rows[10][0]=1.08f;
                ctx->UpdateSubresource(native,0,nullptr,rows,0,0);
                probe.Run([&]{
                    ComPtr<ID3D11Buffer> current;ctx->VSGetConstantBuffers(2,1,&current);
                    std::vector<unsigned char> data;
                    require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),ctx.Get(),current.Get(),data)) &&
                            data.size()==1280,"private camera bound");
                    float shift=0;memcpy(&shift,data.data()+10*16+12,4);
                    require(std::abs(shift-(x==0?-.0648f:0.f))<.00001f,"only local camera shifts");
                });
                probe.Run([&]{
                    ComPtr<ID3D11Buffer> current;ctx->VSGetConstantBuffers(2,1,&current);
                    std::vector<unsigned char> data;
                    require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),ctx.Get(),current.Get(),data)) &&
                            data.size()==1280,"arm projection readback");
                    float projected=0;memcpy(&projected,data.data()+10*16,4);
                    require(projected==(x==0?0.f:1.08f),"hide only local arms while looking down");
                },true);
                probe.PreviewLeft([&]{
                    ComPtr<ID3D11Buffer> current;ctx->VSGetConstantBuffers(2,1,&current);
                    std::vector<unsigned char> data;
                    require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),ctx.Get(),current.Get(),data)) &&
                            data.size()==1280,"left hand camera");
                    float shift=0;memcpy(&shift,data.data()+10*16+12,4);
                    require(std::abs(shift-(x==0?-.1188f:0.f))<.00001f,"only local glove shifts");
                },-.11f,.06f);
                ComPtr<ID3D11Buffer> after;ctx->VSGetConstantBuffers1(2,1,&after,&first,&count);
                require(after.Get()==native && first==0 && count==80,"camera restored");
            }
            for(float aspect:{1.f,2.39f}) {
                probe.NextFrame();
                float rows[128][4]{};
                rows[6][0]=rows[10][0]=rows[14][0]=1.92f/aspect;
                rows[7][1]=1.92f;rows[9][2]=-1;rows[13][3]=-2;
                rows[10][3]=.2f/aspect;rows[3][3]=-.3f;
                ctx->UpdateSubresource(native,0,nullptr,rows,0,0);
                auto check=[&](bool hidden){
                    ComPtr<ID3D11Buffer> current;ctx->VSGetConstantBuffers(2,1,&current);
                    std::vector<unsigned char> data;
                    require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),ctx.Get(),current.Get(),data))
                            && data.size()==1280,"private weapon camera after handoff");
                    float out[80][4];memcpy(out,data.data(),sizeof(out));
                    for(int i:{6,10,14})require(std::abs(out[i][0]-(hidden?0.f:1.92f))<.0001f,"square or hidden local mesh");
                    require(out[3][3]==-.3f && out[7][1]==1.92f && out[13][3]==-2 &&
                            std::abs(out[10][3]-(hidden?0.f:.2f))<.0001f,"preserve native pose and lens");
                };
                for(int n=0;n<16;++n)probe.NativeSquare([]{});
                probe.Run([&]{check(true);},true);
                probe.NativeSquare([&]{check(false);},true);
                probe.Run([&]{check(true);},true);
            }
            probe.NextFrame();
            // An offset camera must project the grip to the same place in
            // absolute and camera-relative coordinates during a wrist pitch.
            for(bool preserve:{false,true}) for(float pitch:{-.6f,.6f}) {
                float rows[128][4]{};
                rows[2][0]=rows[3][1]=rows[4][2]=1;
                rows[3][3]=-1.8f;rows[4][3]=.5f;
                rows[37][1]=1.8f;rows[37][2]=-.5f;
                rows[6][0]=1.08f;rows[7][1]=1.92f;rows[9][2]=-1;
                rows[11][1]=rows[15][1]=1.92f;rows[11][3]=-1.8f*1.92f;
                rows[13][2]=rows[17][2]=-1;rows[13][3]=-600.f;
                ctx->UpdateSubresource(native,0,nullptr,rows,0,0);
                auto rotation=head;
                float c=std::cos(pitch),s=std::sin(pitch),y=-.14f,z=-.24f;
                rotation.y={0,c,s,0};rotation.z={0,-s,c,0};
                rotation.o={0,y-c*y+s*z,z-s*y-c*z,1};
                probe.SetMotion(rotation,preserve);
                probe.Run([&]{
                    ComPtr<ID3D11Buffer> current;ctx->VSGetConstantBuffers(2,1,&current);
                    std::vector<unsigned char> data;
                    require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),ctx.Get(),current.Get(),data)) &&
                            data.size()==1280,"pitched camera readback");
                    float out[80][4];memcpy(out,data.data(),sizeof(out));
                    const bool unchanged=out[37][1]==1.8f && out[37][2]==-.5f;
                    require(unchanged==preserve,"camera origin trial switches independently");
                    auto project=[&](int i,float a,float b){return out[i][1]*a+out[i][2]*b+out[i][3];};
                    require(std::abs(project(11,y+1.8f,z-.5f)-1.92f*y)<1e-5f &&
                            std::abs(project(15,y,z)-1.92f*y)<1e-5f &&
                            std::abs(project(17,y,z)+z)<1e-5f,"pitch preserves grip height and relative depth");
                });
            }
            for(float fx:{.80413f,1.92098f}) {
                float rows[128][4]{};
                rows[2][0]=rows[3][1]=rows[4][2]=1;
                rows[6][0]=rows[10][0]=rows[14][0]=fx;
                rows[7][1]=rows[11][1]=rows[15][1]=1.92098f;
                rows[9][2]=-1;rows[13][3]=-600;
                ctx->UpdateSubresource(native,0,nullptr,rows,0,0);
                auto moved=head;moved.o={.1f,-.2f,0,1};
                probe.SetMotion(moved,true,.76733f);
                probe.Run([&]{
                    ComPtr<ID3D11Buffer> current;ctx->VSGetConstantBuffers(2,1,&current);
                    std::vector<unsigned char> data;
                    require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),ctx.Get(),current.Get(),data)) &&
                            data.size()==1280,"matched projection readback");
                    float out[80][4];memcpy(out,data.data(),sizeof(out));
                    for(int i:{6,10,14})require(std::abs(out[i][0]-.76733f)<1e-5f &&
                        std::abs(out[i+1][1]-.76733f)<1e-5f,"both weapon focal axes match world");
                    require(std::abs(out[10][3]-.076733f)<1e-5f && std::abs(out[15][3]+.153466f)<1e-5f &&
                        out[13][3]==-600,"project translations and preserve weapon depth");
                });
            }
            {
                float inst[16][4]{},bones[24][4]{};
                unsigned base=3;memcpy(inst[12],&base,4);
                bones[21][0]=bones[22][1]=bones[23][2]=1;
                bones[21][3]=.12f;bones[22][3]=-.12f;bones[23][3]=-.28f;
                auto bind=[&](UINT slot,void* bytes,UINT length) {
                    D3D11_BUFFER_DESC bd{};bd.ByteWidth=length;bd.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                    if(slot){bd.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;bd.StructureByteStride=16;}
                    D3D11_SUBRESOURCE_DATA init{};init.pSysMem=bytes;
                    ComPtr<ID3D11Buffer> buffer;ComPtr<ID3D11ShaderResourceView> resource;
                    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};sd.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
                    sd.Format=slot?DXGI_FORMAT_UNKNOWN:DXGI_FORMAT_R32G32B32A32_FLOAT;sd.Buffer.NumElements=length/16;
                    require(SUCCEEDED(device->CreateBuffer(&bd,&init,&buffer)) &&
                        SUCCEEDED(device->CreateShaderResourceView(buffer.Get(),&sd,&resource)),"grip data");
                    auto* srv=resource.Get();ctx->VSSetShaderResources(slot,1,&srv);
                };
                bind(0,inst,sizeof(inst));bind(2,bones,sizeof(bones));
                for(float sign:{-1.f,1.f}) {
                    auto roll=head;roll.x={0,sign,0,0};roll.y={-sign,0,0,0};roll.o={.25f,-.2f,-.55f,1};
                    probe.SetMotion(roll,true,.76733f);
                    probe.Run([&]{
                        ComPtr<ID3D11Buffer> current;ctx->VSGetConstantBuffers(2,1,&current);
                        std::vector<unsigned char> data;
                        require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),ctx.Get(),current.Get(),data)) &&
                            data.size()==1280,"model grip readback");
                        float out[80][4];memcpy(out,data.data(),sizeof(out));
                        auto at=[&](int i){return out[i][0]*.12f-out[i][1]*.155f-out[i][2]*.31f+out[i][3];};
                        require(std::abs(at(2)-.25f)<1e-5f && std::abs(at(3)+.2f)<1e-5f &&
                            std::abs(at(4)+.55f)<1e-5f,"roll preserves model grip");
                    },false,true);
                }
                for(float pitch:{-.5f,.5f}) {
                    float rows[128][4]{};
                    rows[2][0]=1;rows[3][1]=rows[4][2]=std::cos(pitch);
                    rows[3][2]=-std::sin(pitch);rows[4][1]=std::sin(pitch);
                    rows[6][0]=rows[7][1]=1;rows[9][2]=-1;rows[13][3]=-600;
                    ctx->UpdateSubresource(native,0,nullptr,rows,0,0);
                    auto aim=head;aim.o={.2f,-.15f,-.45f,1};
                    probe.SetMotion(aim,true,.76733f,true);
                    probe.Run([&]{
                        ComPtr<ID3D11Buffer> current;ctx->VSGetConstantBuffers(2,1,&current);
                        std::vector<unsigned char> data;
                        require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),ctx.Get(),current.Get(),data)) &&
                            data.size()==1280,"pitch readback");
                        float out[80][4];memcpy(out,data.data(),sizeof(out));
                        require(std::abs(out[3][2])<1e-5f && std::abs(out[4][2]+1)<1e-5f &&
                            std::abs(out[3][3]-.005f)<1e-5f,"native pitch leaves controller orientation and grip intact");
                    },false,true);
                }
                for(float size:{.8f,1.2f}) {
                    bones[21][0]=bones[22][1]=bones[23][2]=size;
                    bind(2,bones,sizeof(bones));
                    probe.NextFrame();
                    auto aim=head;aim.o={.2f,-.15f,-.45f,1};
                    probe.SetMotion(aim,true,.76733f,true);
                    probe.Run([&]{
                        ComPtr<ID3D11Buffer> current;ctx->VSGetConstantBuffers(2,1,&current);
                        std::vector<unsigned char> data;
                        require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),ctx.Get(),current.Get(),data)) &&
                            data.size()==1280,"scaled weapon readback");
                        float out[80][4];memcpy(out,data.data(),sizeof(out));
                        require(std::abs(out[2][0]*size+1)<1e-5f &&
                            std::abs(out[2][0]*.12f+out[2][3]-.2f)<1e-5f,"scaled grip retains size and anchor");
                    },false,true);
                }
                bones[21][0]=bones[22][1]=bones[23][2]=1;
                bind(2,bones,sizeof(bones));
                {
                    float glove[336][4]{};
                    for(int joint:{37,83}) {
                        auto* m=glove+3*(joint+1);
                        m[0][0]=m[1][1]=m[2][2]=1;
                        m[1][3]=-1.053f;m[2][3]=-.683f;
                    }
                    memcpy(glove[333],bones[21],3*sizeof(bones[0]));
                    memcpy(glove[183],bones[21],3*sizeof(bones[0]));
                    glove[183][3]+=.00042f;glove[184][3]+=.00329f;glove[185][3]-=.05727f;
                    bind(2,glove,sizeof(glove));
                    auto aim=head;aim.o={.2f,-.15f,-.45f,1};
                    probe.SetMotion(aim,true,.76733f,true);
                    for(bool right:{false,true})probe.TrackWrist([&]{
                        ComPtr<ID3D11Buffer> cb;ctx->VSGetConstantBuffers(2,1,&cb);
                        std::vector<unsigned char> data;
                        require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),ctx.Get(),cb.Get(),data)) &&
                            data.size()==1280,"wrist readback");
                        float out[80][4];memcpy(out,data.data(),sizeof(out));
                        require(std::abs(out[2][3]-(right?.705f:-.305f))<.001f,"shared wrist anchor");
                    },aim,.76733f,right);
                    glove[114][3]=-.785f;glove[115][3]=-1.893f;glove[116][3]=-.183f;
                    bind(2,glove,sizeof(glove));
                    probe.TrackWrist([&]{
                        ComPtr<ID3D11Buffer> cb;ctx->VSGetConstantBuffers(2,1,&cb);
                        std::vector<unsigned char> data;
                        require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),ctx.Get(),cb.Get(),data)) &&
                            data.size()==1280,"officer wrist readback");
                        float out[80][4];memcpy(out,data.data(),sizeof(out));
                        require(std::abs(out[2][0]-.841f)<.001f &&
                            std::abs(out[2][3]-.28f*out[2][0]-.84f*out[2][1]+.1f*out[2][2]-.2f)<.001f,
                            "parked officer hand follows controller");
                    },aim,.76733f,false,true);
                    probe.stowed=true;
                    probe.Run([&]{
                        ComPtr<ID3D11Buffer> current;ctx->VSGetConstantBuffers(2,1,&current);
                        std::vector<unsigned char> data;
                        require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),ctx.Get(),current.Get(),data)) &&
                            data.size()==1280,"stowed blaster readback");
                        float out[80][4];memcpy(out,data.data(),sizeof(out));
                        require(out[6][0]==0 && out[2][0]==1,"stowed blaster hidden");
                    },false,true);
                    probe.SupportHand([&]{
                        ComPtr<ID3D11Buffer> current;ctx->VSGetConstantBuffers(2,1,&current);
                        std::vector<unsigned char> data;
                        require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),ctx.Get(),current.Get(),data)) &&
                            data.size()==1280,"support hand readback");
                        float out[80][4];memcpy(out,data.data(),sizeof(out));
                        require(std::abs(out[2][0]+1)<1e-5f && std::abs(out[2][3]-.32f)<1e-5f &&
                            std::abs(out[3][3]-.005f)<1e-5f,"support hand uses weapon transform");
                        require(out[6][0]>.7f,"glove remains visible");
                    });
                    probe.stowed=false;
                    BF2VR::RightGloveTrim::values[1][5]=-40;
                    auto checkGrip=[&](float z){
                        ComPtr<ID3D11Buffer> current;ctx->VSGetConstantBuffers(2,1,&current);
                        std::vector<unsigned char> data;
                        require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),ctx.Get(),current.Get(),data)) &&
                            data.size()==1280,"grip adjustment readback");
                        float out[80][4];memcpy(out,data.data(),sizeof(out));
                        require(std::abs(out[4][3]-z)<1e-5f,"right grip adjustment isolated");
                    };
                    probe.EquippedHand([&]{checkGrip(-.72f);});
                    probe.SupportHand([&]{checkGrip(-.76f);});
                    probe.EquippedHand([&]{checkGrip(-.76f);},true);
                    probe.SupportHand([&]{checkGrip(-.76f);},true);
                    BF2VR::RightGloveTrim::values[1][5]=BF2VR::RightGloveTrim::defaults[1][5];
                    bind(2,bones,sizeof(bones));
                }
                // Unknown weapon and attachment layouts use the same native grip.
                probe.NextFrame();
                D3D11_TEXTURE2D_DESC td{};td.Width=td.Height=4;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
                td.Format=DXGI_FORMAT_R10G10B10A2_UNORM;td.BindFlags=D3D11_BIND_RENDER_TARGET;
                ComPtr<ID3D11Texture2D> rt;ComPtr<ID3D11RenderTargetView> target;
                require(SUCCEEDED(device->CreateTexture2D(&td,nullptr,&rt)) &&
                        SUCCEEDED(device->CreateRenderTargetView(rt.Get(),nullptr,&target)),"extra target");
                auto* render=target.Get();ctx->OMSetRenderTargets(1,&render,nullptr);
                auto bd=b;bd.BindFlags=D3D11_BIND_VERTEX_BUFFER;
                ComPtr<ID3D11Buffer> vb;require(SUCCEEDED(device->CreateBuffer(&bd,nullptr,&vb)),"extra vertices");
                auto* stream=vb.Get();UINT offset=0;
                float rows[128][4]{};
                rows[2][0]=rows[3][1]=rows[4][2]=rows[6][0]=rows[7][1]=1;
                rows[9][2]=-1;rows[13][3]=-600;
                ctx->UpdateSubresource(native,0,nullptr,rows,0,0);
                for(UINT stride:{40u,52u})for(int type:{0,1,2,3}) {
                    if(type==3){auto shift=head;shift.o.x=-.06f;probe.SetMotion(shift);}
                    else {auto aim=head;aim.o.x=.2f;probe.SetMotion(aim,true,.76733f,true);}
                    ctx->IASetVertexBuffers(0,1,&stream,&stride,&offset);
                    bones[21][0]=bones[23][2]=type==1?1.f:-1.f;
                    bones[22][3]=type==2?-1.4f:-.12f;
                    bind(2,bones,sizeof(bones));
                    int calls=0;
                    require(probe.TryExtra([&]{
                        ++calls;
                        ComPtr<ID3D11Buffer> current;ctx->VSGetConstantBuffers(2,1,&current);
                        std::vector<unsigned char> data;
                        require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),ctx.Get(),current.Get(),data)) &&
                                data.size()==1280,"extra camera readback");
                        float out[80][4];memcpy(out,data.data(),sizeof(out));
                        if(type==0)require(std::abs(out[6][0]-.76733f)<1e-5f &&
                            std::abs(out[2][3]-.08f)<1e-5f,"extra grip and square projection");
                        else if(type==3)require(std::abs(out[2][3]+.06f)<1e-5f && out[6][0]==1,
                            "desktop preview shifts grip without changing projection");
                        else require(!memcmp(out,rows,sizeof(out)),"unrelated skeleton retains original camera");
                    },type==3) && calls==1,"extra drawn once");
                }
                ctx->OMSetRenderTargets(0,nullptr,nullptr);stream=nullptr;UINT zero=0;
                ctx->IASetVertexBuffers(0,1,&stream,&zero,&zero);
                ID3D11ShaderResourceView* empty=nullptr;
                ctx->VSSetShaderResources(0,1,&empty);ctx->VSSetShaderResources(2,1,&empty);
            }
            native=nullptr;ctx->VSSetConstantBuffers(2,1,&native);
        }

        // Synthetic triple-buffer sequence. Raw repeats must never contaminate the other eye.
        desc.Width=32;desc.Height=16;desc.BindFlags=0;
        ComPtr<ID3D11Texture2D> stereo;
        require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&stereo)),"stereo fixture");
        auto checkFrame=[&](int eye,unsigned value,unsigned expected) {
            std::array<unsigned,512> frame{};
            frame.fill(0xff000000u|value);
            context->UpdateSubresource(stereo.Get(),0,nullptr,frame.data(),128,0);
            require(SUCCEEDED(blitter.Copy(stereo.Get(),desc.Format,target.Get(),32,16,1.f,nullptr,false,eye)),"guarded copy");
            BF2VR::EyePixels result;
            require(SUCCEEDED(BF2VR::ReadEyePixels(device.Get(),context.Get(),target.Get(),result)) &&
                    result.rgb.front()==expected,"stale frame selection");
        };
        checkFrame(0,10,10);checkFrame(1,20,20);checkFrame(0,30,30);
        checkFrame(1,10,20);checkFrame(0,20,30);
        checkFrame(1,40,40);checkFrame(0,50,50);
        checkFrame(0,20,20); // broken cadence resets history
        checkFrame(1,50,50);checkFrame(0,50,50);checkFrame(1,50,50);
        D3D11_TEXTURE2D_DESC hdrDesc{};hdrDesc.Width=2;hdrDesc.Height=1;
        hdrDesc.MipLevels=hdrDesc.ArraySize=1;hdrDesc.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;hdrDesc.SampleDesc.Count=1;
        const std::array<unsigned short,8> hdrPixels{0x3c00,0,0,0x3800,0,0x3c00,0,0};
        D3D11_SUBRESOURCE_DATA hdrData{hdrPixels.data(),16,0};
        ComPtr<ID3D11Texture2D> hdr;
        require(SUCCEEDED(device->CreateTexture2D(&hdrDesc,&hdrData,&hdr)), "HDR HUD sample texture");
        require(SUCCEEDED(blitter.Copy(hdr.Get(),hdrDesc.Format,target.Get(),32,16)), "HDR to RGBA preview conversion");
        BF2VR::EyePixels hdrReadback;
        require(SUCCEEDED(BF2VR::ReadEyePixels(device.Get(),context.Get(),target.Get(),hdrReadback)), "converted HDR alpha readback");
        require(hdrReadback.rgb[(8*32+4)*3]==255 && hdrReadback.alpha[8*32+4]==128 &&
                hdrReadback.rgb[(8*32+27)*3+1]==255 && hdrReadback.alpha[8*32+27]==0,
                "native HUD-format conversion preserves fractional and zero alpha");
        {
            auto d=hdrDesc;d.Width=32;d.Height=16;d.Format=DXGI_FORMAT_R11G11B10_FLOAT;
            std::array<unsigned,512> edge{};
            for(int y=0;y<16;++y)for(int x=0;x<32;++x)
                if(x>8+y)edge[y*32+x]=960u|(960u<<11)|(480u<<22);
            D3D11_SUBRESOURCE_DATA data{edge.data(),128,0};
            ComPtr<ID3D11Texture2D> scene;
            require(SUCCEEDED(device->CreateTexture2D(&d,&data,&scene)),"AA edge texture");
            BF2VR::EyePixels samples[3];
            for(int k=0;k<3;++k)
                require(blitter.Copy(scene.Get(),d.Format,target.Get(),32,16,1,nullptr,false,-2,nullptr,1,0,k==1)==S_OK &&
                    SUCCEEDED(BF2VR::ReadEyePixels(device.Get(),context.Get(),target.Get(),samples[k])),"AA toggle draw");
            require(samples[0].rgb==samples[2].rgb && samples[0].rgb!=samples[1].rgb &&
                samples[1].rgb[0]==0 && samples[1].rgb[90]==samples[0].rgb[90],"AA softens edge, preserves flats and restores baseline");
            BF2VR::EyePixels sharp;
            require(blitter.Copy(scene.Get(),d.Format,target.Get(),32,16,1,nullptr,false,-2,nullptr,1,0,false,true)==S_OK &&
                SUCCEEDED(BF2VR::ReadEyePixels(device.Get(),context.Get(),target.Get(),sharp)) &&
                sharp.rgb[9*3]>samples[0].rgb[9*3] && sharp.rgb[90]==samples[0].rgb[90] &&
                sharp.rgb[0]==0,"Sharpen increases edge contrast and preserves flats");
        }
        require(blitter.Copy(hdr.Get(),hdrDesc.Format,target.Get(),32,16)==S_OK,"restore HUD fixture after AA");
        D3D11_TEXTURE2D_DESC hudDesc{};hudDesc.Width=32;hudDesc.Height=16;hudDesc.MipLevels=hudDesc.ArraySize=1;
        hudDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;hudDesc.SampleDesc.Count=1;hudDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        std::vector<unsigned> hudPixels(32*16,0x800000ff);D3D11_SUBRESOURCE_DATA hudData{hudPixels.data(),32*4,0};
        ComPtr<ID3D11Texture2D> hudTexture;ComPtr<ID3D11ShaderResourceView> hudSource;
        require(SUCCEEDED(device->CreateTexture2D(&hudDesc,&hudData,&hudTexture)) &&
                SUCCEEDED(device->CreateShaderResourceView(hudTexture.Get(),nullptr,&hudSource)), "HUD transform fixture");
        BF2VR::HudTransform hud;
        require(SUCCEEDED(hud.Initialize(device.Get(),context.Get())), "HUD GPU transform initialized");
        const std::string identity=R"(Texture2D image:register(t0);SamplerState linearClamp:register(s0);
struct Vertex {float4 position:SV_Position;float2 uv:TEXCOORD0;};
float4 PS(Vertex v):SV_Target{return image.Sample(linearClamp,v.uv);})";
        std::string shaderErrors;
        require(SUCCEEDED(hud.SetShader(identity,shaderErrors)), "HUD identity shader compiles");
        ID3D11ShaderResourceView* processed=nullptr;
        auto readProcessed=[&]() {
            require(SUCCEEDED(hud.Apply(hudSource.Get(),&processed)) && processed!=hudSource.Get(), "selected HUD copied into separate texture");
            ComPtr<ID3D11Resource> resource;processed->GetResource(&resource);
            ComPtr<ID3D11RenderTargetView> processedTarget;
            require(SUCCEEDED(device->CreateRenderTargetView(resource.Get(),nullptr,&processedTarget)), "processed HUD readback view");
            BF2VR::EyePixels pixels;require(SUCCEEDED(BF2VR::ReadEyePixels(device.Get(),context.Get(),processedTarget.Get(),pixels)), "processed HUD readback");
            return pixels;
        };
        auto identityPixels=readProcessed();
        require(identityPixels.rgb[0]==255 && identityPixels.alpha[0]==128, "HUD pass-through preserves colour and alpha");
        require(FAILED(hud.SetShader("invalid shader",shaderErrors)), "bad HUD reload rejected");
        auto retainedPixels=readProcessed();require(retainedPixels.rgb==identityPixels.rgb && retainedPixels.alpha==identityPixels.alpha,
                "failed shader reload preserves previous working shader");
        const std::string compact=R"(Texture2D image:register(t0);SamplerState linearClamp:register(s0);
struct Vertex {float4 position:SV_Position;float2 uv:TEXCOORD0;};
float4 PS(Vertex v):SV_Target {float2 p=(v.uv-.5)/.5+.5;if(any(p<0)||any(p>1))return 0;return image.Sample(linearClamp,p);})";
        require(SUCCEEDED(hud.SetShader(compact,shaderErrors)), "compact HUD shader compiles");
        auto compactPixels=readProcessed();require(compactPixels.alpha[0]==0 && compactPixels.alpha[8*32+16]==128,
                "compact HUD has transparent outer area and preserved centre alpha");
        std::vector<unsigned> anchorPixels(32*16);
        anchorPixels[4*32+29]=0x80008000;
        D3D11_SUBRESOURCE_DATA anchorData{anchorPixels.data(),32*4,0};
        ComPtr<ID3D11Texture2D> anchorTexture;
        ComPtr<ID3D11ShaderResourceView> anchorView;
        require(SUCCEEDED(device->CreateTexture2D(&hudDesc,&anchorData,&anchorTexture)) &&
                SUCCEEDED(device->CreateShaderResourceView(anchorTexture.Get(),nullptr,&anchorView)),
                "final-position anchor overlay fixture");
        require(SUCCEEDED(hud.Apply(hudSource.Get(),&processed,anchorView.Get())),
                "compose fixed HUD and final-position anchors");
        BF2VR::EyePixels combined;
        const size_t markerPixel=4*32+29, statusPixel=8*32+16;
        require(SUCCEEDED(BF2VR::ReadEyePixels(device.Get(),context.Get(),hud.Target(),combined)) &&
                combined.rgb[markerPixel*3+1]==128 && combined.alpha[markerPixel]==128 &&
                combined.rgb[statusPixel*3]==255 && combined.alpha[statusPixel]==128 && combined.alpha[0]==0,
                "anchored icon stays outside the reduced HUD while native status color and alpha remain intact");
        BF2VR::EyePixels untouchedWorld;
        require(SUCCEEDED(BF2VR::ReadEyePixels(device.Get(),context.Get(),target.Get(),untouchedWorld)) &&
                untouchedWorld.rgb==hdrReadback.rgb && untouchedWorld.alpha==hdrReadback.alpha,
                "HUD transform leaves existing world render target pixels unchanged");
        // Reproduce producer/consumer ordering: binding can precede UI rendering.
        D3D11_TEXTURE2D_DESC lateDesc=hudDesc;lateDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> lateTexture;ComPtr<ID3D11ShaderResourceView> lateSource;ComPtr<ID3D11RenderTargetView> lateTarget;
        require(SUCCEEDED(device->CreateTexture2D(&lateDesc,nullptr,&lateTexture)) &&
                SUCCEEDED(device->CreateShaderResourceView(lateTexture.Get(),nullptr,&lateSource)) &&
                SUCCEEDED(device->CreateRenderTargetView(lateTexture.Get(),nullptr,&lateTarget)), "late-produced UI texture");
        require(SUCCEEDED(hud.SetShader(identity,shaderErrors)), "identity for production-order test");
        const float empty[4]={0,0,0,0};context->ClearRenderTargetView(lateTarget.Get(),empty);
        auto* earlyBinding=lateSource.Get();context->PSSetShaderResources(1,1,&earlyBinding);
        require(SUCCEEDED(hud.Apply(lateSource.Get(),&processed)), "old early binding-time copy");
        BF2VR::EyePixels earlyPixels;
        require(SUCCEEDED(BF2VR::ReadEyePixels(device.Get(),context.Get(),hud.Target(),earlyPixels)) && earlyPixels.alpha[0]==0,
                "early copy demonstrably contains empty transparent UI");
        const float produced[4]={1,0,0,.5f};context->ClearRenderTargetView(lateTarget.Get(),produced);
        auto* worldTarget=target.Get();context->OMSetRenderTargets(1,&worldTarget,nullptr);
        {
            BF2VR::HudDrawBinding drawBinding;
            require(drawBinding.Prepare(context.Get(),hud,lateTexture.Get(),1)==S_OK, "transform prepared at consuming draw");
            ComPtr<ID3D11ShaderResourceView> bound;context->PSGetShaderResources(1,1,&bound);
            require(bound.Get()!=lateSource.Get(), "replacement bound only during consumer scope");
            BF2VR::EyePixels latePixels;
            require(SUCCEEDED(BF2VR::ReadEyePixels(device.Get(),context.Get(),hud.Target(),latePixels)) &&
                    latePixels.rgb[0]==255 && latePixels.alpha[0]==128,
                    "draw-time processing sees UI populated after binding");
        }
        ComPtr<ID3D11ShaderResourceView> restoredHud;context->PSGetShaderResources(1,1,&restoredHud);
        require(restoredHud.Get()==lateSource.Get(), "native shader resource restored after consuming draw");
        {
            BF2VR::HudDrawBinding unrelated;
            require(unrelated.Prepare(context.Get(),hud,lateTexture.Get(),2)==S_FALSE, "unrelated shader slot stays unchanged");
        }
        auto* producerTarget=lateTarget.Get();context->OMSetRenderTargets(1,&producerTarget,nullptr);
        {
            BF2VR::HudDrawBinding producerBinding;
            require(producerBinding.Prepare(context.Get(),hud,lateTexture.Get(),1)==S_FALSE, "producer pass is not redirected");
        }
        context->OMSetRenderTargets(0,nullptr,nullptr);
        context->ClearRenderTargetView(lateTarget.Get(),empty);
        require(SUCCEEDED(hud.SetShader(BF2VR::BuildMenuShader(.25f),shaderErrors)), "production menu/cursor shader compiles");
        auto readCursor=[&]() {
            require(SUCCEEDED(hud.Apply(lateSource.Get(),&processed)), "menu cursor composite");
            BF2VR::EyePixels pixels;require(SUCCEEDED(BF2VR::ReadEyePixels(device.Get(),context.Get(),hud.Target(),pixels)), "cursor pixel readback");return pixels;
        };
        const std::array<float,4> hiddenPointer{-1,-1,0,0};
        require(SUCCEEDED(hud.SetCursor(hiddenPointer.data())), "hide software cursor constants");
        auto noCursor=readCursor();
        require(std::all_of(noCursor.alpha.begin(),noCursor.alpha.end(),[](auto a){return a==0;}), "hidden cursor leaves transparent UI unchanged");
        D3D11_BUFFER_DESC cbDesc{};cbDesc.ByteWidth=16;cbDesc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        ComPtr<ID3D11Buffer> nativeConstants;require(SUCCEEDED(device->CreateBuffer(&cbDesc,nullptr,&nativeConstants)), "native constant buffer fixture");
        auto* nativeBuffer=nativeConstants.Get();context->PSSetConstantBuffers(0,1,&nativeBuffer);
        const std::array<float,4> visiblePointer{.125f,.125f,.25f,.5f};
        require(SUCCEEDED(hud.SetCursor(visiblePointer.data())), "physical pointer upload");
        auto withCursor=readCursor();
        const size_t black=(3*32+4),white=(6*32+5);
        require(withCursor.alpha[black]==255 && withCursor.rgb[black*3]==0 &&
                withCursor.alpha[white]==255 && withCursor.rgb[white*3]==255 && withCursor.rgb[white*3+1]==255 &&
                withCursor.alpha[0]==0, "cursor outline/fill visible with transparent surroundings, including outside scaled panel");
        ComPtr<ID3D11Buffer> restoredConstants;context->PSGetConstantBuffers(0,1,&restoredConstants);
        require(restoredConstants.Get()==nativeConstants.Get(), "software cursor preserves native game pixel constants");
        const std::array<unsigned,4> markerFixture{7,19,42,99};
        D3D11_BUFFER_DESC markerDesc{};markerDesc.ByteWidth=sizeof(markerFixture);markerDesc.Usage=D3D11_USAGE_DEFAULT;markerDesc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA markerInitial{};markerInitial.pSysMem=markerFixture.data();ComPtr<ID3D11Buffer> markerBuffer;
        require(SUCCEEDED(device->CreateBuffer(&markerDesc,&markerInitial,&markerBuffer)), "marker buffer fixture");
        ID3D11Buffer* markerBound=markerBuffer.Get();UINT markerStride=4,markerOffset=0;context->IASetVertexBuffers(0,1,&markerBound,&markerStride,&markerOffset);
        std::vector<unsigned char> markerBytes;
        require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),context.Get(),markerBuffer.Get(),markerBytes)) && markerBytes.size()==sizeof(markerFixture) && !memcmp(markerBytes.data(),markerFixture.data(),sizeof(markerFixture)), "bounded geometry readback preserves native data");
        ComPtr<ID3D11Buffer> markerRestored;context->IAGetVertexBuffers(0,1,&markerRestored,&markerStride,&markerOffset);
        require(markerRestored.Get()==markerBuffer.Get() && markerStride==4 && markerOffset==0, "geometry inspection leaves native vertex bindings unchanged");
        require(FAILED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),context.Get(),nullptr,markerBytes)) && markerBytes.empty(), "missing diagnostic buffer rejected without stale data");
        D3D11_TEXTURE2D_DESC markerTargetDesc{};markerTargetDesc.Width=640;markerTargetDesc.Height=480;markerTargetDesc.MipLevels=markerTargetDesc.ArraySize=1;
        markerTargetDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;markerTargetDesc.SampleDesc.Count=1;markerTargetDesc.BindFlags=D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> markerTarget;ComPtr<ID3D11RenderTargetView> markerRTV;
        require(SUCCEEDED(device->CreateTexture2D(&markerTargetDesc,nullptr,&markerTarget)) && SUCCEEDED(device->CreateRenderTargetView(markerTarget.Get(),nullptr,&markerRTV)), "marker capture UI target fixture");
        auto* markerRT=markerRTV.Get();context->OMSetRenderTargets(1,&markerRT,nullptr);
        D3D11_DEPTH_STENCIL_DESC markerDepthDesc{};markerDepthDesc.DepthEnable=FALSE;ComPtr<ID3D11DepthStencilState> markerDepth;
        require(SUCCEEDED(device->CreateDepthStencilState(&markerDepthDesc,&markerDepth)), "marker depth fixture");context->OMSetDepthStencilState(markerDepth.Get(),0);
        D3D11_BLEND_DESC markerBlendDesc{};auto& markerBlendRT=markerBlendDesc.RenderTarget[0];markerBlendRT.BlendEnable=TRUE;
        markerBlendRT.SrcBlend=markerBlendRT.SrcBlendAlpha=D3D11_BLEND_ONE;markerBlendRT.DestBlend=markerBlendRT.DestBlendAlpha=D3D11_BLEND_ZERO;
        markerBlendRT.BlendOp=markerBlendRT.BlendOpAlpha=D3D11_BLEND_OP_ADD;markerBlendRT.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        ComPtr<ID3D11BlendState> markerBlend;require(SUCCEEDED(device->CreateBlendState(&markerBlendDesc,&markerBlend)), "marker blend fixture");context->OMSetBlendState(markerBlend.Get(),nullptr,~0u);
        const auto markerFolder=std::filesystem::temp_directory_path()/("BF2VR-GeometryRegression-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
        {
            const auto dir=std::filesystem::path(markerFolder.string()+"-weapon");
            D3D11_VIEWPORT vp{0,0,640,480,0,1}; context->RSSetViewports(1,&vp);
            auto cbDesc=markerDesc;cbDesc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            cbDesc.ByteWidth=2048;
            ComPtr<ID3D11Buffer> cb;
            require(SUCCEEDED(device->CreateBuffer(&cbDesc,nullptr,&cb)),"weapon constants");
            using Audit=BF2VR::MarkerGeometryAudit;
            Audit::Request(dir,true);Audit::Present(device.Get(),context.Get());
            Audit::Draw(context.Get(),2,46089,1,0,0,0); // no camera
            context->VSSetConstantBuffers(2,1,cb.GetAddressOf());
            std::array<unsigned,512> payload{};
            payload[0]=7;
            context->UpdateSubresource(cb.Get(),0,nullptr,payload.data(),0,0);
            Audit::Draw(context.Get(),2,777,1,12,0,0);
            payload[0]=19;
            context->UpdateSubresource(cb.Get(),0,nullptr,payload.data(),0,0);
            Audit::Draw(context.Get(),2,888,1,12,0,0);
            context->Flush();
            for(unsigned i=0;i<100 && !std::filesystem::exists(dir/"draws.csv");++i) {
                Audit::Present(device.Get(),context.Get());Sleep(1);
            }
            std::ifstream draws(dir/"draws.csv");std::string line;
            std::getline(draws,line);std::getline(draws,line);
            require(line.starts_with("0,2,777,1,"),"unfamiliar mesh with camera captured");
            std::getline(draws,line);
            require(line.starts_with("1,2,888,1,") && !std::getline(draws,line),"second camera captured");
            draws.close();
            for(int index=0;index<2;++index) {
                std::ifstream raw(dir/("buffer-"+std::to_string(index)+".bin"),std::ios::binary);
                unsigned value=0;raw.read(reinterpret_cast<char*>(&value),sizeof(value));
                require(raw && value==markerFixture[index],"per-draw camera constants preserved");
            }
            ID3D11Buffer* empty=nullptr;context->VSSetConstantBuffers(2,1,&empty);
            for(const auto& entry:std::filesystem::directory_iterator(dir))if(entry.is_regular_file())std::filesystem::remove(entry.path());
            std::filesystem::remove(dir);
        }
        BF2VR::MarkerGeometryAudit::Request(markerFolder);BF2VR::MarkerGeometryAudit::Present(device.Get(),context.Get());
        BF2VR::MarkerGeometryAudit::Draw(context.Get(),1,6,1,12,-3,0);
        const std::array<unsigned,4> laterMarkerData{100,200,300,400};context->UpdateSubresource(markerBuffer.Get(),0,nullptr,laterMarkerData.data(),0,0);context->Flush();
        for(unsigned wait=0;wait<100 && !std::filesystem::exists(markerFolder/"draws.csv");++wait) { BF2VR::MarkerGeometryAudit::Present(device.Get(),context.Get());Sleep(1); }
        std::ifstream markerCSV(markerFolder/"draws.csv");std::string markerHeader,markerRow;std::getline(markerCSV,markerHeader);std::getline(markerCSV,markerRow);markerCSV.close();
        require(markerRow.starts_with("0,1,6,1,12,-3,0,") && std::count(markerRow.begin(),markerRow.end(),'"')==4 && markerHeader.find("vsCBs,psTextures")!=std::string::npos, "one-frame geometry capture retains draw offsets and valid quoted metadata columns");
        auto readCapturedVertex=[&](const std::filesystem::path& destination,const std::string& row) {
            std::istringstream columns(row);std::string token;for(unsigned i=0;i<=12;++i)std::getline(columns,token,',');
            const int id=std::stoi(token);std::ifstream file(destination/("buffer-"+std::to_string(id)+".bin"),std::ios::binary);
            std::vector<char> data{std::istreambuf_iterator<char>(file),{}};
            require(data.size()==sizeof(markerFixture) && !memcmp(data.data(),markerFixture.data(),sizeof(markerFixture)),"draw-time snapshot retains bytes before later buffer overwrite");
        };
        readCapturedVertex(markerFolder,markerRow);
        context->IAGetVertexBuffers(0,1,&markerRestored,&markerStride,&markerOffset);
        require(markerRestored.Get()==markerBuffer.Get(), "complete geometry capture preserves vertex binding");
        for(const auto& entry:std::filesystem::directory_iterator(markerFolder))if(entry.is_regular_file())std::filesystem::remove(entry.path());
        std::filesystem::remove(markerFolder);
        ComPtr<ID3D11DeviceContext> markerDeferred;require(SUCCEEDED(device->CreateDeferredContext(0,&markerDeferred)),"deferred context fixture");
        context->UpdateSubresource(markerBuffer.Get(),0,nullptr,markerFixture.data(),0,0);
        markerDeferred->OMSetRenderTargets(1,&markerRT,nullptr);markerDeferred->OMSetDepthStencilState(markerDepth.Get(),0);markerDeferred->OMSetBlendState(markerBlend.Get(),nullptr,~0u);
        markerDeferred->IASetVertexBuffers(0,1,&markerBound,&markerStride,&markerOffset);
        const auto deferredFolder=std::filesystem::path(markerFolder.string()+"-deferred");
        BF2VR::MarkerGeometryAudit::Request(deferredFolder);BF2VR::MarkerGeometryAudit::Present(device.Get(),context.Get());
        BF2VR::MarkerGeometryAudit::Draw(markerDeferred.Get(),1,6,1,0,0,0);
        ComPtr<ID3D11CommandList> markerCommands;require(SUCCEEDED(markerDeferred->FinishCommandList(FALSE,&markerCommands)),"deferred capture commands finish");
        context->ExecuteCommandList(markerCommands.Get(),TRUE);
        context->UpdateSubresource(markerBuffer.Get(),0,nullptr,laterMarkerData.data(),0,0);context->Flush();
        for(unsigned wait=0;wait<100 && !std::filesystem::exists(deferredFolder/"draws.csv");++wait) { BF2VR::MarkerGeometryAudit::Present(device.Get(),context.Get());Sleep(1); }
        std::ifstream deferredCSV(deferredFolder/"draws.csv");std::getline(deferredCSV,markerHeader);std::getline(deferredCSV,markerRow);deferredCSV.close();
        require(!markerRow.empty(),"deferred HUD geometry observed through its own pipeline state");
        readCapturedVertex(deferredFolder,markerRow);
        std::ifstream deferredContexts(deferredFolder/"contexts.csv");std::string deferredContextData{std::istreambuf_iterator<char>(deferredContexts),{}};deferredContexts.close();
        require(deferredContextData.find(",1,1,1,1")!=std::string::npos,"deferred context/device attribution retained");
        for(const auto& entry:std::filesystem::directory_iterator(deferredFolder))if(entry.is_regular_file())std::filesystem::remove(entry.path());
        std::filesystem::remove(deferredFolder);



        BF2VR::UiAnchorTransform placement;std::string anchorErrors;
        auto anchorHr=placement.Initialize(device.Get(),context.Get(),anchorErrors);if(FAILED(anchorHr))std::cerr<<anchorErrors<<'\n';
        require(SUCCEEDED(anchorHr),"native UI anchor compute shader compiles");
        std::array<float,256> nativeUI{};for(unsigned i=0;i<nativeUI.size();++i)nativeUI[i]=static_cast<float>(i)*.125f;
        nativeUI[4]=.0775193721f;nativeUI[5]=nativeUI[6]=0;nativeUI[7]=-100;
        nativeUI[8]=0;nativeUI[9]=-.185185179f;nativeUI[10]=0;nativeUI[11]=100;
        nativeUI[12]=nativeUI[13]=0;nativeUI[14]=.0337f;nativeUI[15]=99.006f;
        nativeUI[16]=nativeUI[17]=0;nativeUI[18]=.0337f;nativeUI[19]=100;
        D3D11_BUFFER_DESC uiDesc{};uiDesc.ByteWidth=sizeof(nativeUI);uiDesc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA uiInitial{};uiInitial.pSysMem=nativeUI.data();ComPtr<ID3D11Buffer> nativeUIBuffer;
        require(SUCCEEDED(device->CreateBuffer(&uiDesc,&uiInitial,&nativeUIBuffer)),"native UI constant fixture");
        std::array<float,56> uiVertices{};D3D11_BUFFER_DESC uiVBDesc{};uiVBDesc.ByteWidth=sizeof(uiVertices);uiVBDesc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA uiVBInitial{};uiVBInitial.pSysMem=uiVertices.data();ComPtr<ID3D11Buffer> uiVerticesBuffer;
        require(SUCCEEDED(device->CreateBuffer(&uiVBDesc,&uiVBInitial,&uiVerticesBuffer)),"native UI vertex fixture");
        const std::array<unsigned short,4> uiIndices{3,0,1,2};D3D11_BUFFER_DESC uiIBDesc{};uiIBDesc.ByteWidth=sizeof(uiIndices);uiIBDesc.BindFlags=D3D11_BIND_INDEX_BUFFER;
        D3D11_SUBRESOURCE_DATA uiIBInitial{};uiIBInitial.pSysMem=uiIndices.data();ComPtr<ID3D11Buffer> uiIndexBuffer;
        require(SUCCEEDED(device->CreateBuffer(&uiIBDesc,&uiIBInitial,&uiIndexBuffer)),"native UI indexed fixture");
        ComPtr<ID3D11DeviceContext1> uiContext;require(SUCCEEDED(context.As(&uiContext)),"context1 for offset-preservation fixture");
        auto* originalUI=nativeUIBuffer.Get();UINT uiFirst=0,uiCount=64;uiContext->VSSetConstantBuffers1(0,1,&originalUI,&uiFirst,&uiCount);
        context->CSSetConstantBuffers(0,1,&nativeBuffer);
        auto reducedNative=[&] {
            auto reduced=nativeUI;
            for(unsigned i=4;i<12;++i)reduced[i]*=.25f;
            return reduced;
        };
        auto evaluatePlacement=[&](float x,float y,BF2VR::UiAnchorTransform::Parameters options,UINT stride=56) {
            uiVertices.fill(0);uiVertices[0]=x;uiVertices[1]=y;
            context->UpdateSubresource(uiVerticesBuffer.Get(),0,nullptr,uiVertices.data(),0,0);
            context->UpdateSubresource(nativeUIBuffer.Get(),0,nullptr,nativeUI.data(),0,0);
            options.stride=stride;options.indexed=1;options.indexBits=16;options.indexOffset=2;
            placement.NextFrame();
            require(SUCCEEDED(placement.Prepare(nativeUIBuffer.Get(),0,64,uiVerticesBuffer.Get(),uiIndexBuffer.Get(),options)),"GPU placement preparation");
            std::vector<unsigned char> changedUI;require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),context.Get(),placement.Constant(),changedUI)) && changedUI.size()==2*sizeof(nativeUI),"test-only anchor output readback");
            std::array<float,256> result{};memcpy(result.data(),changedUI.data(),sizeof(result));
            ComPtr<ID3D11Buffer> keptVS,keptCS;UINT keptFirst=0,keptCount=0;uiContext->VSGetConstantBuffers1(0,1,&keptVS,&keptFirst,&keptCount);context->CSGetConstantBuffers(0,1,&keptCS);
            require(keptVS.Get()==nativeUIBuffer.Get() && keptFirst==0 && keptCount==64 && keptCS.Get()==nativeConstants.Get(),"GPU marker pass preserves native vertex and compute bindings");
            return result;
        };
        BF2VR::UiAnchorTransform::Parameters anchorOptions;anchorOptions.aimX=.65f;anchorOptions.aimY=-.45f;
        auto splitOptions=anchorOptions;
        splitOptions.splitLayers=1;
        auto splitMarker=evaluatePlacement(32,32,splitOptions);
        auto readNativeLayer=[&] {
            std::vector<unsigned char> data;
            require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),context.Get(),placement.Constant(),data)) &&
                    data.size()==2*sizeof(nativeUI),"read both HUD layer matrices");
            std::array<float,256> nativeLayer{};
            memcpy(nativeLayer.data(),data.data()+sizeof(nativeLayer),sizeof(nativeLayer));
            return nativeLayer;
        };
        require(splitMarker[7]==nativeUI[7] && readNativeLayer()[7]==8*nativeUI[19],
                "split marker is drawn only into the anchor overlay");
        auto splitFixed=evaluatePlacement(500,500,splitOptions);
        require(splitFixed[7]==8*nativeUI[19] && readNativeLayer()==nativeUI,
                "split fixed widgets keep their original matrices only on the native layer");
        nativeUI[7]=65;nativeUI[11]=46;
        auto anchoredMarker=evaluatePlacement(32,32,anchorOptions);
        require(std::abs(anchoredMarker[7]-65)<1e-4f && std::abs(anchoredMarker[11]-46)<1e-4f && anchoredMarker[4]==.25f*nativeUI[4] && anchoredMarker[9]==.25f*nativeUI[9],"marker root and 25-percent glyph size are written before raster clipping");
        auto objectiveIcon=evaluatePlacement(56,45.5f,anchorOptions);
        require(std::abs(objectiveIcon[7]+32*objectiveIcon[4]-(65+32*nativeUI[4]))<1e-4f &&
                std::abs(objectiveIcon[11]+32*objectiveIcon[9]-(46+32*nativeUI[9]))<1e-4f,
                "objective icon center stays at its native offset when shrunk");
        auto unitIcon=evaluatePlacement(57,18,anchorOptions,40);
        require(std::abs(unitIcon[7]+75*unitIcon[4]-(65+75*nativeUI[4]))<1e-4f &&
                std::abs(unitIcon[11]+36*unitIcon[9]-(46+36*nativeUI[9]))<1e-4f,
                "unit icon center stays at its native offset when shrunk");
        auto objectiveLetter=evaluatePlacement(25.5f,20.5f,anchorOptions,40);
        require(objectiveLetter[7]==objectiveIcon[7] && objectiveLetter[11]==objectiveIcon[11],
                "objective icon and letter use the same scale pivot");
        auto reprojectOptions=anchorOptions;reprojectOptions.worldReproject=1;reprojectOptions.worldX[2]=.1f;
        auto movedMarker=evaluatePlacement(32,32,reprojectOptions);
        require(std::abs(movedMarker[7]-75)<1e-4f && std::abs(movedMarker[11]-46)<1e-4f,"character-relative marker projection changes position without changing glyph size");
        std::vector<float> pooledConstants(262144,0);const UINT poolFirst=26928;
        memcpy(pooledConstants.data()+poolFirst*4,nativeUI.data(),sizeof(nativeUI));
        D3D11_BUFFER_DESC poolDesc{};poolDesc.ByteWidth=static_cast<UINT>(pooledConstants.size()*sizeof(float));poolDesc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA poolInitial{};poolInitial.pSysMem=pooledConstants.data();ComPtr<ID3D11Buffer> pooledUI;
        require(SUCCEEDED(device->CreateBuffer(&poolDesc,&poolInitial,&pooledUI)),"large pooled native UI constant fixture");
        BF2VR::UiAnchorTransform::Parameters poolOptions=anchorOptions;poolOptions.stride=56;poolOptions.indexed=1;poolOptions.indexBits=16;poolOptions.indexOffset=2;
        require(SUCCEEDED(placement.Prepare(pooledUI.Get(),poolFirst,64,uiVerticesBuffer.Get(),uiIndexBuffer.Get(),poolOptions)),"native UI pooled offsets beyond4096 constants accepted");
        std::vector<unsigned char> poolOutput;require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),context.Get(),placement.Constant(),poolOutput)),"pooled placement result");
        float pooledTx=0;memcpy(&pooledTx,poolOutput.data()+7*sizeof(float),sizeof(float));require(std::abs(pooledTx-65)<1e-4f,"pooled binding uses the selected native range");
        require(FAILED(placement.Prepare(pooledUI.Get(),~0u,64,uiVerticesBuffer.Get(),uiIndexBuffer.Get(),poolOptions)),"overflowing pooled offset rejected");
        nativeUI[7]=-100;nativeUI[11]=100;
        auto anchoredAim=evaluatePlacement(1287.5f,540,anchorOptions);
        require(std::abs(anchoredAim[7]-40)<1e-4f && std::abs(anchoredAim[11]+20)<1e-4f,"large aim offset stays inside the source clip volume at final size");
        nativeUI[11]=95.55555f;auto zoomReticle=evaluatePlacement(1354,515.25f,anchorOptions);
        require(std::abs(zoomReticle[11]+21.11111f)<1e-4f,"captured zoom-reticle geometry receives the same aim shift");
        nativeUI[11]=26.29629f;auto stamina=evaluatePlacement(1162.5f,496.5f,anchorOptions);
        require(stamina==reducedNative(),"central stamina bar is excluded from reticle placement");
        nativeUI[11]=100;auto fixedHUD=evaluatePlacement(349,1007,anchorOptions);
        require(fixedHUD==reducedNative(),"fixed status and minimap canvas keep their existing placement");
        nativeUI[5]=-.0548f;nativeUI[8]=-.1309f;
        auto mapOptions=anchorOptions;mapOptions.worldEnabled=BF2VR::UiAnchorTransform::WorldLayer(0,0,0,0)?1.f:0.f;
        auto rotatedMap=evaluatePlacement(0,0,mapOptions);
        require(rotatedMap==reducedNative(),"rotated minimap remains untouched outside the world overlay stage");
        nativeUI[7]=65;nativeUI[11]=46;
        auto arrowOptions=anchorOptions;arrowOptions.worldEnabled=BF2VR::UiAnchorTransform::WorldLayer(16,80,64,48)?1.f:0.f;
        auto rotatedArrow=evaluatePlacement(0,0,arrowOptions);
        require(std::abs(rotatedArrow[7]-65)<1e-4f && rotatedArrow[5]==.25f*nativeUI[5] && rotatedArrow[8]==.25f*nativeUI[8],"world arrow root is anchored while its native rotation is preserved");
        nativeUI[5]=nativeUI[8]=0;anchorOptions.aimEnabled=anchorOptions.worldEnabled=0;
        require(evaluatePlacement(32,32,anchorOptions)==reducedNative(),"unanchored geometry receives only the centered HUD scale");
        std::vector<unsigned char> untouchedUI;require(SUCCEEDED(BF2VR::MarkerGeometryAudit::ReadBuffer(device.Get(),context.Get(),nativeUIBuffer.Get(),untouchedUI)) && !memcmp(untouchedUI.data(),nativeUI.data(),sizeof(nativeUI)),"native UI source buffer remains unchanged");
#ifdef BF2VR_DIAGNOSTICS
        require(BF2VR::Timing::stats[BF2VR::Timing::CopyGPU].count.load() > 0, "asynchronous GPU timestamp sample collected");
#endif
        std::cout << "Frame blit pixel readback and pipeline restoration checks passed\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
