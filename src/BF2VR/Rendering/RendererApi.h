#pragma once
#include <d3d11.h>
namespace BF2VR {
struct EyeCopy {
    ID3D11Texture2D* source;
    DXGI_FORMAT format;
    ID3D11RenderTargetView* output;
    UINT width,height;
    bool focus;
    int eye;
};
// Synchronous calls only. No hooks, threads, or callbacks may outlive a call.
struct RendererApi {
    unsigned version;
    HRESULT (*init)(ID3D11Device*,ID3D11DeviceContext*);
    HRESULT (*copy)(const EyeCopy*);
    void (*stop)();
};
using GetRenderer = const RendererApi* (*)();
}
