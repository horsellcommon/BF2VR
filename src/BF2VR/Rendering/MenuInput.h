#pragma once
#include <Windows.h>
#include <atomic>
namespace BF2VR {
struct MenuInput {
    static constexpr ULONG_PTR questTag=0x42463256;
    static inline std::atomic_bool desktopActivity=false,weaponStowed=false;
    static void Initialize(HWND window);
    static void Shutdown();
    static void Configure(bool enabled,float scale);
    static bool CanScaleMenu();
    static float Scale();
    static void UpdateQuestPointer();
    static void RequestVent();
    static void RequestAbility(int slot);
    static bool PhysicalCursor(float* values);
    static void SetVisualActive(bool value);
#ifdef BF2VR_DIAGNOSTICS
    static void Report();
#endif
};
}
