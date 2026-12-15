#pragma once

#include <QVariantMap>

namespace issuetrace { class IssueStore; }

QVariantMap buildTimeDashboard(const issuetrace::IssueStore& store, const QString& startDate,
                               const QString& endDate, const QString& dimension, qint64 now);
