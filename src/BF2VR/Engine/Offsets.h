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

#include <Windows.h>
inline DWORD64 GameAddress(DWORD64 preferred) { return reinterpret_cast<DWORD64>(GetModuleHandleW(nullptr)) + preferred - 0x140000000ULL; }

///////////////////////////////////
// Class offsets
///////////////////////////////////

#ifdef BF2VR_DIAGNOSTICS
static const DWORD64 OFFSETGAMECONTEXT = GameAddress(0x143DD7948);
static const DWORD64 OFFSETLOCALAIMER = GameAddress(0x14406E610);
#endif

static const DWORD64 OFFSETWORLDRENDERSETTINGS = GameAddress(0x143D7D068);
static const DWORD64 OFFSETDXRENDERER = GameAddress(0x14405B778);
static const DWORD64 OFFSETGAMERENDERER = GameAddress(0x143FFDFD0);

///////////////////////////////////
// Function offsets
///////////////////////////////////

static const DWORD64 OFFSETEARLYVIEW = GameAddress(0x1414E91DE);
static const DWORD64 OFFSETMAKEPROJECTION = GameAddress(0x1414D9630);
