/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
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
        s_warnings.clear();
    }
    Q_DISABLE_COPY_MOVE(LogCapture)

    [[nodiscard]] static QStringList messages()
    {
        const QMutexLocker locker(&s_mutex);
        return s_messages;
    }

    /// @return The messages that ask for attention
    [[nodiscard]] static QStringList warnings()
    {
        const QMutexLocker locker(&s_mutex);
        return s_warnings;
    }

    [[nodiscard]] static QStringList messagesWith(const QString &text) { return messages().filter(text); }
    [[nodiscard]] static QStringList messagesWith(const QRegularExpression &pattern) { return messages().filter(pattern); }

private:
    static void collect(QtMsgType type, const QMessageLogContext &, const QString &message)
    {
        const QMutexLocker locker(&s_mutex);
        s_messages.append(message);
        if (type != QtDebugMsg && type != QtInfoMsg) {
            s_warnings.append(message);
        }
    }

    static inline QMutex s_mutex;
    static inline QStringList s_messages;
    static inline QStringList s_warnings;
    const QtMessageHandler m_previousHandler;
};
