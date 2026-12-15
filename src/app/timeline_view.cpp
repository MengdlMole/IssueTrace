#include "timeline_view.hpp"
#include <QDateTime>
#include <QUrl>
#include <algorithm>

namespace {
constexpr int pageSize = 100;

QVariantMap displayRow(const issuetrace::TimelineEntry& entry, const std::filesystem::path& workspace,
                       QVariantMap* counts) {
    QVariantMap value;
    value.insert(QStringLiteral("id"), QString::fromStdString(entry.id));
    value.insert(QStringLiteral("type"), QString::fromStdString(entry.type));
    value.insert(QStringLiteral("content"), QString::fromStdString(entry.contentMarkdown));
    auto stamp = QDateTime::fromMSecsSinceEpoch(entry.occurredAt).toString(Qt::ISODate);
    stamp.replace('T', ' ');
    if (counts) {
        auto& count = (*counts)[stamp.left(10)];
        count = count.toInt() + 1;
    }
    value.insert(QStringLiteral("occurredAt"), stamp);
    value.insert(QStringLiteral("entryVersion"), static_cast<qlonglong>(entry.updatedAt));
    value.insert(QStringLiteral("occurredAtMs"),
                 static_cast<qlonglong>(entry.occurredAt));
    QVariantList attachments;
    for (const auto& attachment : entry.attachments) {
        QVariantMap item;
        item.insert(QStringLiteral("id"), QString::fromStdString(attachment.id));
        item.insert(QStringLiteral("name"), QString::fromStdString(attachment.originalName));
        item.insert(QStringLiteral("mimeType"), QString::fromStdString(attachment.mimeType));
        item.insert(QStringLiteral("size"),
                    static_cast<qlonglong>(attachment.byteSize));
        item.insert(QStringLiteral("sha256"), QString::fromStdString(attachment.sha256));
        const auto absolute = workspace /
                              std::filesystem::path(attachment.relativePath);
#ifdef _WIN32
        const auto localPath = QString::fromStdWString(absolute.wstring());
#else
        const auto localPath = QString::fromStdString(absolute.string());
#endif
        item.insert(QStringLiteral("url"), QUrl::fromLocalFile(localPath));
        attachments.push_back(std::move(item));
    }
    value.insert(QStringLiteral("attachments"), attachments);
    return value;
}
}

TimelineView::Page TimelineView::search(const issuetrace::IssueStore& store, const QString& id,
                                        const QString& term, const QString& type, int limit) {
    Page result;
    store.visitTimeline(id.toStdString(), type.toStdString(), [&](const auto& entry) {
        const auto contains = [&](const std::string& value) {
            return QString::fromStdString(value).contains(term, Qt::CaseInsensitive);
        };
        if (!term.isEmpty() && !contains(entry.contentMarkdown) &&
            !std::ranges::any_of(entry.attachments, [&](const auto& file) { return contains(file.originalName); }))
            return;
        if (++result.total <= limit)
            result.rows.append(displayRow(entry, store.workspaceRoot(), &result.days));
    });
    return result;
}

bool TimelineView::filter(const issuetrace::IssueStore& store, QString term, QString type) {
    term = term.trimmed();
    if (term == term_ && type == type_) return false;
    filtered_ = term.isEmpty() && type.isEmpty() ? Page{} : search(store, id_, term, type, pageSize);
    term_ = std::move(term);
    type_ = std::move(type);
    return true;
}

void TimelineView::refresh(const issuetrace::IssueStore& store, const QString& id, bool append) {
    const auto version = store.dataVersion();
    const bool same = id == id_;
    const bool searching = same && (!term_.isEmpty() || !type_.isEmpty());
    const bool extend = append && same && version == version_;
    const auto key = id.toStdString();
    Page base = extend ? base_ : Page{};
    if (!extend || !searching) {
        const int loaded = same ? int(base_.rows.size()) : 0;
        const int limit = extend ? pageSize : std::max(pageSize, loaded + (append && !searching ? pageSize : 0));
        if (!extend) base.total = store.timelineCount(key);
        for (const auto& entry : store.listTimelineEntries(key, limit, extend ? loaded : 0))
            base.rows.append(displayRow(entry, store.workspaceRoot(), &base.days));
    }
    Page filtered;
    if (searching)
        filtered = search(store, id, term_, type_, std::max(pageSize, int(filtered_.rows.size()) + (append ? pageSize : 0)));
    if (extend && store.dataVersion() != version) {
        refresh(store, id);
        return;
    }
    if (!same) { term_.clear(); type_.clear(); }
    if (!extend) full_.clear();
    id_ = id;
    version_ = version;
    base_ = std::move(base);
    filtered_ = std::move(filtered);
}

QVariantList TimelineView::complete(const issuetrace::IssueStore& store) {
    if (base_.rows.size() >= base_.total) return base_.rows;
    if (full_.isEmpty()) {
        QVariantList rows;
        store.visitTimeline(id_.toStdString(), {}, [&](const auto& entry) {
            rows.append(displayRow(entry, store.workspaceRoot(), nullptr));
        });
        full_ = std::move(rows);
    }
    return full_;
}
