#include "variantlistmodel.h"

#include <utility>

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

    const QByteArray name = m_roles.value(role);
    if (name.isEmpty())
        return QVariant();
    return m_items.at(index.row()).value(QString::fromUtf8(name));
}

QHash<int, QByteArray> VariantListModel::roleNames() const
{
    return m_roles;
}

QVariantMap VariantListModel::get(int row) const
{
    if (row < 0 || row >= m_items.size())
        return QVariantMap();
    return m_items.at(row);
}

void VariantListModel::updateItem(int row, const QVariantMap &patch)
{
    if (row < 0 || row >= m_items.size() || patch.isEmpty())
        return;

    QVariantMap map = m_items.at(row);
    bool changed = false;
    for (auto it = patch.constBegin(); it != patch.constEnd(); ++it) {
        if (map.value(it.key()) != it.value()) {
            map.insert(it.key(), it.value());
            changed = true;
        }
    }
    if (!changed)
        return;

    const QVector<QVariantMap> one{patch};
    bool newRoles = false;
    for (auto it = patch.constBegin(); it != patch.constEnd(); ++it) {
        if (!m_roleIds.contains(it.key().toUtf8())) {
            newRoles = true;
            break;
        }
    }

    if (newRoles) {
        // 新出现的 key 必须先更新 roleNames 再做模型 reset：
        // QML 委托在创建时按 roleNames 建属性，layoutChanged / dataChanged 不会重建它们
        beginResetModel();
        mergeRoles(one);
        m_items[row] = map;
        endResetModel();
        return;
    }

    QVector<int> roles;
    for (auto it = patch.constBegin(); it != patch.constEnd(); ++it)
        roles.append(m_roleIds.value(it.key().toUtf8()));
    m_items[row] = map;
    emit dataChanged(index(row), index(row), roles);
}

void VariantListModel::clear()
{
    if (m_items.isEmpty() && m_roles.isEmpty())
        return;
    beginResetModel();
    m_items.clear();
    m_roles.clear();
    m_roleIds.clear();
    m_nextRoleId = Qt::UserRole + 1;
    endResetModel();
    emit countChanged();
}

void VariantListModel::setItems(const QVariantList &items)
{
    QVector<QVariantMap> maps;
    maps.reserve(items.size());
    for (const QVariant &value : items)
        maps.append(value.toMap());
    beginResetModel();
    m_items = std::move(maps);
    rebuildRoles(m_items);
    endResetModel();
    emit countChanged();
}

void VariantListModel::appendItems(const QVariantList &items)
{
    if (items.isEmpty())
        return;
    QVector<QVariantMap> maps;
    maps.reserve(items.size());
    for (const QVariant &value : items)
        maps.append(value.toMap());
    bool newRoles = false;
    for (const QVariantMap &map : maps) {
        for (auto it = map.constBegin(); it != map.constEnd(); ++it) {
            if (!m_roleIds.contains(it.key().toUtf8())) {
                newRoles = true;
                break;
            }
        }
        if (newRoles)
            break;
    }
    if (newRoles) {
        // 角色表变了（例如后面几行才带上新字段）必须让视图重新绑定：QML 委托在创建时
        // 把 model.xxx 映射成固定 role id，实测 layoutChanged 不会让它看到新角色，
        // 只有 modelReset 才会重建 roleNames。保留已有数据原地 reset 即可。
        beginResetModel();
        mergeRoles(maps);
        m_items.append(maps);
        if (m_maxItems > 0 && m_items.size() > m_maxItems)
            m_items.remove(0, m_items.size() - m_maxItems);
        endResetModel();
        emit countChanged();
        return;
    }

    beginInsertRows(QModelIndex(), m_items.size(), m_items.size() + maps.size() - 1);
    m_items.append(maps);
    endInsertRows();

    // 无限滚动模型封顶：丢掉最旧的行，避免长时间使用内存单调增长
    if (m_maxItems > 0 && m_items.size() > m_maxItems) {
        const int removeCount = m_items.size() - m_maxItems;
        beginRemoveRows(QModelIndex(), 0, removeCount - 1);
        m_items.remove(0, removeCount);
        endRemoveRows();
    }
    emit countChanged();
}

void VariantListModel::appendItem(const QVariantMap &item)
{
    appendItems({item});
}

void VariantListModel::rebuildRoles(const QVector<QVariantMap> &items)
{
    m_roles.clear();
    m_roleIds.clear();
    m_nextRoleId = Qt::UserRole + 1;
    mergeRoles(items);
}

bool VariantListModel::mergeRoles(const QVector<QVariantMap> &items)
{
    bool changed = false;
    for (const QVariantMap &map : items) {
        for (auto it = map.constBegin(); it != map.constEnd(); ++it) {
            const QByteArray name = it.key().toUtf8();
            if (m_roleIds.contains(name))
                continue;
            m_roles.insert(m_nextRoleId, name);
            m_roleIds.insert(name, m_nextRoleId);
            ++m_nextRoleId;
            changed = true;
        }
    }
    return changed;
}
