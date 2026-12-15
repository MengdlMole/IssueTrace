// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace issuetrace::relay {

using Timestamp = std::int64_t;  // Unix seconds supplied by the service clock.
using Revision = std::uint64_t;

enum class Status { queued, inProgress, completed };

class Conflict final : public std::logic_error {
public:
    using std::logic_error::logic_error;
};

struct Stage {
    std::string owner;
    Timestamp startedAt;
    Timestamp checkpointAt;
    std::optional<Timestamp> endedAt;
    int effortMinutes{};
};

struct Offer {
    std::string sender;
    std::string recipient;
    Timestamp dueAt;
};

struct Followups {
    bool queueOverdue{};
    bool checkpointOverdue{};
    bool offerOverdue{};
};

struct Deadlines {
    std::optional<Timestamp> queue, checkpoint, handoff;
    [[nodiscard]] Followups at(Timestamp now) const;
    [[nodiscard]] std::optional<Timestamp> earliest() const;
};

// Domain state only. The future service authenticates the actor, validates
// workspace and queue membership, and persists each command transactionally.
class Workflow final {
public:
    explicit Workflow(std::string queue, Timestamp now);
    [[nodiscard]] Status status() const;
    [[nodiscard]] Revision revision() const { return revision_; }
    [[nodiscard]] const std::string& queue() const { return queue_; }
    [[nodiscard]] const std::vector<Stage>& stages() const { return stages_; }
    [[nodiscard]] const Offer* activeOffer(Timestamp now) const;
    [[nodiscard]] const std::string& conclusion() const { return conclusion_; }
    [[nodiscard]] Timestamp queuedAt() const { return queuedAt_; }
    [[nodiscard]] std::optional<Timestamp> completedAt() const { return completedAt_; }
    [[nodiscard]] Deadlines deadlines(Timestamp queueLimit) const;
    [[nodiscard]] Followups followups(Timestamp now, Timestamp queueLimit) const {
        return deadlines(queueLimit).at(now);
    }

    void claim(Revision expected, std::string member, Timestamp now, Timestamp checkpoint);
    void propose(Revision expected, const std::string& actor, std::string recipient,
                 Timestamp now, Timestamp dueAt);
    void accept(Revision expected, const std::string& member, Timestamp now, Timestamp checkpoint);
    void cancelOffer(Revision expected, const std::string& actor, Timestamp now);
    void setCheckpoint(Revision expected, const std::string& member, Timestamp now, Timestamp dueAt);
    void setEffort(Revision expected, const std::string& member, Timestamp now, int minutes);
    void recordProgress(Revision expected, const std::string& member, Timestamp now);
    void classify(Revision expected, std::string group, Timestamp now);
    void returnToQueue(Revision expected, const std::string& member, std::string queue, Timestamp now);
    void complete(Revision expected, const std::string& member, Timestamp now, std::string conclusion);

private:
    void check(Revision expected, Timestamp now) const;
    void requireOwner(const std::string& member) const;
    void beginStage(std::string member, Timestamp now, Timestamp checkpoint);
    void changed(Timestamp now);

    std::string queue_;
    Timestamp queuedAt_;
    Timestamp lastChangedAt_;
    Revision revision_{};
    std::vector<Stage> stages_;
    std::optional<Offer> offer_;
    std::optional<Timestamp> completedAt_;
    std::string conclusion_;
};

}  // namespace issuetrace::relay
