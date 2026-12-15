#pragma once

#include "issuetrace/issue_store.hpp"

#include <QByteArray>
#include <QString>

namespace event_service {

struct NewEvent {
    QString title, reporter, description, group, tags, owner, version, service, ticket, priority;
};

struct DescriptionImage {
    QString name, mime;
    QByteArray bytes;
};

std::string normalizedGroup(const QString& value);
std::string normalizedTags(QString value);
[[nodiscard]] issuetrace::StoredIssue create(issuetrace::IssueStore& store, const NewEvent& input,
    std::span<const DescriptionImage> images = {}, bool consumeQuickDraft = false);
void addDescriptionImage(issuetrace::IssueStore& store, const std::string& id, const DescriptionImage& image);

}  // namespace event_service
