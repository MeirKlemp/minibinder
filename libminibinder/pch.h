// With "make PCH=y", precompiled into pch.h.gch and included in every source of the
// library by the Makefile. Only for standard headers, as changing anything here
// rebuilds the whole library. Sources must still include what they use, as it's off
// by default.
#ifndef LIBMINIBINDER_PCH_H_
#define LIBMINIBINDER_PCH_H_

#include <algorithm>
#include <format>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#endif
