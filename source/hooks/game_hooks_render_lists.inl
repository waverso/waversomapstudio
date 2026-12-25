// Source Repository: https://github.com/waverso/waversomapstudio

enum : unsigned int
{
    RenderListCapacity = 4096,
    NativeListCapacity = 1000
};

struct VisibleList
{
    CEntity** native;
    unsigned int& nativeCount;
    unsigned int count;
    CEntity* entries[RenderListCapacity];
    CEntity** previous;
};

static VisibleList g_visibleEntities { (CEntity**)0xB75898, CRenderer::ms_nNoOfVisibleEntities };
static VisibleList g_visibleLods { (CEntity**)0xB748F8, CRenderer::ms_nNoOfVisibleLods };

static void __fastcall AppendVisible(VisibleList* list, CEntity* entity)
{
    const unsigned int index = list->count;
    if (index >= RenderListCapacity)
    {
        list->count = RenderListCapacity;
        return;
    }
    list->entries[index] = entity;
    list->count = index + 1;
    if (index < NativeListCapacity)
    {
        list->native[index] = entity;
        list->nativeCount = index + 1;
    }
}

static void __declspec(naked) HookAppendVisibleEntity()
{
    __asm
    {
        mov ecx, offset g_visibleEntities
        mov edx, esi
        pop esi
        jmp AppendVisible
    }
}

static void __declspec(naked) HookAppendVisibleLod()
{
    __asm
    {
        mov ecx, offset g_visibleLods
        mov edx, esi
        pop esi
        jmp AppendVisible
    }
}

static void __declspec(naked) ResetVisibleCounts()
{
    __asm
    {
        mov g_visibleEntities.count, ebx
        mov g_visibleLods.count, ebx
        mov dword ptr ds:[0xB76844], ebx
        ret
    }
}

struct RenderListPatch
{
    uintptr_t address;
    unsigned int size;
    uint8_t original[7];
    uint8_t active[7];
    uint8_t saved[7];
    VisibleList* buffer;
};

static RenderListPatch ListCounter(uintptr_t address, VisibleList& list, void (*append)() = nullptr)
{
    RenderListPatch patch { address, 5, { 0xA1 } };
    const auto original = &list.nativeCount;
    const uintptr_t operand = append ? (uintptr_t)append - address - 5 : (uintptr_t)&list.count;
    memcpy(patch.original + 1, &original, 4);
    patch.active[0] = append ? 0xE9 : 0xA1;
    memcpy(patch.active + 1, &operand, 4);
    return patch;
}

static RenderListPatch ListBuffer(uintptr_t address, VisibleList& list, uint8_t op, uint8_t dst, uint8_t index)
{
    RenderListPatch patch { address, 7, { op, dst, index }, { op, dst, index } };
    patch.buffer = &list;
    auto* entries = list.entries;
    memcpy(patch.active + 3, &entries, 4);
    return patch;
}

static RenderListPatch ListReset()
{
    RenderListPatch patch { 0x555866, 6, { 0x89, 0x1D, 0x44, 0x68, 0xB7, 0x00 }, { 0xE8, 0, 0, 0, 0, 0x90 } };
    const uintptr_t offset = (uintptr_t)ResetVisibleCounts - patch.address - 5;
    memcpy(patch.active + 1, &offset, 4);
    return patch;
}

static RenderListPatch g_renderListPatches[] = {
    { 0x5534DD, 5, { 0x8A, 0x46, 0x34, 0x84, 0xC0 }, { 0x8A, 0x46, 0x34, 0x84, 0xC0 } },
    ListCounter(0x5534ED, g_visibleLods, HookAppendVisibleLod),
    ListBuffer(0x5534F2, g_visibleLods, 0x89, 0x34, 0x85),
    ListCounter(0x553521, g_visibleEntities, HookAppendVisibleEntity),
    ListBuffer(0x553526, g_visibleEntities, 0x89, 0x34, 0x85),
    ListCounter(0x553910, g_visibleLods),
    ListBuffer(0x553920, g_visibleLods, 0x8B, 0x0C, 0xB5),
    ListCounter(0x55392C, g_visibleLods),
    ListCounter(0x553936, g_visibleEntities),
    ListBuffer(0x553941, g_visibleEntities, 0x8B, 0x0C, 0xB5),
    ListCounter(0x55394D, g_visibleEntities),
    ListCounter(0x553A44, g_visibleEntities),
    ListBuffer(0x553A50, g_visibleEntities, 0x8B, 0x34, 0xBD),
    ListCounter(0x553A93, g_visibleEntities),
    ListCounter(0x553AE5, g_visibleEntities),
    ListBuffer(0x553B00, g_visibleEntities, 0x8B, 0x34, 0xBD),
    ListCounter(0x553C5A, g_visibleEntities),
    ListCounter(0x553C9F, g_visibleLods),
    ListBuffer(0x553CB0, g_visibleLods, 0x8B, 0x0C, 0xB5),
    ListCounter(0x553CBD, g_visibleLods),
    ListReset(),
};

