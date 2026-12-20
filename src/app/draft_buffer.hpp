#pragma once

#include "issuetrace/issue_store.hpp"
#include <QTimer>
#include <QVariantMap>

class DraftBuffer {
public:
    DraftBuffer();
    QTimer timer;
    void queue(const QString& key, const QString& text);
    void queueForm(const QString& key, const QVariantMap& form);
    void forget(const QString& key);
    void flush(issuetrace::IssueStore* store, issuetrace::IssueStore::DraftWrite mode = issuetrace::IssueStore::DraftWrite::Wait);
    QString read(const issuetrace::IssueStore& store, const QString& key) const;
    QVariantMap entries(const issuetrace::IssueStore& store) const;
    bool hasText(const QString& key, bool stored) const;
    static QString returnKey(const QString& id, const QString& operation);

private:
    std::unordered_map<std::string, QVariant> pending_;
};
