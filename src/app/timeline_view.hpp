#pragma once

#include "issuetrace/issue_store.hpp"
#include <QVariantList>
#include <QVariantMap>

// The unfiltered page stays intact while searching. Full-history consumers
// (archive, team evidence, details) never depend on the current filter.
class TimelineView {
public:
    void refresh(const issuetrace::IssueStore& store, const QString& id, bool append = false);
    bool filter(const issuetrace::IssueStore& store, QString term, QString type);
    QVariantList complete(const issuetrace::IssueStore& store);
    const QVariantList& page() const { return active().rows; }
    const QVariantMap& counts() const { return active().days; }
    int matches() const { return active().total; }
    int total() const { return base_.total; }
    const QString& issueId() const { return id_; }
    const QVariantList& loaded() const { return full_.isEmpty() ? page() : full_; }

private:
    struct Page {
        QVariantList rows;
        QVariantMap days;
        int total{};
    };
    const Page& active() const { return term_.isEmpty() && type_.isEmpty() ? base_ : filtered_; }
    static Page search(const issuetrace::IssueStore& store, const QString& id,
                       const QString& term, const QString& type, int limit);
    Page base_, filtered_;
    QString id_, term_, type_;
    qint64 version_{};
    QVariantList full_;
};
