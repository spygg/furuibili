#include "theme.h"

#include <QtMath>

namespace {
qreal g_initialScale = 1.0;
}

Theme::Theme(QObject *parent)
    : QObject(parent)
    , m_scale(g_initialScale)
{
}

void Theme::setInitialScale(qreal scale)
{
    g_initialScale = scale;
}

void Theme::setUiScale(qreal scale)
{
    if (qFuzzyCompare(m_scale, scale))
        return;
    m_scale = scale;
    emit uiScaleChanged();
}

int Theme::px(int value) const
{
    return qRound(value * m_scale);
}
