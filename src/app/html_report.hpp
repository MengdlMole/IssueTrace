#pragma once

#include "issuetrace/issue_store.hpp"
#include <QString>

namespace html_report {
void write(const issuetrace::IssueStore& store, const std::vector<issuetrace::StoredIssue>& issues,
           const QString& destination, bool includeContent);
}
