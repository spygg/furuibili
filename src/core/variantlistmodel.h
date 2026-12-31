#pragma once

#include <QAbstractListModel>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

// 一个通用的 "地图列表" 模型：数据以 QVariantMap 存放，
// roleNames 由 items 的 key 推导，QML 里可直接写 model.title / model.cover。
class VariantListModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    explicit VariantListModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return m_items.size(); }

    // >0 时 appendItems 自动丢弃最旧的条目，防止无限滚动把内存吃满
    void setMaxItems(int maxItems) { m_maxItems = maxItems; }
    int maxItems() const { return m_maxItems; }

    Q_INVOKABLE QVariantMap get(int row) const;
    // 局部更新某一行（下载进度这类高频刷新用，避免整表 reset 导致滚动位置丢失）
    Q_INVOKABLE void updateItem(int row, const QVariantMap &patch);

public slots:
    void clear();
    void setItems(const QVariantList &items);
    void appendItems(const QVariantList &items);
    void appendItem(const QVariantMap &item);

signals:
    void countChanged();

private:
    void rebuildRoles(const QVector<QVariantMap> &items); // 清空并按所有行的 key 重建
    // 追加新出现的 key；返回 true 表示角色表有变化（调用方需要通知视图重新取值）
    bool mergeRoles(const QVector<QVariantMap> &items);

    QVector<QVariantMap> m_items;
    QHash<int, QByteArray> m_roles;
    QHash<QByteArray, int> m_roleIds;
    int m_nextRoleId = Qt::UserRole + 1;
    int m_maxItems = 0;
};