static bool RenderListMemory(const void* ptr, size_t bytes, DWORD protection)
{
    MEMORY_BASIC_INFORMATION page;
    return VirtualQuery(ptr, &page, sizeof(page)) && page.State == MEM_COMMIT && !(page.Protect & PAGE_GUARD)
        && (page.Protect & protection) && bytes <= page.RegionSize
        && (uintptr_t)ptr - (uintptr_t)page.BaseAddress <= page.RegionSize - bytes;
}

static bool ValidateRenderLists()
{
    const uint8_t classify[] = { 0x76, 0x3D, 0xF7, 0x46, 0x1C, 0, 0, 0x10, 0, 0x75, 0x34 };
    const uint8_t resetLods[] = { 0x89, 0x1D, 0x40, 0x68, 0xB7, 0 };
    if (memcmp((void*)0x5534E2, classify, sizeof(classify)) || memcmp((void*)0x55586C, resetLods, sizeof(resetLods)))
    {
        return false;
    }

    g_visibleEntities.previous = g_visibleLods.previous = nullptr;
    for (auto& patch : g_renderListPatches)
    {
        const auto* code = (const uint8_t*)patch.address;
        if (auto* list = patch.buffer)
        {
            CEntity** base;
            memcpy(&base, code + 3, sizeof(base));
            if (memcmp(code, patch.original, 3) || !base || (list->previous && list->previous != base))
            {
                return false;
            }
            list->previous = base;
        }
        else if (memcmp(code, patch.original, patch.size))
        {
            uintptr_t offset;
            memcpy(&offset, code + 1, sizeof(offset));
            const auto* target = (const void*)(patch.address + 5 + offset);
            if (code[0] != 0xE9 || (patch.size == 6 && code[5] != patch.original[5] && code[5] != 0x90 && code[5] != 0xCC)
                || !RenderListMemory(target, 1, PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))
            {
                return false;
            }
        }
        memcpy(patch.saved, code, patch.size);
    }

    for (auto* list : { &g_visibleEntities, &g_visibleLods })
    {
        const auto limit = list->previous == list->native ? NativeListCapacity : RenderListCapacity;
        if (list->nativeCount > limit
            || !RenderListMemory(list->previous, std::max(1u, list->nativeCount) * sizeof(CEntity*),
                PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))
        {
            return false;
        }
    }
    return g_visibleEntities.previous != g_visibleLods.previous;
}

static bool SetRenderLists(bool expanded)
{
    if (expanded && !ValidateRenderLists())
    {
        return false;
    }

    auto* code = (void*)0x553000;
    auto* reset = (void*)0x555000;
    DWORD codeProtection, resetProtection, ignored;
    if (!VirtualProtect(code, 0x1000, PAGE_EXECUTE_READWRITE, &codeProtection))
    {
        return false;
    }
    if (!VirtualProtect(reset, 0x1000, PAGE_EXECUTE_READWRITE, &resetProtection))
    {
        VirtualProtect(code, 0x1000, codeProtection, &ignored);
        return false;
    }

    for (auto* list : { &g_visibleEntities, &g_visibleLods })
    {
        if (expanded)
        {
            list->count = list->nativeCount;
            memcpy(list->entries, list->previous, list->count * sizeof(CEntity*));
            list->nativeCount = std::min(list->count, (unsigned int)NativeListCapacity);
            memcpy(list->native, list->entries, list->nativeCount * sizeof(CEntity*));
        }
        else if (list->previous != list->native)
        {
            list->nativeCount = 0;
        }
    }
    for (const auto& patch : g_renderListPatches)
    {
        auto* target = (void*)patch.address;
        if (expanded || !memcmp(target, patch.active, patch.size))
        {
            memcpy(target, expanded ? patch.active : patch.saved, patch.size);
        }
    }
    VirtualProtect(reset, 0x1000, resetProtection, &ignored);
    VirtualProtect(code, 0x1000, codeProtection, &ignored);
    FlushInstructionCache(GetCurrentProcess(), code, 0x3000);

    CRenderer::ms_aVisibleEntityPtrs = expanded ? g_visibleEntities.entries : g_visibleEntities.previous;
    CRenderer::ms_aVisibleLodPtrs = expanded ? g_visibleLods.entries : g_visibleLods.previous;
    MAX_VISIBLE_ENTITY_PTRS = MAX_VISIBLE_LOD_PTRS = expanded ? RenderListCapacity : NativeListCapacity;
    return true;
}
