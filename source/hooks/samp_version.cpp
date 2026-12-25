// Source Repository: https://github.com/waverso/waversomapstudio

#include <Windows.h>
#include <algorithm>
#include <cstdint>
#include <fstream>
#include <span>
#include <string>

#include "../shared/crc32.h"
#include "samp.h"

namespace
{
    struct SampVersionEntry
    {
        uint32_t imageSize, entryPoint, layoutCrc, codeCrc;
        SampVersion ver;
        uint32_t info;
        uint32_t pools;
        SampUi ui;
        SampFunctions fn;
        SampPools pl;
        SampOverlay overlay;
    };

    static const SampVersionEntry kSupported[] = {
        { 0x330000, 0x31DF13, 0x1F9A6143, 0xE30AA825, SampVersion::V037R1, 0x21A0F8, 0x3CD,
            { 0x21A0E4, 0x21A0B4, 0x21A0E8, 0x21A0B8, 0x21A0EC },
            { 0x21A10C, 0x9BD30, 0x658E0, 0x6B210, 0x6AD30, 0x797B, 0x55, 0x645A0, 0x3EE0, 0xA57A0, 0x67450, 0x1AD40 },
            { 0x04, 0xFA4, 1000 }, { 0x675B0, 0x686C0, 0x689C0, 0x12C980 } },
        { 0x27E000, 0xCBC90, 0x3A96FD9B, 0x20E8C61E, SampVersion::V037R5, 0x26EB94, 0x3DE,
            { 0x26EB80, 0x26EB4C, 0x26EB84, 0x26EB50, 0x26EB88 },
            { 0x26EBAC, 0xA06F0, 0x69580, 0x6F860, 0x6F3D0, 0x7CF7, 0x61, 0x68170, 0x4080, 0x89B0, 0x6BB30, 0x1E830 },
            { 0x0C, 0xFA4, 1000 }, { 0x6BC90, 0x6CDA0, 0x6D0A0, 0x140DB0 } },
        { 0x2BE000, 0xFDB60, 0x4903C091, 0x824E52BB, SampVersion::V03DLR1, 0x2ACA24, 0x3DE,
            { 0x2ACA10, 0x2AC9DC, 0x2ACA14, 0x2AC9E0, 0x2ACA18 },
            { 0x2ACA3C, 0xA0530, 0x68FC0, 0x6F2A0, 0x6EE10, 0x7A01, 0x61, 0x67BE0, 0x3F60, 0x86A0, 0x6B570, 0x1E2F0 },
            { 0x14, 0x20D4, 2100 }, { 0x6B6D0, 0x6C7E0, 0x6CAE0, 0x17EC40 } },
    };

