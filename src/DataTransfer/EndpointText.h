#pragma once

#include <string>

namespace LSX_LIB::DataTransfer::detail {

// Native address/device APIs accept C strings. Only endpoint text is checked,
// never length-delimited data (which may contain arbitrary zero bytes).
inline bool validEndpointText(const std::string& value) noexcept {
    return !value.empty() && value.find('\0') == std::string::npos;
}

} // namespace LSX_LIB::DataTransfer::detail
