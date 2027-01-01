#pragma once
#include "RendererApi.h"
#include <filesystem>
#include <mutex>
#include <memory>
namespace BF2VR {
class RendererHost {
    struct Module {
        std::filesystem::path shadow;
        HMODULE dll{};
        const RendererApi* api{};
        ~Module(){
            if(api)api->stop();
            if(dll)FreeLibrary(dll);
            if(!shadow.empty())DeleteFileW(shadow.c_str());
        }
    };
    std::unique_ptr<Module> current;
    std::mutex gate;
public:
    HRESULT Reload(const std::filesystem::path& folder,ID3D11Device* d,ID3D11DeviceContext* c) {
        static unsigned serial=0;
        auto next=std::make_unique<Module>();
        auto path=folder/(L"Renderer-"+std::to_wstring(GetCurrentProcessId())+L"-"+
            std::to_wstring(GetTickCount64())+L"-"+std::to_wstring(++serial)+L".dll");
        if(!CopyFileW((folder/L"Renderer.dll").c_str(),path.c_str(),TRUE))
            return HRESULT_FROM_WIN32(GetLastError());
        next->shadow=path;
        next->dll=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!next->dll)return HRESULT_FROM_WIN32(GetLastError());
        auto get=reinterpret_cast<GetRenderer>(GetProcAddress(next->dll,"BF2VRRenderer"));
        auto api=get?get():nullptr;
        if(!api || api->version!=1 || !api->init || !api->copy || !api->stop)return E_NOINTERFACE;
        next->api=api;
        {
            std::lock_guard lock(gate);
            HRESULT hr=api->init(d,c);
            if(FAILED(hr))return hr;
            current.swap(next);
        }
        return S_OK;
    }
    HRESULT Copy(const EyeCopy& args) {
        std::lock_guard lock(gate);
        return current?current->api->copy(&args):S_FALSE;
    }
    void Stop(){
        std::unique_ptr<Module> retired;
        std::lock_guard lock(gate);
        retired.swap(current);
    }
};
// The pinned host stops explicitly outside DllMain. Avoid FreeLibrary at process teardown.
inline RendererHost& LiveRenderer(){static auto* host=new RendererHost;return *host;}
}
