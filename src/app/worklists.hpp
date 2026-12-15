#pragma once

#include <QDateTime>
#include <QVariantMap>

// Rows already match the editor search, priority and sort order.
QVariantMap buildWorklists(const QVariantList& rows, const QDateTime& now);
