#include <PairCapture.h>
#include <VrOptions.h>
#include <WeaponProbe.h>
#include <FrameBlitter.h>
#include <Runtime.h>
#include <MenuInput.h>
#include <BF2Service.h>
#include <Logging.h>
#include <atomic>
#include <array>
#include <fstream>
#include <format>
#include <memory>

namespace BF2VR {
namespace {
struct Option { const wchar_t* label;const wchar_t* file;float low,high,step,initial; };
constexpr std::array options{
    Option{L"World units per metre",L"WorldUnitsPerMeter.txt",.5f,2.f,.025f,Runtime::defaultWorldUnits},
    Option{L"Menu scale",L"MenuScale.txt",.25f,1.f,.05f,Runtime::defaultMenuScale},
    Option{L"Gameplay HUD scale",L"HudScale.txt",.25f,1.f,.05f,Runtime::defaultHudScale},
    Option{L"Turn speed",L"TurnSpeed.txt",100.f,2000.f,50.f,Runtime::defaultQuestTurnSpeed},
    Option{L"Anchor crosshair and markers",nullptr,0.f,1.f,1.f,1.f},
    Option{L"Camera FOV",L"",90.f,115.f,1.f,Runtime::defaultCameraFov},
    Option{L"Horizontal scale",L"HorizontalScale.txt",1.f,1.30f,.01f,Runtime::defaultHorizontalScale},
    Option{L"Recenter headset",nullptr,0.f,0.f,0.f,0.f}
};
#ifdef BF2VR_DIAGNOSTICS
constexpr std::array effectLabels{L"Local reflections",L"Screen-space ray tracing",L"Motion blur",
    L"TAA rejection factor",L"Lens distortion",L"Depth of field blur",L"Sky lighting",L"Outdoor lighting",L"Post-process AA"};
static_assert(effectLabels.size()==std::size(Runtime::effects));

constexpr std::array gripLabels{L"Left / Right",L"Down / Up",L"Back / Forward",
    L"Pitch down / up",L"Yaw left / right",L"Roll left / right"};
constexpr std::array factions{L"Empire",L"Republic",L"Separatists",L"Rebels",L"First Order",L"Resistance"};
constexpr std::array classes{L"Assault",L"Heavy",L"Officer",L"Specialist"};
bool Available(int i) {
    if(i==Runtime::aaRow)return Runtime::aaAvailable;
    return (i==1 || i==4 || i==5) ? Runtime::postAvailable.load() : Runtime::worldAvailable.load();
}
#endif
constexpr UINT width=VrOptions::Width,height=VrOptions::Height;
std::filesystem::path folder;
std::atomic_bool visible=false;
std::atomic_int page=0;
constexpr std::array handLabels{L"Pitch",L"Yaw",L"Roll",L"Left / Right",L"Down / Up",L"Back / Forward"};
std::atomic_int handSave[3]{};
constexpr std::array handFiles{L"LeftHandCalibration.txt",L"RightHandCalibration.txt",L"RightGripCalibration.txt"};
std::atomic_int& HandAxis(int profile,int axis) {
    if(profile)return RightGloveTrim::values[profile-1][axis];
    return axis<3?LeftGloveTrim::degrees[axis]:LeftGloveTrim::millimetres[axis-3];
}
int HandDefault(int profile,int axis) {
    return profile?RightGloveTrim::defaults[profile-1][axis]:LeftGloveTrim::defaults[axis];
}
struct Adjustment {int row=-1;int delta=0;}; // zero delta restores the selected default
std::atomic<Adjustment> adjustment{Adjustment{}};
std::atomic_int selected=0;
std::atomic_bool recenter=false;
std::unique_ptr<FrameBlitter> blitter;
Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
std::wstring lastText;

float Value(int row) {
    switch(row) {
    case 0:return Runtime::worldUnitsPerMeter;
    case 1:return MenuInput::Scale();
    case 2:return Runtime::hudScale;
    case 3:return Runtime::questLookSpeed;
    case 4:return Runtime::hudAnchorsEnabled?1.f:0.f;
    case 5:return Runtime::cameraFov.load();
    case 6:return Runtime::horizontalScale.load();
    default:return 0.f;
    }
}
bool RefreshTexture(ID3D11DeviceContext* context,int row) {
    const int current=page.load();
    const bool hand=current>=3;
#ifdef BF2VR_DIAGNOSTICS
    const bool effects=current==2,weapon=current==1;
    const int id=GripProfiles::active.load();
    const auto trim=GripProfiles::Read(id);
    std::array<std::wstring,effectLabels.size()> lines;
    const int count=static_cast<int>(hand?handLabels.size():weapon?gripLabels.size():effects?effectLabels.size():options.size());
#else
    std::array<std::wstring,options.size()> lines;
    const int count=static_cast<int>(hand?handLabels.size():options.size());
#endif
    const int spacing=392/count;
    row=std::clamp(row,0,count-1);
    std::wstring text;
    const wchar_t* title=L"BF2VR OPTIONS    [Tab] Left hand";
#ifdef BF2VR_DIAGNOSTICS
    title=effects ? L"BF2VR EFFECTS    [Tab] Left hand" : L"BF2VR OPTIONS    [Tab] Weapon";
    std::wstring heading;
    if(weapon) {
        if(const auto* name=GripProfiles::WeaponName(id))heading=name;
        else if(id>=0 && size_t(id)/4<factions.size())
            heading=std::format(L"{} {}",factions[id/4],classes[id%4]);
        else heading=L"Weapon unavailable";
        heading+=GripProfiles::status<0?L"   Save failed":L"   [Tab] Effects";
        title=heading.c_str();text+=heading;
    }
#endif
    if(hand) {
        constexpr std::array headings{L"LEFT HAND   [Tab] Right hand",L"RIGHT HAND (empty)   [Tab] Grip",L"RIGHT GRIP (equipped)   [Tab] Options"};
        title=handSave[current-3]<0?L"Hand calibration save failed":headings[current-3];
        text+=title;
    }
    for(int i=0;i<count;++i) {
        if(hand) {
            lines[i]=i<3 ? std::format(L"{}     {:+d} degrees",handLabels[i],HandAxis(current-3,i).load())
                         : std::format(L"{}     {:+.1f} cm",handLabels[i],HandAxis(current-3,i).load()*.1f);
            text+=lines[i];continue;
        }
#ifdef BF2VR_DIAGNOSTICS
        if(weapon) {
            std::wstring value=L"Equip a tracked blaster";
            if(id>=0)value=i<3?std::format(L"{:+.1f} cm",trim[i]*.5f):std::format(L"{:+d} degrees",trim[i]);
            lines[i]=std::format(L"{}     {}",gripLabels[i],value);
            text+=lines[i];continue;
        }
        if(effects) {
            std::wstring state=L"Unavailable";
            if(Available(i)) {
                if(i==3)state=std::format(L"{:.2f}",Runtime::taaPercent.load()/100.f);
                else state=Runtime::effects[i] ? L"Off" : L"Game default";
            }
            lines[i]=std::format(L"{}     {}",effectLabels[i],state);
            text+=lines[i];
            continue;
        }
#endif
        const auto value=Value(i);
        std::wstring display;
        switch(i) {
        case 3: display=std::format(L"{:.0f}",value);break;
        case 4: display=value>0?L"On":L"Off";break;
        case 5: display=std::format(L"{:.0f} degrees",value);break;
        case 6: display=std::format(L"{:.0f}%",100.f*value);break;
        case 7: display=L"Enter";break;
        default: display=std::format(L"{:.3f}",value);
        }
        lines[i]=std::format(L"{}     {}",options[i].label,display);
        text+=lines[i];
    }
    text+=std::to_wstring(row);
    if(text==lastText)return true;

    HDC dc=CreateCompatibleDC(nullptr);
    if(!dc)return false;
    BITMAPINFO info{};
    info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=width;
    info.bmiHeader.biHeight=-static_cast<LONG>(height);
    info.bmiHeader.biPlanes=1;
    info.bmiHeader.biBitCount=32;
    void* pixels=nullptr;
    HBITMAP bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    HFONT font=CreateFontW(-24,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Segoe UI");
    if(!bitmap || !font) {
        if(bitmap)DeleteObject(bitmap);
        if(font)DeleteObject(font);
        DeleteDC(dc);
        return false;
    }
    auto oldBitmap=SelectObject(dc,bitmap);
    auto oldFont=SelectObject(dc,font);
    RECT rect{0,0,width,height};
    auto brush=CreateSolidBrush(RGB(22,28,38));
    FillRect(dc,&rect,brush);DeleteObject(brush);
    rect={16,65+row*spacing,width-16,61+(row+1)*spacing};
    brush=CreateSolidBrush(RGB(43,64,92));
    FillRect(dc,&rect,brush);DeleteObject(brush);
    SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,RGB(244,246,255));
    TextOutW(dc,26,16,title,lstrlenW(title));
    for(int i=0;i<count;++i)
        TextOutW(dc,28,70+i*spacing,lines[i].data(),static_cast<int>(lines[i].size()));
    constexpr wchar_t footer[]=L"Up/Down Select   Left/Right Change   R Reset   F7 Close";
    TextOutW(dc,25,476,footer,static_cast<int>(std::size(footer)-1));
    GdiFlush();
    auto* color=static_cast<uint32_t*>(pixels);
    for(UINT i=0;i<width*height;++i)color[i]|=0xff000000;
    context->UpdateSubresource(texture.Get(),0,nullptr,pixels,width*4,0);
    SelectObject(dc,oldFont);SelectObject(dc,oldBitmap);
    DeleteObject(font);DeleteObject(bitmap);DeleteDC(dc);
    lastText=std::move(text);
    return true;
}
}

void VrOptions::Initialize(const std::filesystem::path& directory) {
    folder=directory;
    for(int profile=0;profile<3;++profile) {
        std::ifstream in(folder/handFiles[profile]);
        for(int i=0;i<6;++i) {
            const int limit=i<3?180:300;
            int value=0;
            HandAxis(profile,i)=(in>>value)?std::clamp(value,-limit,limit):HandDefault(profile,i);
        }
        handSave[profile]=0;
    }
    GripProfiles::Load(folder/L"WeaponOffsets.txt");

}

bool VrOptions::Key(UINT message,WPARAM key,LPARAM flags) {
    if(!Runtime::enabled || Runtime::desktopAuditOnly || (message!=WM_KEYDOWN && message!=WM_KEYUP))return false;
    if(key==VK_F7) {
        if(message==WM_KEYDOWN && !(flags&(1ll<<30)))visible=!visible.load();
        return true;
    }
    if(!visible)return false;
    if(key==VK_TAB) {
        if(message==WM_KEYDOWN && !(flags&(1ll<<30))) {
#ifdef BF2VR_DIAGNOSTICS
            page=(page.load()+1)%6;
#else
            page=page==0?3:(page.load()+1)%6;
#endif
            selected=0;
        }
        return true;
    }
    if(page>=3 && (key=='R' || key==VK_LEFT || key==VK_RIGHT || key==VK_RETURN)) {
        if(message==WM_KEYDOWN && key!=VK_RETURN) {
            const int row=std::clamp(selected.load(),0,5);
            const int profile=page.load()-3;
            auto& value=HandAxis(profile,row);
            const int limit=row<3?180:300;
            int step=(GetKeyState(VK_SHIFT)&0x8000)?5:1;
            value=key=='R'?HandDefault(profile,row):std::clamp(value.load()+(key==VK_LEFT?-step:step),-limit,limit);
            handSave[profile]=1;
        }
        return true;
    }
#ifdef BF2VR_DIAGNOSTICS
    if(page==1 && (key=='R' || key==VK_LEFT || key==VK_RIGHT || key==VK_RETURN)) {
        if(message==WM_KEYDOWN && key!=VK_RETURN)
            GripProfiles::Adjust(GripProfiles::active,selected,key=='R'?0:key==VK_LEFT?-1:1);
        return true;
    }
    if(page==2 && (key=='R' || key==VK_LEFT || key==VK_RIGHT || key==VK_RETURN)) {
        const int i=selected;
        if(i==Runtime::aaRow && PairCapture::preview)return;
        if(message==WM_KEYDOWN && key!=VK_RETURN && (key=='R' || Available(i))) {
            if(i==3) Runtime::taaPercent=key=='R'?100:std::clamp(Runtime::taaPercent.load()+(key==VK_LEFT?-25:25),0,100);
            else Runtime::effects[i]=key=='R'?Runtime::defaultEffect(i):int(key==VK_LEFT);
        }
        return true;
    }
#endif
    if(key=='R') {
        const int row=selected;
        if(message==WM_KEYDOWN && !(flags&(1ll<<30)) && row<7)
            adjustment.store({row,0});
        return true;
    }
    if(key!=VK_UP && key!=VK_DOWN && key!=VK_LEFT && key!=VK_RIGHT && key!=VK_RETURN)return false;
    if(message==WM_KEYUP)return true;
    const int row=selected;
    int count=static_cast<int>(options.size());
#ifdef BF2VR_DIAGNOSTICS
    if(page==1)count=static_cast<int>(gripLabels.size());
    if(page==2)count=static_cast<int>(effectLabels.size());
#endif
    if(page>=3)count=static_cast<int>(handLabels.size());
    if(key==VK_UP || key==VK_DOWN)
        selected=(row+count+(key==VK_UP?-1:1))%count;
    else if(key==VK_RETURN && row==7)recenter=true;
    else if((key==VK_LEFT || key==VK_RIGHT) && row<7)
        adjustment.store({row,key==VK_LEFT?-1:1});
    return true;
}

#ifdef BF2VR_DIAGNOSTICS
bool VrOptions::WeaponPage() {return page==1;}
#endif
bool VrOptions::HandPage() {return page>=3;}
bool VrOptions::RightPage() {return page>=4;}
bool VrOptions::IsVisible() {return visible;}

static void SaveProfile(int profile) {
    int pending=1;
    if(!handSave[profile].compare_exchange_strong(pending,0))return;
    const auto path=folder/handFiles[profile];
    auto tmp=path;tmp+=L".tmp";
    std::ofstream out(tmp);
    for(int i=0;i<6;++i)out<<HandAxis(profile,i).load()<<' ';
    out.close();
    if(!out || !MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING)) {
        pending=0;handSave[profile].compare_exchange_strong(pending,-1);
    }
}
static void SaveHand() {for(int i=0;i<3;++i)SaveProfile(i);}
bool VrOptions::Update() {
    SaveHand();
#ifdef BF2VR_DIAGNOSTICS
    if(GripProfiles::status==1)GripProfiles::Save(folder/L"WeaponOffsets.txt");
#endif
    if(recenter.exchange(false)) {
        std::lock_guard lock(Runtime::mutex);
        BF2Service::ResetCameraAnchor(true);
    }
    const auto [row,delta]=adjustment.exchange(Adjustment{});
    if(row<0)return false;
    const auto& option=options[row];
    const float value=delta==0 ? option.initial :
        std::clamp(Value(row)+delta*option.step,option.low,option.high);
    if(row==5) {
        Runtime::cameraFov=value;
        return true;
    }
    if(row==4) {
        const auto path=folder/L"EnableHudAnchors.flag";
        if(value>0) {
            std::ofstream out(path,std::ios::app);
            if(!out)Logging::Log("[VR OPTIONS] Could not enable anchors");
        }
        else {
            std::error_code error;
            std::filesystem::remove(path,error);
            if(error)Logging::Log("[VR OPTIONS] Could not remove anchor setting");
        }
        return true;
    }
    std::ofstream out(folder/option.file);
    if(!(out<<std::format("{:.3f}\n",value)))Logging::Log("[VR OPTIONS] Could not save setting");
    return true;
}

