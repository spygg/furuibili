#pragma once

#include <QAbstractListModel>
#include <QVariantList>
#include <QVariantMap>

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

    Q_INVOKABLE QVariantMap get(int row) const;

public slots:
    void clear();
    void setItems(const QVariantList &items);
    void appendItems(const QVariantList &items);
    void appendItem(const QVariantMap &item);

signals:
    void countChanged();

private:
    void rebuildRoles(const QVariantMap &sample);

    QVariantList m_items;
    QHash<int, QByteArray> m_roles;
    QHash<QByteArray, int> m_roleIds;
};
