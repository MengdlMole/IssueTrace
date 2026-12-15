#pragma once

#include "issuetrace/issue_store.hpp"
#include <QVariantList>

QVariantList buildIssueGroups(const std::vector<issuetrace::StoredIssue>& issues,
                              const std::optional<std::string>& savedOrder);
