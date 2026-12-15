#include "team_tasks.hpp"

#include <algorithm>

namespace team_tasks {

QVariantList resolve(const issuetrace::IssueStore& store, const DraftBuffer& drafts,
                     const QString& instance, const QVariantList& rows, const QString& view) {
    std::vector<std::int64_t> ids;
    for (const auto& item : rows) {
        const auto row = item.toMap();
        if (view == "mine" || (view == "refresh" && row.value("mine").toBool()))
            ids.push_back(row.value("id").toLongLong());
    }
    const auto states = store.relayInboxStates(instance.toStdString(), ids);
    QVariantList result;
    result.reserve(rows.size());
    for (const auto& item : rows) {
        auto row = item.toMap();
        if (view != "refresh") {
            row["mine"] = view == "mine";
            row["incoming"] = view == "incoming";
        }
        if (row.value("mine").toBool()) {
            // Keep only list fields. Full progress and materials are fetched via history.
            const auto source = row;
            row = {{"mine", true}, {"id", source.value("id")}, {"revision", source.value("revision")},
                   {"title", source.value("title")}, {"offer", source.value("offer")},
                   {"nextCheckpointAt", source.value("nextCheckpointAt")}};
            const auto it = states.find(row.value("id").toLongLong());
            const bool found = it != states.end();
            const auto followup = source.value("followup").toMap();
            bool checkpoint = followup.value("checkpoint").toBool() || source.value("checkpointOverdue").toBool();
            bool handoff = followup.value("offer").toBool() || source.value("handoffOverdue").toBool();
            for (const auto& action : source.value("followupActions").toList()) {
                const auto reason = action.toMap().value("reason").toString();
                checkpoint |= reason == "checkpoint";
                handoff |= reason == "handoff";
            }
            row["checkpointOverdue"] = checkpoint;
            row["handoffOverdue"] = handoff;
            row["localRevision"] = qint64(found ? it->second.link.revision : -1);
            row["deleted"] = found && it->second.link.deleted;
            const auto id = found ? QString::fromStdString(it->second.link.issueId) : QString{};
            row["localId"] = id;
            QStringList labels;
            if (found && !it->second.link.deleted) {
                const auto& state = it->second;
                if (drafts.hasText(DraftBuffer::returnKey(id, "progress"), state.progress)) labels << "进展";
                if (drafts.hasText(DraftBuffer::returnKey(id, "propose"), state.handoff)) labels << "移交";
                if (drafts.hasText(DraftBuffer::returnKey(id, "complete"), state.closure)) labels << "结案";
            }
            row["draft"] = labels.join("、");
        }
        result.append(std::move(row));
    }
    return result;
}

QVariantMap summarize(const QVariantList& rows, qint64 nowSeconds) {
    struct Task { qint64 due; QVariantMap row; };
    std::vector<Task> tasks;
    qint64 nextChange = 0;
    int urgentCount = 0, incomingCount = 0, materialCount = 0, draftCount = 0;
    for (const auto& item : rows) {
        auto row = item.toMap();
        const bool mine = row.value("mine").toBool();
        const bool incoming = row.value("incoming").toBool();
        const auto offer = row.value("offer").toMap().value("dueAt").toLongLong();
        const auto checkpoint = mine ? row.value("nextCheckpointAt").toLongLong() : 0;
        const auto due = offer && checkpoint ? std::min(offer, checkpoint) : std::max(offer, checkpoint);
        constexpr int lead = 30 * 60;
        const bool urgent = (due > 0 && due <= nowSeconds + lead) ||
            (mine && (row.value("checkpointOverdue").toBool() || row.value("handoffOverdue").toBool()));
        if (!urgent && due > nowSeconds + lead && (!nextChange || due - lead < nextChange))
            nextChange = due - lead;
        const bool unavailable = row.value("deleted").toBool() || row.value("error").toBool();
        const bool materials = mine && !unavailable &&
            row.value("localRevision").toLongLong() < row.value("revision").toLongLong();
        const bool draft = !row.value("draft").toString().isEmpty();
        if (!incoming && !urgent && !materials && !draft && !unavailable) continue;
        urgentCount += urgent;
        incomingCount += incoming;
        materialCount += materials;
        draftCount += draft;
        row["due"] = due;
        row["urgent"] = urgent;
        row["materials"] = materials;
        tasks.push_back({due, std::move(row)});
    }
    std::stable_sort(tasks.begin(), tasks.end(), [](const auto& a, const auto& b) {
        return a.due && (!b.due || a.due < b.due);
    });
    QVariantList items;
    items.reserve(tasks.size());
    for (auto& task : tasks) items.append(std::move(task.row));
    return {{"items", items}, {"nextChange", nextChange}, {"all", items.size()},
            {"urgent", urgentCount}, {"incoming", incomingCount},
            {"materials", materialCount}, {"draft", draftCount}};
}
}
