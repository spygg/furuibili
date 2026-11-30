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

void VariantListModel::updateItem(int row, const QVariantMap &patch)
{
    if (row < 0 || row >= m_items.size() || patch.isEmpty())
        return;

    QVariantMap map = m_items.at(row).toMap();
    bool changed = false;
    for (auto it = patch.constBegin(); it != patch.constEnd(); ++it) {
        if (map.value(it.key()) != it.value()) {
            map.insert(it.key(), it.value());
            changed = true;
        }
    }
    if (!changed)
        return;

    m_items[row] = map;
    // roles 传空 QVector 表示"所有 role 都可能变"，QML 会重新读取当前可见项
    emit dataChanged(index(row), index(row), {});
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
    beginResetModel();
    m_items = items;
    rebuildRoles(m_items);
    endResetModel();
    emit countChanged();
}

void VariantListModel::appendItems(const QVariantList &items)
{
    if (items.isEmpty())
        return;
    // 角色表变了（例如后面几行才带上 speed / eta 这类字段）必须让视图重新绑定：
    // QML 的委托在创建时就把 model.xxx 映射成固定的 role id，光加 roleNames
    // 不会让已经存在的委托看见新字段，表现为「新字段永远是 undefined」。
    // layoutChanged 是 Qt 认可的重取数据信号，代价比整表 reset 小得多。
    if (mergeRoles(items)) {
        emit layoutAboutToBeChanged();
        emit layoutChanged();
    }

    beginInsertRows(QModelIndex(), m_items.size(), m_items.size() + items.size() - 1);
    m_items.append(items);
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

void VariantListModel::rebuildRoles(const QVariantList &items)
{
    m_roles.clear();
    m_roleIds.clear();
    m_nextRoleId = Qt::UserRole + 1;
    mergeRoles(items);
}

bool VariantListModel::mergeRoles(const QVariantList &items)
{
    bool changed = false;
    for (const QVariant &value : items) {
        const QVariantMap map = value.toMap();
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
