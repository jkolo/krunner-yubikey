/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <QLoggingCategory>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QStringList>

/**
 * @brief Collects what the program logs while this object exists, also what is usually switched off
 */
class LogCapture
{
public:
    LogCapture()
        : m_previousHandler(qInstallMessageHandler(&LogCapture::collect))
    {
        QLoggingCategory::setFilterRules(QStringLiteral("pl.jkolo.*=true"));
    }

    ~LogCapture()
    {
        QLoggingCategory::setFilterRules(QString());
        qInstallMessageHandler(m_previousHandler);
        const QMutexLocker locker(&s_mutex);
        s_messages.clear();
    }
    Q_DISABLE_COPY_MOVE(LogCapture)

    [[nodiscard]] static QStringList messages()
    {
        const QMutexLocker locker(&s_mutex);
        return s_messages;
    }

    [[nodiscard]] static QStringList messagesWith(const QString &text) { return messages().filter(text); }
    [[nodiscard]] static QStringList messagesWith(const QRegularExpression &pattern) { return messages().filter(pattern); }

private:
    static void collect(QtMsgType, const QMessageLogContext &, const QString &message)
    {
        const QMutexLocker locker(&s_mutex);
        s_messages.append(message);
    }

    static inline QMutex s_mutex;
    static inline QStringList s_messages;
    const QtMessageHandler m_previousHandler;
};
