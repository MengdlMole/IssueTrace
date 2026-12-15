// SPDX-License-Identifier: GPL-3.0-or-later
#include "workflow.hpp"

#include <utility>
#include <limits>

namespace issuetrace::relay {
namespace {

void requireText(const std::string& value, const char* message) {
    if (value.find_first_not_of(" \t\r\n") == std::string::npos) {
        throw std::invalid_argument(message);
    }
}

void requireFuture(Timestamp now, Timestamp deadline) {
    if (deadline <= now) throw std::invalid_argument("Deadline must follow the command time");
}

}  // namespace

Workflow::Workflow(std::string queue, Timestamp now)
    : queue_(std::move(queue)), queuedAt_(now), lastChangedAt_(now) {
    requireText(queue_, "Queue is required");
    if (now < 0) throw std::invalid_argument("Invalid timestamp");
}

Status Workflow::status() const {
    if (completedAt_) return Status::completed;
    if (!stages_.empty() && !stages_.back().endedAt) return Status::inProgress;
    return Status::queued;
}

const Offer* Workflow::activeOffer(Timestamp now) const {
    if (!offer_ || (status() == Status::queued && now >= offer_->dueAt)) return nullptr;
    return &*offer_;
}

Followups Deadlines::at(Timestamp now) const {
    return {queue && now >= *queue, checkpoint && now >= *checkpoint, handoff && now >= *handoff};
}

std::optional<Timestamp> Deadlines::earliest() const {
    auto first = queue;
    for (auto value : {checkpoint, handoff})
        if (value && (!first || *value < *first)) first = value;
    return first;
}

Deadlines Workflow::deadlines(Timestamp queueLimit) const {
    if (queueLimit <= 0) throw std::invalid_argument("Queue limit must be positive");
    Deadlines due;
    if (status() == Status::queued && queuedAt_ <= std::numeric_limits<Timestamp>::max() - queueLimit)
        due.queue = queuedAt_ + queueLimit;
    if (status() == Status::inProgress) {
        due.checkpoint = stages_.back().checkpointAt;
        if (offer_) due.handoff = offer_->dueAt;
    }
    return due;
}

void Workflow::check(Revision expected, Timestamp now) const {
    if (expected != revision_) throw Conflict("Workflow revision changed");
    if (status() == Status::completed) throw Conflict("Workflow is completed");
    if (now < lastChangedAt_) throw std::invalid_argument("Command time moved backwards");
}

void Workflow::requireOwner(const std::string& member) const {
    if (status() != Status::inProgress || stages_.back().owner != member) {
        throw Conflict("Only the current owner can perform this operation");
    }
}

void Workflow::changed(Timestamp now) {
    lastChangedAt_ = now;
    ++revision_;
}

void Workflow::beginStage(std::string member, Timestamp now, Timestamp checkpoint) {
    requireText(member, "Member is required");
    requireFuture(now, checkpoint);
    const bool closePrevious = status() == Status::inProgress;
    stages_.push_back({std::move(member), now, checkpoint, std::nullopt, 0});
    if (closePrevious) stages_[stages_.size() - 2].endedAt = now;
    offer_.reset();
    changed(now);
}

void Workflow::claim(Revision expected, std::string member, Timestamp now, Timestamp checkpoint) {
    check(expected, now);
    if (status() != Status::queued) throw Conflict("Event is already claimed");
    if (activeOffer(now)) throw Conflict("Event has a pending directed invitation");
    beginStage(std::move(member), now, checkpoint);
}

void Workflow::propose(Revision expected, const std::string& actor, std::string recipient,
                       Timestamp now, Timestamp dueAt) {
    check(expected, now);
    requireText(actor, "Sender is required");
    requireText(recipient, "Recipient is required");
    requireFuture(now, dueAt);
    if (status() == Status::inProgress) requireOwner(actor);
    if (actor == recipient) throw std::invalid_argument("Recipient must differ from sender");
    if (activeOffer(now)) {
        throw Conflict("Cancel the current offer before replacing it");
    }
    offer_ = Offer{actor, std::move(recipient), dueAt};
    changed(now);
}

void Workflow::accept(Revision expected, const std::string& member, Timestamp now, Timestamp checkpoint) {
    check(expected, now);
    const auto* pending = activeOffer(now);
    if (!pending || pending->recipient != member) {
        throw Conflict("Member has no valid offer");
    }
    beginStage(member, now, checkpoint);
}

void Workflow::cancelOffer(Revision expected, const std::string& actor, Timestamp now) {
    check(expected, now);
    if (!offer_ || (actor != offer_->sender && actor != offer_->recipient)) {
        throw Conflict("Only the sender or recipient can cancel an offer");
    }
    offer_.reset();
    changed(now);
}

void Workflow::setCheckpoint(Revision expected, const std::string& member, Timestamp now, Timestamp dueAt) {
    check(expected, now);
    requireOwner(member);
    requireFuture(now, dueAt);
    stages_.back().checkpointAt = dueAt;
    changed(now);
}

void Workflow::setEffort(Revision expected, const std::string& member, Timestamp now, int minutes) {
    check(expected, now);
    requireOwner(member);
    if (minutes < 0) throw std::invalid_argument("Effort cannot be negative");
    stages_.back().effortMinutes = minutes;
    changed(now);
}

void Workflow::recordProgress(Revision expected, const std::string& member, Timestamp now) {
    check(expected, now);
    requireOwner(member);
    changed(now);
}

void Workflow::classify(Revision expected, std::string group, Timestamp now) {
    if (expected != revision_) throw Conflict("Workflow revision changed");
    if (now < lastChangedAt_) throw std::invalid_argument("Command time moved backwards");
    requireText(group, "Group is required");
    queue_ = std::move(group);
    changed(now);
}

void Workflow::returnToQueue(Revision expected, const std::string& member, std::string queue, Timestamp now) {
    check(expected, now);
    requireOwner(member);
    requireText(queue, "Queue is required");
    stages_.back().endedAt = now;
    queue_ = std::move(queue);
    queuedAt_ = now;
    offer_.reset();
    changed(now);
}

void Workflow::complete(Revision expected, const std::string& member, Timestamp now, std::string conclusion) {
    check(expected, now);
    requireOwner(member);
    requireText(conclusion, "Conclusion is required");
    stages_.back().endedAt = now;
    conclusion_ = std::move(conclusion);
    completedAt_ = now;
    offer_.reset();
    changed(now);
}

}  // namespace issuetrace::relay
