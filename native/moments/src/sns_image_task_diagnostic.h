#pragma once
#include <cstdint>
#include <cstring>

namespace sns_image_task_diagnostic {
struct Snapshot {
    bool readable = false;
    bool imageTask = false;
    std::int32_t resultCode = 0;
    unsigned char stateAt128 = 0;
    unsigned char stateAt129 = 0;
};

// Image task constructor 5f1b598 installs this vtable. Its +48 callback
// (29cabd0) copies the per-task result code to task+210 at 29caccc.
// Only fixed numeric fields are copied while the result still owns the task.
inline Snapshot Read(const void* address, std::uintptr_t moduleBase) noexcept {
    Snapshot result;
    if (!address || !moduleBase) return result;
    __try {
        const auto* bytes = static_cast<const unsigned char*>(address);
        std::uintptr_t vtable = 0;
        std::memcpy(&vtable, bytes, sizeof vtable);
        result.readable = true;
        if (vtable != moduleBase + 0x8d7d068) return result;
        std::memcpy(&result.resultCode, bytes + 0x210, sizeof result.resultCode);
        result.stateAt128 = bytes[0x128];
        result.stateAt129 = bytes[0x129];
        result.imageTask = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        result = {};
    }
    return result;
}
}
