// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <functional>
#include <string>
#include <string_view>

namespace issuetrace::relay {

struct EventMaterial;
std::string encodeMaterialPath(std::string_view path, bool keepSlash = false);
std::string materialArchive(EventMaterial material, std::string_view group,
                            const std::function<std::string(const std::string&)>& memberName);

}