    const SampVersionEntry* IdentifySamp(std::istream& file)
    {
        IMAGE_DOS_HEADER dos;
        IMAGE_NT_HEADERS32 nt;
        if (!file.read(reinterpret_cast<char*>(&dos), sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE
            || dos.e_lfanew < static_cast<LONG>(sizeof(dos))
            || !file.seekg(dos.e_lfanew).read(reinterpret_cast<char*>(&nt), sizeof(nt)) || nt.Signature != IMAGE_NT_SIGNATURE
            || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_I386 || nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC
            || nt.FileHeader.SizeOfOptionalHeader != sizeof(nt.OptionalHeader))
        {
            return nullptr;
        }

        IMAGE_SECTION_HEADER sections[96];
        const auto count = nt.FileHeader.NumberOfSections;
        if (!count || count > std::size(sections)
            || !file.read(reinterpret_cast<char*>(sections), count * sizeof(IMAGE_SECTION_HEADER)))
        {
            return nullptr;
        }

        uint32_t layoutCrc = 0;
        const std::streamoff size = file.seekg(0, std::ios::end).tellg();
        for (const auto& section : std::span(sections, count))
        {
            if (section.SizeOfRawData > size || section.PointerToRawData > size - section.SizeOfRawData
                || section.VirtualAddress >= nt.OptionalHeader.SizeOfImage
                || section.SizeOfRawData > nt.OptionalHeader.SizeOfImage - section.VirtualAddress)
            {
                return nullptr;
            }
            const uint32_t layout[] = { section.VirtualAddress, section.Misc.VirtualSize, section.Characteristics };
            layoutCrc = Utils::Crc32({ reinterpret_cast<const uint8_t*>(layout), sizeof(layout) }, layoutCrc);
        }

        const auto* entry = std::ranges::find_if(kSupported,
            [&](const SampVersionEntry& version)
            {
                return version.imageSize == nt.OptionalHeader.SizeOfImage
                    && version.entryPoint == nt.OptionalHeader.AddressOfEntryPoint && version.layoutCrc == layoutCrc;
            });
        if (entry == std::end(kSupported))
        {
            return nullptr;
        }

        uint32_t codeCrc = 0;
        uint8_t buffer[16384];
        for (const auto& section : std::span(sections, count))
        {
            if (!(section.Characteristics & IMAGE_SCN_MEM_EXECUTE))
            {
                continue;
            }

            file.seekg(section.PointerToRawData);
            for (DWORD remaining = section.SizeOfRawData; remaining;)
            {
                const auto bytes = std::min<DWORD>(remaining, sizeof(buffer));
                if (!file.read(reinterpret_cast<char*>(buffer), bytes))
                {
                    return nullptr;
                }
                codeCrc = Utils::Crc32({ buffer, bytes }, codeCrc);
                remaining -= bytes;
            }
        }

        return codeCrc == entry->codeCrc ? entry : nullptr;
    }

    bool ValidSampOffsets(uintptr_t base, const SampVersionEntry& entry)
    {
        const auto accessible = [&](uint32_t offset, size_t length, DWORD protection)
        {
            MEMORY_BASIC_INFORMATION page;
            const auto address = base + offset;
            return offset < entry.imageSize && length <= entry.imageSize - offset
                && VirtualQuery(reinterpret_cast<void*>(address), &page, sizeof(page))
                && page.AllocationBase == reinterpret_cast<void*>(base) && page.State == MEM_COMMIT
                && !(page.Protect & PAGE_GUARD) && (page.Protect & protection)
                && address - reinterpret_cast<uintptr_t>(page.BaseAddress) + length <= page.RegionSize;
        };

        constexpr DWORD writable = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        constexpr DWORD readable = PAGE_READONLY | PAGE_EXECUTE_READ | writable;
        constexpr DWORD executable = PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        const auto& ui = entry.ui;
        const auto& fn = entry.fn;
        const auto& overlay = entry.overlay;
        for (auto offset : { entry.info, ui.chat, ui.scoreboard, ui.input, ui.dialog, ui.death, fn.refGame })
        {
            if (!accessible(offset, sizeof(void*), readable))
            {
                return false;
            }
        }
        for (auto offset : { fn.setCursorMode, fn.inputClose, fn.dialogHide, fn.scoreboardEnable, fn.f4Disable, fn.addChatMessage,
                 fn.prepClassSel, fn.processLobby, fn.helpDialog, fn.textDrawPoolDraw, overlay.labelDraw, overlay.playerTagLabel,
                 overlay.playerTagHealth })
        {
            if (!accessible(offset, 1, executable))
            {
                return false;
            }
        }
        return accessible(overlay.projection, sizeof(D3DMATRIX), writable)
            && (entry.ver != SampVersion::V037R1 || accessible(0x9C130, 3, executable));
    }
}

const char* SampIntegration::ResolveVersion()
{
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(reinterpret_cast<HMODULE>(m_base), path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size())
    {
        return "Cannot locate the loaded samp.dll.";
    }

    std::ifstream file(path.c_str(), std::ios::binary);
    if (!file)
    {
        return "Cannot open the loaded samp.dll for reading.";
    }
    const auto* entry = IdentifySamp(file);
    if (!entry)
    {
        return "Unsupported SA-MP client version.\nSupported: 0.3.7-R1, 0.3.7-R5, 0.3.DL.";
    }
    if (!ValidSampOffsets(m_base, *entry))
    {
        return "Cannot access the required SA-MP code or data in memory.";
    }

    m_ver = entry->ver;
    m_infoOff = entry->info;
    m_poolsOff = entry->pools;
    m_ui = entry->ui;
    m_fn = entry->fn;
    m_pools = entry->pl;
    m_overlay = entry->overlay;
    return nullptr;
}
