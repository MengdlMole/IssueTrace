#include "issue_groups.hpp"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>
#include <limits>

QVariantList buildIssueGroups(const std::vector<issuetrace::StoredIssue>& issues,
                              const std::optional<std::string>& savedOrder) {
    QHash<QString, int> counts;
    QHash<QString, QStringList> children;
    int ungrouped = 0;
    for (const auto& issue : issues) {
        const auto parts = QString::fromStdString(issue.groupName).split('/', Qt::SkipEmptyParts);
        if (parts.isEmpty()) ++ungrouped;
        QString parent;
        for (const auto& part : parts) {
            const auto path = parent.isEmpty() ? part : parent + '/' + part;
            if (++counts[path] == 1) children[parent].append(path);
            parent = path;
        }
    }

    QHash<QString, qsizetype> ranks;
    if (savedOrder) {
        const auto order = QJsonDocument::fromJson(QByteArray::fromStdString(*savedOrder)).array();
        for (qsizetype i = 0; i < order.size(); ++i) ranks.tryEmplace(order.at(i).toString(), i);
    }
    const auto rank = [&](const QString& path) {
        return ranks.value(path, std::numeric_limits<qsizetype>::max());
    };
    QVariantList result;
    result.reserve(counts.size() + 2);
    auto add = [&](const QString& path, const QString& label, qlonglong count, bool draggable) {
        result.append(QVariantMap{{"path", path}, {"label", label}, {"depth", path.count('/')},
            {"count", count}, {"hasChildren", draggable && children.contains(path)},
            {"draggable", draggable}});
    };
    add({}, "全部事件", issues.size(), false);
    add("__default__", "默认分组", ungrouped, false);
    const auto visit = [&](auto&& self, const QString& parent) -> void {
        auto siblings = children.take(parent);
        std::sort(siblings.begin(), siblings.end(), [&](const auto& left, const auto& right) {
            const auto a = rank(left), b = rank(right);
            return a != b ? a < b : QString::localeAwareCompare(left, right) < 0;
        });
        for (const auto& path : siblings) {
            add(path, path.section('/', -1), counts.value(path), true);
            self(self, path);
        }
    };
    visit(visit, QString{});
    return result;
}
