#pragma once

#include "issuetrace/issue_store.hpp"

#include <QByteArray>
#include <QStringList>

namespace local_materials {

inline constexpr int returnTextLimit = 16 * 1024;

[[nodiscard]] QByteArray returnPayload(const issuetrace::IssueStore& store, const QString& issueId,
                   const QString& progress, const QString& minutes,
                   const QStringList& ids, qint64 expectedRevision);
void prepareReturn(const issuetrace::IssueStore& store, const QString& issueId,
                   const QString& destination, const QString& progress, const QString& minutes,
                   const QStringList& ids, qint64 expectedRevision = -1);
[[nodiscard]] issuetrace::RelayImportResult importRelayBytes(issuetrace::IssueStore& store, const QByteArray& bytes,
    const issuetrace::RelayLink* expected, const QString& actor);
constexpr qint64 batchLimitBytes = 100 * 1024 * 1024;
[[nodiscard]] issuetrace::RelayImportResult importRelayArchive(
    issuetrace::IssueStore& store, const QString& path);

[[nodiscard]] std::filesystem::path nativePath(const QString& path);
[[nodiscard]] issuetrace::TimelineEntry importRecord(
    issuetrace::IssueStore& store, const QString& issueId,
    const QString& type, const QString& content, const QStringList& files = {},
    const QByteArray& screenshot = {});
[[nodiscard]] QString archiveIssue(
    const issuetrace::IssueStore& store, const QString& issueId,
    const QString& destination, const std::optional<QStringList>& entryIds = std::nullopt);

}  // namespace local_materials
