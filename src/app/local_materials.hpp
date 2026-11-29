#pragma once

#include "issuetrace/issue_store.hpp"

#include <QByteArray>
#include <QStringList>

namespace local_materials {

constexpr qint64 batchLimitBytes = 100 * 1024 * 1024;

[[nodiscard]] std::filesystem::path nativePath(const QString& path);
[[nodiscard]] issuetrace::TimelineEntry importRecord(
    issuetrace::IssueStore& store, const QString& issueId,
    const QString& type, const QString& content, const QStringList& files = {},
    const QByteArray& screenshot = {});
[[nodiscard]] QString archiveIssue(
    const issuetrace::IssueStore& store, const QString& issueId,
    const QString& destination, const std::optional<QStringList>& entryIds = std::nullopt);

}  // namespace local_materials
