#include "variantlistmodel.h"

VariantListModel::VariantListModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int VariantListModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    return m_items.size();
}

QVariant VariantListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_items.size())
        return QVariant();

    const QVariantMap map = m_items.at(index.row()).toMap();
    const QByteArray name = m_roles.value(role);
    if (name.isEmpty())
        return QVariant();
    return map.value(QString::fromUtf8(name));
}

QHash<int, QByteArray> VariantListModel::roleNames() const
{
    return m_roles;
}

QVariantMap VariantListModel::get(int row) const
{
    if (row < 0 || row >= m_items.size())
        return QVariantMap();
    return m_items.at(row).toMap();
}

void VariantListModel::clear()
{
    if (m_items.isEmpty())
        return;
    beginResetModel();
    m_items.clear();
    endResetModel();
    emit countChanged();
}

void VariantListModel::setItems(const QVariantList &items)
{
    beginResetModel();
    m_items = items;
    if (!m_items.isEmpty())
        rebuildRoles(m_items.first().toMap());
    endResetModel();
    emit countChanged();
}

void VariantListModel::appendItems(const QVariantList &items)
{
    if (items.isEmpty())
        return;
    if (m_items.isEmpty())
        rebuildRoles(items.first().toMap());

    beginInsertRows(QModelIndex(), m_items.size(), m_items.size() + items.size() - 1);
    m_items.append(items);
    endInsertRows();
    emit countChanged();
}

void VariantListModel::appendItem(const QVariantMap &item)
{
    appendItems({item});
}

void VariantListModel::rebuildRoles(const QVariantMap &sample)
{
    m_roles.clear();
    m_roleIds.clear();
    int id = Qt::UserRole + 1;
    for (auto it = sample.constBegin(); it != sample.constEnd(); ++it) {
        m_roles.insert(id, it.key().toUtf8());
        m_roleIds.insert(it.key().toUtf8(), id);
        ++id;
    }
}
