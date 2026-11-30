// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "workflow.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace issuetrace::relay {

struct NotFound final : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct Forbidden final : std::runtime_error {
    using std::runtime_error::runtime_error;
};

enum class EventTime { id, created, updated, completed };

struct EventListQuery {
    std::string status, group, owner, tag, title;
    bool followup = false;
    EventTime sort = EventTime::id;
    EventTime range = EventTime::created;
    bool ascending = false;
    std::optional<Timestamp> from, until;
    std::optional<std::pair<Timestamp, std::int64_t>> cursor;
};

class EventStore final {
public:
    explicit EventStore(const std::filesystem::path& database);
    ~EventStore();
    [[nodiscard]] nlohmann::json submit(const std::string& actor, const nlohmann::json& input);
    [[nodiscard]] nlohmann::json list(const EventListQuery& query);
    [[nodiscard]] nlohmann::json show(std::int64_t id);
    [[nodiscard]] nlohmann::json act(std::int64_t id, const std::string& actor,
                                    bool automation, const nlohmann::json& input);
    [[nodiscard]] nlohmann::json teamSettings();
    void saveTeamSettings(const nlohmann::json& settings);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace issuetrace::relay
