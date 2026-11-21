#pragma once
#include "SearchEngine.hpp"
#include <QAbstractListModel>
#include <QStringList>
#include <QStyledItemDelegate>
#include <vector>

// Flat list of search results.
class ResultModel : public QAbstractListModel {
public:
    enum Role { PathRole = Qt::UserRole + 1, DirRole, IsDirRole };
    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &idx, int role) const override;
    void setItems(std::vector<mango::search::Result> items);
    int rowOfPath(const QString &path) const; // -1 if the path is not in the list

private:
    std::vector<mango::search::Result> items_;
};

// Row: icon, name with the matched letters highlighted, and the dimmed folder on the right.
class ResultDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void setQuery(const QString &query);
    QSize sizeHint(const QStyleOptionViewItem &o, const QModelIndex &) const override;
    void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &idx) const override;

private:
    QList<bool> highlightMask(const QString &name) const;
    QStringList tokens_;
};