// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "workflow.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace issuetrace::relay {

struct NotFound final : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct Forbidden final : std::runtime_error {
    using std::runtime_error::runtime_error;
};

enum class EventTime { id, created, updated, completed };
enum class EventView { page, exportRows, group, tag, status, day, month };

struct EventListQuery {
    std::string status, group, owner, tag, title;
    bool available = false;
    std::string incomingFor;
    bool followup = false;
    EventTime sort = EventTime::id;
    EventTime range = EventTime::created;
    bool ascending = false;
    std::optional<Timestamp> from, until;
    std::optional<std::pair<Timestamp, std::int64_t>> cursor;
};

inline constexpr std::size_t maxAttachmentBytes = 20 * 1024 * 1024;

struct AttachmentFile {
    nlohmann::json metadata;
    std::string contents;
};

struct EventMaterial {
    nlohmann::json event;
    std::vector<AttachmentFile> attachments;
};

class EventStore final {
public:
    explicit EventStore(const std::filesystem::path& database);
    ~EventStore();
    [[nodiscard]] const std::string& instanceId() const;
    [[nodiscard]] nlohmann::json submit(const std::string& actor, const std::string& requestKey,
                                       const std::string& fingerprint,
                                       const std::function<nlohmann::json()>& prepare);
    [[nodiscard]] nlohmann::json list(const EventListQuery& query, EventView view = EventView::page);
    [[nodiscard]] nlohmann::json show(std::int64_t id);
    [[nodiscard]] nlohmann::json act(std::int64_t id, const std::string& actor,
                                    bool automation, const nlohmann::json& input);
    [[nodiscard]] nlohmann::json attach(std::int64_t id, const std::string& actor,
                                        std::string_view kind, std::string_view name, std::string_view contents);
    [[nodiscard]] nlohmann::json submitMaterials(std::int64_t id, const std::string& actor,
        std::string_view bytes, const nlohmann::json& files, const nlohmann::json& desk = nullptr,
        const std::string& key = {}, const std::string& fingerprint = {});
    [[nodiscard]] nlohmann::json returnReceipt(std::int64_t id, const std::string& actor,
                                               const std::string& key);
    [[nodiscard]] AttachmentFile attachment(std::int64_t eventId, std::int64_t attachmentId);
    [[nodiscard]] EventMaterial material(std::int64_t id, const std::string& actor);
    [[nodiscard]] nlohmann::json classify(std::int64_t id, const std::string& actor,
                                          const nlohmann::json& input, bool activeGroup);
    [[nodiscard]] bool usesGroup(std::string_view id);
    [[nodiscard]] nlohmann::json teamSettings();
    void saveTeamSettings(const nlohmann::json& settings, const nlohmann::json* expected = nullptr);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace issuetrace::relay
