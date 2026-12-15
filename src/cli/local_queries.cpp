#include "local_queries.hpp"
#include "event_service.hpp"

#include "issuetrace/xlsx_exporter.hpp"
#include "local_materials.hpp"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QUuid>

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace local_queries {
namespace {

QString text(const std::string& value) { return QString::fromStdString(value); }

QStringList tags(const issuetrace::StoredIssue& event) {
    auto values = text(event.tags).split(u',', Qt::SkipEmptyParts);
    for (auto& value : values) value = value.trimmed();
    values.removeAll(QString{});
    values.removeDuplicates();
    return values;
}

QString dateField(const Parameters& params) {
    const auto field = params.value("dateField", "created");
    if (field != "created" && field != "updated" && field != "completed")
        throw std::invalid_argument("dateField must be created, updated or completed");
    return field;
}

std::optional<std::int64_t> eventTime(const issuetrace::StoredIssue& event, const QString& field) {
    if (field == "completed") return event.resolvedAt;
    return field == "updated" ? event.updatedAt : event.createdAt;
}

std::optional<std::int64_t> parseBoundary(const QString& value) {
    if (value.isEmpty()) return std::nullopt;
    bool ok = false;
    const auto seconds = value.toLongLong(&ok);
    if (ok && seconds >= 0 && seconds <= std::numeric_limits<std::int64_t>::max() / 1000) return seconds * 1000;
    const auto date = QDate::fromString(value, Qt::ISODate);
    if (date.isValid()) return date.startOfDay(QTimeZone::UTC).toMSecsSinceEpoch();
    throw std::invalid_argument("Time boundary must be a UTC date (YYYY-MM-DD) or Unix seconds");
}

QJsonArray attachmentFields(const std::vector<issuetrace::Attachment>& items) {
    QJsonArray result;
    for (const auto& item : items) {
        result.append(QJsonObject{{"id", text(item.id)}, {"name", text(item.originalName)},
                                  {"bytes", static_cast<qint64>(item.byteSize)}});
    }
    return result;
}

}

QJsonObject issueFields(const issuetrace::StoredIssue& event, qint64 asOf) {
    return {{"id", text(event.id)}, {"title", text(event.title)}, {"status", text(event.status)},
        {"group", text(event.groupName)}, {"tags", QJsonArray::fromStringList(tags(event))},
        {"owner", text(event.assignee)}, {"reporter", text(event.reporter)}, {"priority", text(event.priority)},
        {"service", text(event.service)}, {"version", text(event.version)}, {"ticket", text(event.ticket)},
        {"createdAtMs", static_cast<qint64>(event.createdAt)}, {"updatedAtMs", static_cast<qint64>(event.updatedAt)},
        {"completedAtMs", event.resolvedAt ? QJsonValue(static_cast<qint64>(*event.resolvedAt)) : QJsonValue()},
        {"trackedMs", static_cast<qint64>(event.trackedAt(asOf))}, {"asOfMs", asOf},
        {"settledMs", static_cast<qint64>(event.trackedMilliseconds)},
        {"timerRunning", event.timerStartedAt.has_value()},
        {"timerStartedAtMs", event.timerStartedAt ? QJsonValue(static_cast<qint64>(*event.timerStartedAt)) : QJsonValue()}};
}

QJsonObject create(issuetrace::IssueStore& store, const QJsonObject& fields) {
    const auto field = [&](const char* name, qsizetype limit) {
        const auto value = fields.value(name);
        if (value.isUndefined()) return QString{};
        const auto string = value.toString();
        if (!value.isString() || string.toUtf8().size() > limit || string.contains(QChar::Null))
            throw std::invalid_argument(std::string("Invalid field: ") + name);
        return string;
    };
    QStringList labels;
    const auto requested = fields.value("tags");
    if (!requested.isUndefined()) {
        const auto list = requested.toArray();
        if (!requested.isArray() || list.size() > 20) throw std::invalid_argument("Invalid tags");
        for (const auto& value : list) {
            const auto tag = value.toString().trimmed();
            if (!value.isString() || tag.isEmpty() || tag.contains(u',') || tag.contains(u'，') || tag.contains(QChar::Null) ||
                tag.toUtf8().size() > 80) throw std::invalid_argument("Invalid tag");
            labels.append(tag);
        }
        labels.removeDuplicates();
    }
    const auto event = event_service::create(store, {
        .title = field("title", 512), .reporter = field("reporter", 256),
        .description = field("description", 16384), .group = field("group", 512),
        .tags = labels.join(u','), .owner = field("owner", 256), .version = field("version", 256),
        .service = field("service", 256), .ticket = field("ticket", 256), .priority = field("priority", 16)});
    return {{"ok", true}, {"event", issueFields(event)}};
}

QJsonObject detail(const issuetrace::IssueStore& store, const QString& id, bool withContent) {
    const auto event = store.findIssue(id.toStdString());
    if (!event) return {};
    auto fields = issueFields(*event);
    if (const auto link = store.relayLink(event->id)) {
        fields.insert("relay", QJsonObject{{"instanceId", text(link->instanceId)},
            {"eventId", static_cast<qint64>(link->eventId)}, {"revision", static_cast<qint64>(link->revision)}});
    }
    if (withContent) {
        fields.insert("description", text(event->originalProblem));
        fields.insert("conclusion", text(event->conclusion));
    }
    QJsonArray records;
    for (const auto& record : store.listTimelineEntries(event->id)) {
        QJsonObject data{{"id", text(record.id)}, {"type", text(record.type)},
            {"occurredAtMs", static_cast<qint64>(record.occurredAt)},
            {"attachments", attachmentFields(record.attachments)}};
        if (withContent) data.insert("content", text(record.contentMarkdown));
        records.append(data);
    }
    return {{"ok", true}, {"event", fields}, {"records", records},
            {"attachments", attachmentFields(store.listDescriptionAttachments(event->id))}};
}

std::vector<issuetrace::StoredIssue> select(const issuetrace::IssueStore& store, const Parameters& params) {
    issuetrace::IssueQuery query;
    query.titleText = params.value("q").toStdString();
    query.status = params.value("status").toStdString();
    query.assignee = params.value("owner").toStdString();
    query.groupPath = event_service::normalizedGroup(params.value("group"));
    query.tag = params.value("tag").toStdString();
    const auto field = dateField(params);
    const auto from = parseBoundary(params.value("from"));
    const auto until = parseBoundary(params.value("until"));
    if (from && until && *from >= *until) throw std::invalid_argument("The start must precede the end");
    auto events = store.searchIssues(query);
    if (from || until) std::erase_if(events, [&](const auto& event) {
        const auto at = eventTime(event, field);
        return !at || (from && *at < *from) || (until && *at >= *until);
    });
    return events;
}

QJsonObject report(const std::vector<issuetrace::StoredIssue>& events, const Parameters& params) {
    const auto by = params.value("by", "group");
    const auto field = dateField(params);
    if (by != "group" && by != "tag" && by != "status" && by != "day" && by != "month")
        throw std::invalid_argument("by must be group, tag, status, day or month");
    QMap<QString, qint64> counts;
    for (const auto& event : events) {
        if (by == "tag") {
            auto labels = tags(event);
            if (labels.isEmpty()) labels.append(QString{});
            for (const auto& label : labels) ++counts[label];
        } else if (by == "day" || by == "month") {
            const auto at = eventTime(event, field);
            ++counts[at ? QDateTime::fromMSecsSinceEpoch(*at, QTimeZone::UTC)
                .toString(by == "day" ? "yyyy-MM-dd" : "yyyy-MM") : QString{}];
        } else {
            ++counts[text(by == "status" ? event.status : event.groupName)];
        }
    }
    QJsonArray buckets;
    for (auto item = counts.cbegin(); item != counts.cend(); ++item)
        buckets.append(QJsonObject{{"key", item.key()}, {"count", item.value()}});
    return {{"ok", true}, {"total", static_cast<qint64>(events.size())}, {"by", by}, {"dateField", field}, {"buckets", buckets}};
}

void writeTable(const std::vector<issuetrace::StoredIssue>& events, const QJsonObject& summary, const QString& output) {
    if (!output.endsWith(".xlsx", Qt::CaseInsensitive)) throw std::invalid_argument("Expected an .xlsx output path");
    issuetrace::XlsxTable table;
    if (!summary.isEmpty()) {
        table.headers = {summary.value("by").toString().toStdString(), "count"};
        for (const auto& value : summary.value("buckets").toArray()) {
            const auto row = value.toObject();
            table.rows.push_back({{row.value("key").toString().toStdString(), {}},
                                  {{}, {}, static_cast<double>(row.value("count").toInteger())}});
        }
    } else {
        table.headers = {"ID", "标题", "状态", "分组", "标签", "处理人", "提出人", "创建时间 (本地)", "更新时间 (本地)", "解决时间 (本地)", "累计处理时间 (毫秒)"};
        const auto asOf = QDateTime::currentMSecsSinceEpoch();
        for (const auto& event : events) {
            table.rows.push_back({{event.id, {}}, {event.title, {}}, {event.status, {}},
                {event.groupName, {}}, {event.tags, {}}, {event.assignee, {}}, {event.reporter, {}},
                {{}, event.createdAt}, {{}, event.updatedAt}, {{}, event.resolvedAt},
                {{}, {}, static_cast<double>(event.trackedAt(asOf))}});
        }
    }
    const auto bytes = issuetrace::buildXlsx(table);
    QSaveFile file(output);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(reinterpret_cast<const char*>(bytes.data()), bytes.size()) != static_cast<qint64>(bytes.size()) ||
        !file.commit()) throw std::runtime_error("Unable to write workbook");
}

QJsonObject archiveBatch(const issuetrace::IssueStore& store, const std::vector<issuetrace::StoredIssue>& events,
                         const QString& output, bool overviewOnly) {
    if (!QFileInfo(output).isDir()) throw std::invalid_argument("Choose an existing archive destination");
    QDir parent(QFileInfo(output).canonicalFilePath());
    QTemporaryDir staging(parent.filePath(".issuetrace-batch-XXXXXX"));
    if (!staging.isValid()) throw std::runtime_error("Unable to create archive staging directory");
    QJsonArray paths;
    const std::optional<QStringList> entries = overviewOnly ? std::optional(QStringList{}) : std::nullopt;
    const auto name = "IssueTrace-Desk-" + QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss") +
        "-" + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
    const auto target = parent.filePath(name);
    for (const auto& event : events) {
        const auto path = local_materials::archiveIssue(store, text(event.id), staging.path(), entries);
        paths.append(QDir(target).filePath(QFileInfo(path).fileName()));
    }
    if (!parent.rename(staging.path(), target)) throw std::runtime_error("Unable to publish batch archive");
    return {{"ok", true}, {"total", static_cast<qint64>(events.size())}, {"path", target}, {"archives", paths}};
}

}