bool VrOptions::Draw(ID3D11Device* device,ID3D11DeviceContext* context,
                    ID3D11RenderTargetView* target,UINT outputWidth,UINT outputHeight) {
    if(!visible || !device || !context || !target)return false;
    try {
    if(!blitter) {
        auto pending=std::make_unique<FrameBlitter>();
        if(FAILED(pending->Initialize(device,context))) {visible=false;return false;}
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=width;desc.Height=height;desc.ArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        if(FAILED(device->CreateTexture2D(&desc,nullptr,&texture))) {visible=false;return false;}
        blitter=std::move(pending);
    }
    return RefreshTexture(context,selected) && SUCCEEDED(blitter->Copy(texture.Get(),
        DXGI_FORMAT_B8G8R8A8_UNORM_SRGB,target,outputWidth,outputHeight,0.f));
    } catch(const std::exception&) {
        visible=false;
        Logging::Log("[VR OPTIONS] Overlay stopped after a rendering error");
        return false;
    }
}
void VrOptions::Shutdown() {
    SaveHand();page=0;selected=0;
#ifdef BF2VR_DIAGNOSTICS
    Runtime::taaPercent=100;
    for(int i=0;i<static_cast<int>(effectLabels.size());++i)Runtime::effects[i]=Runtime::defaultEffect(i);
#endif
    visible=false;adjustment.store(Adjustment{});recenter=false;
    blitter.reset();texture.Reset();lastText.clear();
}
}
