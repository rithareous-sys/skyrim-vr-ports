#pragma once

#include <cstdint>
#include <string>

// Thin Win32 helpers kept in their own translation unit (Win.cpp) so <windows.h>
// never meets the CommonLib headers.
namespace win
{
    // File name (no folder) of the loaded module that contains a_addr, e.g. "vrik.dll", or "?".
    std::string ModuleNameOf(const void* a_addr);
    // Base address of a loaded module, or 0 if it is not loaded.
    std::uintptr_t ModuleBase(const wchar_t* a_name);
    // Size of the module image from its PE header, or 0.
    std::uint32_t ModuleImageSize(std::uintptr_t a_base);
    // PE TimeDateStamp of the module, or 0.
    std::uint32_t ModuleTimestamp(std::uintptr_t a_base);
}
