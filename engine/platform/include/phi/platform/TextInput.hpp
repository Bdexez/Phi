#pragma once

namespace phi::platform {

/// Unicode character produced by the active layout, independent of physical keys.
struct TextInput {
    char32_t codepoint;
};

}  // namespace phi::platform
