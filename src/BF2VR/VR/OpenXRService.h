// Copyright Ethan Porcaro

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.

#pragma once
#define XR_USE_GRAPHICS_API_D3D11
#include <d3d11.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <array>
#include <vector>
#include <FrameCycle.h>
#include <Runtime.h>
#include <atomic>
namespace BF2VR {
class OpenXRService {
 public:
    static int Initialize();
    static void HandleStates();
    static void UpdatePose();
    static void RecordNativeFov(const XrFovf& fov);
    static inline bool aaOffPair=Runtime::defaultEffect(Runtime::aaRow)!=0;
    static inline bool focusPair=false;
    static inline bool sourcePair=false;
    // Caller holds Runtime::mutex. Both poses belong to the current xrLocateViews call.
    static bool SnapshotEyes(std::array<XrView,2>& pair) {
        if(!xrRunning || !poseValid || !cycle.begun || !cycle.acquired || xrExiting)return false;
        pair=views;
        return true;
    }
    static int RenderEye() { return cycle.eye; }
    static inline uint64_t poseRevision = 0;
    static bool PrepareDraw();
    static bool FinishEye();
    static void DiscardTrialFrame() {
        if(cycle.begun && !activeTicket)EndFrame(false);
    }
    // Borrowed targets are valid only until FinishPair or session stop.
    struct StereoPair {
        uint64_t ticket{};
        XrTime displayTime{};
        std::array<XrView,2> cameras{};
        std::array<ID3D11RenderTargetView*,2> outputs{};
    };
    static bool PreparePair(StereoPair& pair);
    static bool DiscardPair(uint64_t ticket) {
        return ticket && ticket==activeTicket && EndFrame(false);
    }
    static bool FinishPair(uint64_t ticket,uint64_t simulationFrame,
                           std::array<uint64_t,2> completedFrames,const std::array<XrFovf,2>* sourceFov=nullptr);

    static int Uninitialize();
    static ID3D11RenderTargetView* EyeTarget();
    static ID3D11RenderTargetView* UITarget();
    static inline XrSession xrSession = XR_NULL_HANDLE;
    static inline XrInstance xrInstance = XR_NULL_HANDLE;
    static inline XrFrameState xrFrameState{XR_TYPE_FRAME_STATE};
    static inline XrSpace xrSpace = XR_NULL_HANDLE;
    static inline bool xrRunning = false, xrFocused = false, xrExiting = false;
    static inline bool poseTracked = false;
    static inline bool poseValid = false;
    static inline std::atomic_bool renderReady = false;
    static inline int swapchainWidth = 0, swapchainHeight = 0;
 private:
    static bool DestroySwapchains();
    static bool DestroyChain(XrSwapchain& chain,std::vector<ID3D11RenderTargetView*>& views);
    static bool CreateChain(int width,int height,XrSwapchain& chain,std::vector<ID3D11RenderTargetView*>& views);
    static inline int64_t swapchainFormat=0;
    static inline XrSpace optionsSpace=XR_NULL_HANDLE;
    static inline bool optionsDrawn=false;
    static inline int hudWidth=0,hudHeight=0;
    static bool Check(XrResult result, const char* operation);
    static bool Acquire(int chain);
    static bool Release(int chain);
    static bool EndFrame(bool submit);
    static inline bool repeatPair=false;
    static inline FrameCycle cycle;
    static inline uint64_t activeTicket=0, nextTicket=0;
    static inline std::array<XrFovf,2> nativeFovs{};
    static inline std::array<bool,2> nativeFovValid{};
    static inline bool shouldRender = false;
    static inline std::array<XrView, 2> views;
    static inline std::array<XrCompositionLayerProjectionView, 2> projectionViews;
    static inline std::array<XrSwapchain, 3> swapchains{};
    static inline std::array<std::vector<ID3D11RenderTargetView*>, 3> targets;
    static inline std::array<uint32_t, 3> imageIndices{};
    static inline std::array<bool, 3> acquired{}, writable{};
    static inline XrEnvironmentBlendMode blendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    static inline XrCompositionLayerQuad hud{XR_TYPE_COMPOSITION_LAYER_QUAD};
};
}
