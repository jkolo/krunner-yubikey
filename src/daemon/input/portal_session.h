/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <chrono>
#include <functional>

#include "portal_keyboard.h"

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief One question to the portal, whose answer comes later with a signal
 *
 * https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.Request.html
 */
class PortalRequest : public QObject
{
    Q_OBJECT

public:
    explicit PortalRequest(QObject *parent);

    [[nodiscard]] const QString &token() const { return m_token; }

Q_SIGNALS:
    void answered(uint response, const QVariantMap &results);

private:
    QString m_token;
};

/// One session with the portal. It can be used neither before opened() nor after ended().
class PortalSession : public QObject
{
    Q_OBJECT

public:
    PortalSession();
    ~PortalSession() override;
    Q_DISABLE_COPY_MOVE(PortalSession)

    /// @param restoreToken From an earlier session. With it, the portal does not ask the user again.
    void open(const QString &restoreToken);

    /// @param isWanted Asked before every character. If it is not wanted any more, the rest of the text is left out.
    void type(const QString &text, const std::function<bool()> &isWanted);

    /// Whether at least one key of the last text has been accepted
    [[nodiscard]] bool isAnythingTyped() const { return m_isAnythingTyped; }

Q_SIGNALS:
    void opened(const QString &restoreToken);
    void typed();
    void ended(PortalKeyboard::Problem problem);

private Q_SLOTS:
    void onClosed();

private:
    struct Key {
        int keysym = 0;
        uint state = 0;
    };

    void selectKeyboard(const QString &restoreToken);
    /// Calls a method of the portal and goes on with the answer, unless the user refuses it or it fails
    void ask(const QString &method, QVariantList arguments, QVariantMap options, const std::function<void(const QVariantMap &)> &next);
    void sendNextKey();
    void call(const QString &method, const QVariantList &arguments, const std::function<void()> &next);

    QString m_path;       ///< of the object that the portal has made for this session
    QList<Key> m_keys;    ///< still to be sent
    std::function<bool()> m_isWanted;
    bool m_isAnythingTyped = false;
};

} // namespace Daemon
} // namespace YubiKeyOath
