/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QObject>
#include <QPointer>
#include <QString>

#include <map>
#include <stop_token>
#include <tuple>

#include "actions/code_request.h"
#include "types/oath_credential_data.h"
#include "types/yubikey_value_types.h"

class QDialog;

namespace YubiKeyOath {
namespace Daemon {

class AddCredentialDialog;
class PasswordDialog;
class PasswordService;

/**
 * @brief The windows in which the user says something about a key
 *
 * They do themselves what the user wants then. There is only one window for each question: who asks it again brings that
 * one to the front.
 *
 * An activation token comes from the program that the user is working with. With it, a window may take the focus.
 */
class KeyDialogs : public QObject
{
    Q_OBJECT

public:
    /// @param tools and @p passwords have to outlive this object, but their workers must not
    KeyDialogs(const ActionTools &tools, PasswordService &passwords);
    ~KeyDialogs() override;
    Q_DISABLE_COPY_MOVE(KeyDialogs)

    /// @param account What is known already
    void addAccount(const QString &keyId, const Shared::OathCredentialData &account, const QString &activationToken);
    void askForPassword(const QString &keyId, const QString &activationToken);
    void askToDelete(const QString &keyId, const QString &accountName, const QString &activationToken);

private:
    enum class Kind : quint8 { Adding, Password, Deletion };
    using Question = std::tuple<Kind, QString, QString>;  ///< With the ID of the key and the name of the account

    /// @return Whether the window of this question is open already. Then it is in front now.
    bool raise(const Question &question, const QString &activationToken);
    void open(const Question &question, QDialog *dialog, const QString &activationToken);

    /// Waits for the key if it is not there
    void save(const QPointer<AddCredentialDialog> &dialog, const Shared::OathCredentialData &account, const QString &keyId,
              const std::stop_token &closed);
    void tryPassword(const QPointer<PasswordDialog> &dialog, const QString &keyId, const QString &password);

    /// @return The name of the key, and what it is
    [[nodiscard]] Shared::DeviceInfo describe(const QString &keyId) const;

    const ActionTools m_tools;
    PasswordService &m_passwords;
    std::map<Question, QDialog *> m_dialogs;  ///< They delete themselves when they are closed
};

} // namespace Daemon
} // namespace YubiKeyOath
