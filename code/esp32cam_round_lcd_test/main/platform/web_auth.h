#pragma once
#include <string>

namespace platform {
inline std::string BasicAuthorization(const char *password) {
  const std::string plain = std::string("wali:") + password;
  constexpr char alphabet[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string result = "Basic ";
  for (size_t i = 0; i < plain.size(); i += 3) {
    const unsigned value =
        (unsigned(static_cast<unsigned char>(plain[i])) << 16) |
        (i + 1 < plain.size()
             ? unsigned(static_cast<unsigned char>(plain[i + 1])) << 8
             : 0) |
        (i + 2 < plain.size()
             ? unsigned(static_cast<unsigned char>(plain[i + 2]))
             : 0);
    result += alphabet[(value >> 18) & 63];
    result += alphabet[(value >> 12) & 63];
    result += i + 1 < plain.size() ? alphabet[(value >> 6) & 63] : '=';
    result += i + 2 < plain.size() ? alphabet[value & 63] : '=';
  }
  return result;
}
} // namespace platform
