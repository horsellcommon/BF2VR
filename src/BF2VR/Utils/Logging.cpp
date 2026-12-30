// Copyright Ethan Porcaro

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.

#include <Logging.h>
#include <ShlObj.h>
#include <Dbghelp.h>
#include <iostream>
#include <chrono>
#include <string>
#include <mutex>
#include <filesystem>
#include <wrl/client.h>

namespace BF2VR {
#ifndef BF2VR_DIAGNOSTICS
void Logging::Log(const std::string&, int) {}
#else
void Logging::Log(const std::string& message, int code) {
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    // If the log file is not open, open it.
    if (!logFile.is_open()) {
        CHAR my_documents[MAX_PATH];
        HRESULT result = SHGetFolderPath(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, my_documents);
        if (result != S_OK) {
            std::cout << "[BF2VR] Failed to get My Documents folder path for logging" << std::endl;
            return;
        }

        std::error_code error;
        std::filesystem::create_directories(std::filesystem::path(my_documents) / "BF2VR", error);
        logFile.open(std::string(my_documents) + "\\BF2VR\\BF2VR.txt", std::ios::out | std::ios::app);
        auto timestamp = std::chrono::system_clock::now();
        auto timestamp_t = std::chrono::system_clock::to_time_t(timestamp);
        char timeText[32]{}; ctime_s(timeText, sizeof(timeText), &timestamp_t);
        logFile << std::endl << "New BF2VR log created on " << timeText << std::endl;
    }

    if (code != -99) {
        std::cout << "[BF2VR] " << message << " (code " << code << ")" << std::endl;
        logFile << "[BF2VR] " << message << " (code " << code << ")" << std::endl;
    } else {
        std::cout << "[BF2VR] " << message << std::endl;
        logFile << "[BF2VR] " << message << std::endl;
    }
}

void Logging::MakeMinidump(EXCEPTION_POINTERS* e) {
    auto hDbgHelp = LoadLibraryA("dbghelp");
    if (hDbgHelp == nullptr) {
        return;
    }
    struct LibraryGuard { HMODULE module; ~LibraryGuard() { FreeLibrary(module); } } guard{hDbgHelp};
    auto pMiniDumpWriteDump = (decltype(&MiniDumpWriteDump))GetProcAddress(hDbgHelp, "MiniDumpWriteDump");
    if (pMiniDumpWriteDump == nullptr) {
        return;
    }

    CHAR my_documents[MAX_PATH];
    HRESULT result = SHGetFolderPath(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, my_documents);
    if (result != S_OK) {
        std::cout << "[BF2VR] Failed to get My Documents folder path for crash logs" << std::endl;
        return;
    }

    std::time_t t = std::time(nullptr);
    std::tm tmInfo;
    localtime_s(&tmInfo, &t);

    CHAR formattedTime[MAX_PATH];
    std::strftime(formattedTime, sizeof(formattedTime), "%Y-%m-%d_%H-%M-%S", &tmInfo);

    std::string crashDumpFilePath = std::string(my_documents) + "\\BF2VR\\CrashDump_" + formattedTime + ".dmp";
    std::cout << "Opening crash dump file: " << crashDumpFilePath << std::endl;


    auto hFile = CreateFileA(crashDumpFilePath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (hFile == INVALID_HANDLE_VALUE) {
        std::cout << "[BF2VR] Failed to write crash log to file" << std::endl;
        return;
    }


    MINIDUMP_EXCEPTION_INFORMATION exceptionInfo;
    exceptionInfo.ThreadId = GetCurrentThreadId();
    exceptionInfo.ExceptionPointers = e;
    exceptionInfo.ClientPointers = FALSE;

    auto dumped = pMiniDumpWriteDump(
        GetCurrentProcess(),
        GetCurrentProcessId(),
        hFile,
        MINIDUMP_TYPE(MiniDumpWithIndirectlyReferencedMemory | MiniDumpScanMemory),
        e ? &exceptionInfo : nullptr,
        nullptr,
        nullptr);

    CloseHandle(hFile);

    if (dumped) OutputDebugStringA("BF2VR: crash dump written to Documents/BF2VR\n");

    return;
}

LONG WINAPI Logging::UnhandledHandler(EXCEPTION_POINTERS* e) {
    MakeMinidump(e);
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif
}  // namespace BF2VR
