#include "html_report.hpp"

#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryFile>
#include <stdexcept>

namespace html_report {
void write(const issuetrace::IssueStore& store, const std::vector<issuetrace::StoredIssue>& issues,
           const QString& destination, bool includeContent) {
    if (!destination.endsWith(".html", Qt::CaseInsensitive))
        throw std::invalid_argument("请选择 .html 文件");
    if (QFile::exists(destination)) throw std::runtime_error("报告已存在，请更换文件名");
    QFile source(":/desk/templates/event-report.html");
    if (!source.open(QIODevice::ReadOnly)) throw std::runtime_error("无法读取事件报告模板");
    auto page = source.readAll();
    const auto now = QDateTime::currentMSecsSinceEpoch();
    const auto date = [](qint64 ms) {
        return QDateTime::fromMSecsSinceEpoch(ms).toString("yyyy-MM-dd HH:mm:ss");
    };
    const auto text = [](const std::string& value) { return QString::fromStdString(value); };
    std::unordered_map<std::string, std::string> progress;
    if (includeContent && !issues.empty()) progress = store.currentProgressByIssue();
    QJsonArray rows;
    for (const auto& issue : issues) {
        const auto conclusion = text(issue.conclusion);
        QJsonObject row{
            {"title", text(issue.title)}, {"status", text(issue.status)}, {"priority", text(issue.priority)},
            {"group", text(issue.groupName)}, {"owner", text(issue.assignee)}, {"tags", text(issue.tags)},
            {"service", text(issue.service)}, {"version", text(issue.version)}, {"ticket", text(issue.ticket)},
            {"created", date(issue.createdAt)}, {"updated", date(issue.updatedAt)},
            {"resolved", issue.resolvedAt ? date(*issue.resolvedAt) : QString{}},
            {"ms", static_cast<qint64>(issue.trackedAt(now))}, {"hasConclusion", !conclusion.trimmed().isEmpty()}
        };
        if (includeContent) {
            row.insert("conclusion", conclusion);
            if (const auto it = progress.find(issue.id); it != progress.end())
                row.insert("progress", text(it->second));
        }
        rows.append(row);
    }
    const QJsonObject report{{"generated", date(now)}, {"details", includeContent}, {"rows", rows}};
    // Never let user text terminate the inert JSON script element.
    auto data = QJsonDocument(report).toJson(QJsonDocument::Compact);
    data.replace("<", "\\u003c");
    page.replace("@REPORT_DATA@", data);
    QTemporaryFile output(destination + ".XXXXXX");
    if (!output.open() || output.write(page) != page.size() || !output.flush() || !output.rename(destination))
        throw std::runtime_error("写入事件报告失败，请检查路径、权限及同名文件");
    output.setAutoRemove(false);
}
}
