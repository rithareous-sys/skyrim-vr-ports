#include "Win.h"

#include <cstring>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace win
{
    std::string ModuleNameOf(const void* a_addr)
    {
        HMODULE mod = nullptr;
        if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                static_cast<LPCWSTR>(a_addr), &mod) || !mod) {
            return "?";
        }
        char path[MAX_PATH]{};
        const DWORD n = ::GetModuleFileNameA(mod, path, MAX_PATH);
        if (n == 0) return "?";
        std::string s(path, n);
        const auto slash = s.find_last_of("\\/");
        return slash == std::string::npos ? s : s.substr(slash + 1);
    }

    std::uintptr_t ModuleBase(const wchar_t* a_name)
    {
        return reinterpret_cast<std::uintptr_t>(::GetModuleHandleW(a_name));
    }

    static const IMAGE_NT_HEADERS64* NtHeaders(std::uintptr_t a_base)
    {
        if (!a_base) return nullptr;
        auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(a_base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
        auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(a_base + dos->e_lfanew);
        return nt->Signature == IMAGE_NT_SIGNATURE ? nt : nullptr;
    }

    std::uint32_t ModuleImageSize(std::uintptr_t a_base)
    {
        auto nt = NtHeaders(a_base);
        return nt ? nt->OptionalHeader.SizeOfImage : 0;
    }

    std::uint32_t ModuleTimestamp(std::uintptr_t a_base)
    {
        auto nt = NtHeaders(a_base);
        return nt ? nt->FileHeader.TimeDateStamp : 0;
    }

    void* AllocExec(std::size_t a_size)
    {
        return VirtualAlloc(nullptr, a_size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    }

    bool WriteCode(std::uintptr_t a_addr, const void* a_bytes, std::size_t a_size)
    {
        DWORD old = 0;
        auto  p = reinterpret_cast<void*>(a_addr);
        if (!VirtualProtect(p, a_size, PAGE_EXECUTE_READWRITE, &old)) return false;
        std::memcpy(p, a_bytes, a_size);
        VirtualProtect(p, a_size, old, &old);
        FlushInstructionCache(GetCurrentProcess(), p, a_size);
        return true;
    }
}
