#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

auto CalculateBufferHash(const uint8_t *data, size_t len) -> std::string;
auto CalculateStringHash(const std::string &input) -> std::string;