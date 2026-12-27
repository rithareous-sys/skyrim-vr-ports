#pragma once

// Function-entry detour built on SKSE's own branch trampoline (no third-party hooking library).
//
// The first whole instructions of the target (at least 5 bytes) are copied into trampoline memory,
// followed by an absolute jump back to the rest of the function: that copy is the callable
// "original". The target then gets a 5-byte jump to the detour (SKSE write_branch).
//
// Plain prologue instructions (pushes, register moves, stack stores, sub rsp, test, ...) are copied
// as they are; conditional jumps are relocated through absolute-jump stubs. Anything else
// (RIP-relative operands, calls, unknown opcodes) is refused and the target is left untouched. If another plugin already put a jump at the target,
// the hook chains onto that jump instead.
namespace detour
{
    namespace detail
    {
        // Length of one instruction at p, or 0 if it is not on the accepted list.
        inline std::size_t InsnLength(const std::uint8_t* p)
        {
            std::size_t i = 0;
            if (p[i] == 0x66) ++i;                       // operand-size prefix
            if ((p[i] & 0xF0) == 0x40) ++i;              // REX
            const std::uint8_t op = p[i++];

            if (op >= 0x50 && op <= 0x5F) return i;      // push/pop reg
            if (op == 0x6A) return i + 1;                // push imm8
            if (op == 0x68) return i + 4;                // push imm32

            std::size_t imm = 0;
            switch (op) {
            case 0x01: case 0x03: case 0x29: case 0x2B: case 0x31: case 0x33:
            case 0x39: case 0x3B: case 0x84: case 0x85: case 0x88: case 0x89:
            case 0x8A: case 0x8B: case 0x8D:
                break;
            case 0x83: case 0xC6: imm = 1; break;
            case 0x81: case 0xC7: imm = 4; break;
            default:
                return 0;
            }

            const std::uint8_t modrm = p[i++];
            const std::uint8_t mod = modrm >> 6;
            const std::uint8_t rm = modrm & 7;
            if (mod != 3) {
                if (rm == 4) {                           // SIB
                    const std::uint8_t sib = p[i++];
                    if (mod == 0 && (sib & 7) == 5) i += 4;
                } else if (mod == 0 && rm == 5) {
                    return 0;                            // RIP-relative: would break when copied
                }
                if (mod == 1) i += 1;
                else if (mod == 2) i += 4;
            }
            if (p[0] == 0x66 && imm == 4) imm = 2;       // 16-bit immediate with operand-size prefix
            return i + imm;
        }

        inline void WriteAbsJump(std::uint8_t* a_at, std::uintptr_t a_dst)
        {
            const std::uint8_t jmp[6] = { 0xFF, 0x25, 0, 0, 0, 0 };  // jmp qword ptr [rip+0]
            std::memcpy(a_at, jmp, 6);
            std::memcpy(a_at + 6, &a_dst, 8);
        }

        inline std::string HexBytes(const std::uint8_t* p, std::size_t n)
        {
            std::string s;
            for (std::size_t k = 0; k < n; ++k) s += std::format("{:02X} ", p[k]);
            return s;
        }
    }

    namespace detail
    {
        // Builds the relocated copy of the first >= 5 bytes at a_src. Conditional jumps (rel8/rel32)
        // are rewritten as rel32 jumps to absolute-jump stubs placed after the copy, so they still
        // reach their original destination from trampoline memory. Returns the number of source
        // bytes consumed, or 0 if some instruction can't be relocated.
        inline std::size_t BuildGateway(std::uintptr_t a_src, std::vector<std::uint8_t>& a_out, std::string& a_why)
        {
            auto p = reinterpret_cast<const std::uint8_t*>(a_src);
            std::vector<std::pair<std::size_t, std::uintptr_t>> fixups;  // (offset of rel32 in a_out, absolute destination)
            std::size_t len = 0;
            while (len < 5) {
                const auto at = a_src + len;
                const auto* q = p + len;
                if (q[0] >= 0x70 && q[0] <= 0x7F) {  // jcc rel8
                    const auto dst = at + 2 + static_cast<std::int8_t>(q[1]);
                    a_out.push_back(0x0F);
                    a_out.push_back(static_cast<std::uint8_t>(0x80 | (q[0] & 0x0F)));
                    fixups.emplace_back(a_out.size(), dst);
                    a_out.insert(a_out.end(), 4, 0);
                    len += 2;
                    continue;
                }
                if (q[0] == 0x0F && (q[1] & 0xF0) == 0x80) {  // jcc rel32
                    std::int32_t rel;
                    std::memcpy(&rel, q + 2, 4);
                    const auto dst = at + 6 + rel;
                    a_out.push_back(0x0F);
                    a_out.push_back(q[1]);
                    fixups.emplace_back(a_out.size(), dst);
                    a_out.insert(a_out.end(), 4, 0);
                    len += 6;
                    continue;
                }
                const auto n = InsnLength(q);
                if (n == 0) {
                    a_why = std::format("unrecognised prologue: {}", HexBytes(p, 16));
                    return 0;
                }
                a_out.insert(a_out.end(), q, q + n);
                len += n;
            }

            // fall through: back to the rest of the original function
            const auto back = a_out.size();
            a_out.resize(back + 14);
            WriteAbsJump(a_out.data() + back, a_src + len);

            // stubs for the relocated conditional jumps
            for (auto& [relAt, dst] : fixups) {
                const auto stub = a_out.size();
                a_out.resize(stub + 14);
                WriteAbsJump(a_out.data() + stub, dst);
                const auto rel = static_cast<std::int32_t>(stub - (relAt + 4));
                std::memcpy(a_out.data() + relAt, &rel, 4);
            }
            return len;
        }
    }

    // Returns the callable original (or 0 on failure; a_why says why).
    inline std::uintptr_t Install(std::uintptr_t a_target, std::uintptr_t a_detour, std::string& a_why)
    {
        using namespace detail;
        auto p = reinterpret_cast<const std::uint8_t*>(a_target);
        auto& tramp = SKSE::GetTrampoline();

        std::uintptr_t chainTo = 0;
        if (p[0] == 0xE9) {  // another plugin's jmp rel32
            std::int32_t rel;
            std::memcpy(&rel, p + 1, 4);
            chainTo = a_target + 5 + rel;
        } else if (p[0] == 0xFF && p[1] == 0x25) {  // jmp qword ptr [rip+disp32]
            std::int32_t rel;
            std::memcpy(&rel, p + 2, 4);
            chainTo = *reinterpret_cast<const std::uintptr_t*>(a_target + 6 + rel);
        }

        std::vector<std::uint8_t> code;
        if (chainTo) {
            code.resize(14);
            WriteAbsJump(code.data(), chainTo);
            a_why = std::format("chained onto an existing hook at {:#x}", chainTo);
        } else {
            if (BuildGateway(a_target, code, a_why) == 0) return 0;
            a_why = std::format("prologue {}", HexBytes(p, 16));
        }

        auto gateway = static_cast<std::uint8_t*>(tramp.allocate(code.size()));
        std::memcpy(gateway, code.data(), code.size());
        tramp.write_branch<5>(a_target, a_detour);
        return reinterpret_cast<std::uintptr_t>(gateway);
    }
}
