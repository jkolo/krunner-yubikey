/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "processing_overlay.h"

#include <QLabel>
#include <QPalette>
#include <QVBoxLayout>

#include <chrono>

namespace YubiKeyOath {
namespace Daemon {
using namespace std::chrono_literals;

ProcessingOverlay::ProcessingOverlay(QWidget *parent)
    : QWidget(parent)
    , m_status(new QLabel(this))
    , m_dots(new QLabel(this))
{
    hide();

    QPalette colors = palette();
    QColor background = colors.color(QPalette::Window);
    background.setAlphaF(0.8F);
    colors.setColor(QPalette::Window, background);
    setPalette(colors);
    setAutoFillBackground(true);

    QFont large = font();
    large.setPointSizeF(large.pointSizeF() * 1.5);
    large.setBold(true);
    setFont(large);

    m_status->setAlignment(Qt::AlignCenter);
    m_status->setWordWrap(true);
    m_dots->setFixedWidth(fontMetrics().horizontalAdvance(QStringLiteral("...")));  // so that they do not move

    auto *const layout = new QVBoxLayout(this);
    layout->addStretch();
    layout->addWidget(m_status);
    layout->addWidget(m_dots, 0, Qt::AlignHCenter);
    layout->addStretch();

    m_animation.setInterval(500ms);
    connect(&m_animation, &QTimer::timeout, this, [this] {
        m_dots->setText(QString((m_dots->text().size() + 1) % 4, QLatin1Char('.')));
    });
}

void ProcessingOverlay::show(const QString &message)
{
    resize(parentWidget()->size());
    m_status->setText(message);
    m_dots->clear();
    m_animation.start();
    QWidget::show();
    raise();
}

void ProcessingOverlay::updateStatus(const QString &message)
{
    m_status->setText(message);
}

void ProcessingOverlay::finish()
{
    m_animation.stop();
    hide();
}

} // namespace Daemon
} // namespace YubiKeyOath
