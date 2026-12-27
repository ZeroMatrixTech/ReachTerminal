#pragma once
#include "core.hpp"
namespace reach {
// Statement set is a complete single-account history from a zero opening balance.
json flex_history(const json &documents, const std::string &mode);
} // namespace reach
