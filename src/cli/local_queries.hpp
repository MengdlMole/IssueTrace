#pragma once

#include "issuetrace/issue_store.hpp"

#include <QJsonObject>
#include <QDateTime>
#include <QMap>
#include <QString>

namespace local_queries {

using Parameters = QMap<QString, QString>;

QJsonObject issueFields(const issuetrace::StoredIssue& issue,
                        qint64 asOf = QDateTime::currentMSecsSinceEpoch());
QJsonObject create(issuetrace::IssueStore& store, const QJsonObject& fields);
QJsonObject detail(const issuetrace::IssueStore& store, const QString& id, bool withContent);
std::vector<issuetrace::StoredIssue> select(const issuetrace::IssueStore& store, const Parameters& params);
QJsonObject report(const std::vector<issuetrace::StoredIssue>& events, const Parameters& params);
void writeTable(const std::vector<issuetrace::StoredIssue>& events, const QJsonObject& report, const QString& output);
QJsonObject archiveBatch(const issuetrace::IssueStore& store, const std::vector<issuetrace::StoredIssue>& events,
                         const QString& output, bool overviewOnly);
int serve(issuetrace::IssueStore& store, int port, bool allowCreate, bool allowRecord);

}
