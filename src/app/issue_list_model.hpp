#pragma once

#include <QAbstractListModel>
#include <QVariantList>
#include <algorithm>
#include <utility>

// Preserve delegates on ordinary edits. Reorders and complex filter changes
// fall back to a reset with the viewport anchored by IssueInbox.
class IssueListModel final : public QAbstractListModel {
public:
    int rowCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : int(rows_.size());
    }
    QHash<int, QByteArray> roleNames() const override { return {{Qt::UserRole, "issue"}}; }
    QVariant data(const QModelIndex& index, int role) const override {
        if (!index.isValid() || role != Qt::UserRole) return {};
        return rows_.value(index.row());
    }
    const QVariantList& rows() const { return rows_; }

    void replace(QVariantList next) {
        const int oldSize = rowCount(), newSize = int(next.size());
        int first = 0;
        while (first < oldSize && first < newSize && rows_.at(first) == next.at(first)) ++first;
        if (first == oldSize && first == newSize) return;
        int end = oldSize, nextEnd = newSize;
        while (end > first && nextEnd > first && rows_.at(end - 1) == next.at(nextEnd - 1)) {
            --end;
            --nextEnd;
        }
        if (end == first) {
            beginInsertRows({}, first, nextEnd - 1);
            rows_ = std::move(next);
            endInsertRows();
        } else if (nextEnd == first) {
            beginRemoveRows({}, first, end - 1);
            rows_ = std::move(next);
            endRemoveRows();
        } else if (end == nextEnd && next.at(first).toMap().value("id") == rows_.at(first).toMap().value("id")
                   && end == first + 1) {
            rows_ = std::move(next);
            emit dataChanged(index(first), index(first), {Qt::UserRole});
        } else if (end == nextEnd && end > first + 1 &&
                   next.at(first).toMap().value("id") == rows_.at(end - 1).toMap().value("id") &&
                   std::equal(rows_.cbegin() + first, rows_.cbegin() + end - 1, next.cbegin() + first + 1)) {
            // A newly updated event moved to the top of its sort range.
            beginMoveRows({}, end - 1, end - 1, {}, first);
            rows_.move(end - 1, first);
            endMoveRows();
            rows_ = std::move(next);
            emit dataChanged(index(first), index(first), {Qt::UserRole});
        } else {
            beginResetModel();
            rows_ = std::move(next);
            endResetModel();
        }
    }

private:
    QVariantList rows_;
};
