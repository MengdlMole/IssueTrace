#pragma once

#include "draft_buffer.hpp"
#include <QVariantList>

namespace team_tasks {
QVariantList resolve(const issuetrace::IssueStore& store, const DraftBuffer& drafts,
                     const QString& instance, const QVariantList& rows, const QString& view);
QVariantMap summarize(const QVariantList& rows, qint64 nowSeconds);
}
