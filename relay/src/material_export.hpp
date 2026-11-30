// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <nlohmann/json.hpp>

#include <functional>
#include <string>
#include <string_view>

namespace issuetrace::relay {

std::string materialArchive(const nlohmann::json& event, std::string_view group,
                            const std::function<std::string(const std::string&)>& memberName);

}
