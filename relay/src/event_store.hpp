// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "workflow.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <memory>
#include <string>

namespace issuetrace::relay {

struct NotFound final : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct Forbidden final : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class EventStore final {
public:
    explicit EventStore(const std::filesystem::path& database);
    ~EventStore();
    [[nodiscard]] nlohmann::json submit(const std::string& actor, const nlohmann::json& input);
    [[nodiscard]] nlohmann::json list(std::int64_t before, std::string_view status, bool followup);
    [[nodiscard]] nlohmann::json show(std::int64_t id);
    [[nodiscard]] nlohmann::json act(std::int64_t id, const std::string& actor,
                                    bool automation, const nlohmann::json& input);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace issuetrace::relay
