// SPDX-License-Identifier: GPL-3.0-or-later
#include "workflow.hpp"

#include <stdexcept>

using namespace issuetrace::relay;

void require(bool value) {
    if (!value) throw std::runtime_error("Relay workflow assertion failed");
}

template<class Command>
void rejects(Command command) {
    try {
        command();
    } catch (const Conflict&) {
        return;
    }
    throw std::runtime_error("Expected Relay workflow conflict");
}

int main() {
    Workflow event("payments", 10);
    event.propose(0, "reporter", "A", 11, 20);
    rejects([&] { event.claim(1, "B", 14, 40); });
    event.accept(1, "A", 15, 30);
    event.setEffort(2, "A", 17, 6);
    event.propose(3, "A", "B", 18, 29);
    require(event.deadlines(10).earliest() == 29);
    require(!event.followups(28, 10).offerOverdue && event.followups(29, 10).offerOverdue);
    require(event.followups(30, 10).offerOverdue);
    require(event.followups(30, 10).checkpointOverdue);
    require(event.stages().size() == 1 && event.stages().back().owner == "A");
    rejects([&] { event.accept(4, "C", 30, 50); });
    event.accept(4, "B", 30, 50);
    rejects([&] { event.accept(4, "B", 31, 55); });
    event.setCheckpoint(5, "B", 31, 60);
    event.propose(6, "B", "A", 40, 48);
    event.accept(7, "A", 41, 60);
    event.complete(8, "A", 45, "Verified");
    require(event.status() == Status::completed && event.stages().size() == 3);
    require(event.stages()[0].endedAt == 30 && event.stages()[0].effortMinutes == 6);
    require(event.stages()[1].owner == "B" && event.stages()[1].endedAt == 41);
    require(event.stages()[2].owner == "A" && event.stages()[2].endedAt == 45);
    require(!event.followups(100, 10).checkpointOverdue);
    require(!event.deadlines(10).earliest());
    require(event.conclusion() == "Verified");

    Workflow expired("triage", 10);
    expired.propose(0, "reporter", "A", 10, 12);
    require(expired.deadlines(10).earliest() == 20);
    require(expired.activeOffer(11) != nullptr);
    require(expired.activeOffer(12) == nullptr && !expired.followups(12, 10).offerOverdue);
    rejects([&] { expired.accept(1, "A", 12, 30); });
    expired.claim(1, "B", 12, 31);
    rejects([&] { expired.claim(1, "C", 12, 31); });
    expired.returnToQueue(2, "B", "payments", 15);
    require(expired.status() == Status::queued && expired.queue() == "payments");
    require(!expired.followups(19, 5).queueOverdue);
    require(expired.followups(20, 5).queueOverdue);
}
