/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "virtual_nitrokey.h"

#include <QtEndian>

#include <utility>

using namespace YubiKeyOath::Shared;

namespace {

constexpr quint16 WRONG_DATA = 0x6A80;
constexpr quint16 NOT_FOUND = 0x6A82;
constexpr quint16 NOT_TOUCHED = 0x6982;
constexpr quint16 NOT_POSSIBLE = 0x6985;
constexpr quint16 UNKNOWN_COMMAND = 0x6D00;

} // namespace

VirtualNitrokey::VirtualNitrokey(const QString &salt, const Version &application, quint32 serialNumber)
    : m_salt(QByteArray::fromHex(salt.toLatin1()))
    , m_application(application)
    , m_serialNumber(serialNumber)
{
}

void VirtualNitrokey::setPin()
{
    const QMutexLocker locker(&m_mutex);
    m_hasPin = true;
}

QByteArray VirtualNitrokey::execute(const Command &command)
{
    Locker locker(&m_mutex);
    if (command.instruction == 0xC0) {
        return m_unsent.isEmpty() ? statusWord(0x6F00) : sendPart(QByteArray(m_unsent), command.expected);
    }
    m_unsent.clear();
    const Answer answer = answerTo(command, locker);
    return answer ? sendPart(*answer, command.expected) : statusWord(answer.error());
}

VirtualNitrokey::Answer VirtualNitrokey::answerTo(const Command &command, Locker &locker)
{
    if (command.instruction == 0xA4 && command.p1 == 0x04) {
        // Whatever was selected before stays selected if there is no such application
        if (command.data != QByteArray::fromHex("a0000005272101")) {
            return std::unexpected(NOT_FOUND);
        }
        m_selected = true;
        return select();
    }
    if (!m_selected) {
        return std::unexpected(NOT_FOUND);
    }
    if (command.p1 != 0 || command.p2 != (command.instruction == 0xA2 ? 1 : 0)) {
        return std::unexpected(UNKNOWN_COMMAND);
    }
    switch (command.instruction) {
    case 0x01:
        return put(command.data, locker);
    case 0x02:
        return remove(command.data, locker);
    case 0xA1:
        return list(command.data);
    case 0xA2:
        return calculateOne(command.data, locker);
    case 0xA5:  // only for its own USB protocol
        return std::unexpected(NOT_POSSIBLE);
    default:
        return std::unexpected(UNKNOWN_COMMAND);
    }
}

VirtualNitrokey::Answer VirtualNitrokey::select()
{
    const QByteArray answer = versionField(m_application)
        + (m_hasPin ? field(0x82, QByteArray::fromHex("08")) : field(0x71, m_salt));
    ++m_salt.back();
    if (m_application < Version(4, 11, 0)) {
        return answer;
    }
    QByteArray serialNumber(4, Qt::Uninitialized);
    qToBigEndian(m_serialNumber, serialNumber.data());
    return answer + field(0x8F, serialNumber);
}

VirtualNitrokey::Answer VirtualNitrokey::put(const QByteArray &data, Locker &locker)
{
    const std::optional<VirtualAccount> account = readAccount(data);
    if (!account || account->algorithm < OathAlgorithm::SHA1 || account->algorithm > OathAlgorithm::SHA512) {
        return std::unexpected(WRONG_DATA);
    }
    if (account->touch && !isTouched(locker)) {
        return std::unexpected(NOT_TOUCHED);
    }
    VirtualAccount *existing = find(account->name);
    if (existing && m_application >= Version(4, 13, 0)) {
        return std::unexpected(0x6983);
    }
    if (existing) {
        *existing = *account;
    } else {
        m_accounts.append(*account);
    }
    return QByteArray();
}

VirtualNitrokey::Answer VirtualNitrokey::remove(const QByteArray &data, Locker &locker)
{
    Fields fields(data);
    const std::optional<QByteArray> name = fields.take(0x71);
    if (!name || !fields.atEnd()) {
        return std::unexpected(WRONG_DATA);
    }
    if (m_application >= Version(4, 12, 0) && !isTouched(locker)) {
        return std::unexpected(NOT_TOUCHED);
    }
    if (m_accounts.removeIf([&name](const VirtualAccount &account) { return account.name == *name; }) == 0) {
        return std::unexpected(NOT_FOUND);
    }
    return QByteArray();
}

VirtualNitrokey::Answer VirtualNitrokey::list(const QByteArray &data) const
{
    // Older versions ignore the data and never tell about the touch
    const bool withProperties = data == QByteArray(1, 0x01) && m_application >= Version(4, 11, 0);
    QByteArray answer;
    for (const VirtualAccount &account : m_accounts) {
        QByteArray entry = static_cast<char>(typeAndAlgorithm(account)) + account.name;
        if (withProperties) {
            entry += account.touch ? '\1' : '\0';
        }
        // The length is always a single byte in here, although commands need more than one from 128 on
        answer += QByteArray::fromHex("72") + static_cast<char>(entry.size()) + entry;
    }
    return answer;
}

VirtualNitrokey::Answer VirtualNitrokey::calculateOne(const QByteArray &data, Locker &locker)
{
    Fields fields(data);
    const std::optional<QByteArray> name = fields.take(0x71);
    const std::optional<QByteArray> challenge = fields.take(0x74);
    if (!name || !challenge || !fields.atEnd()) {
        return std::unexpected(WRONG_DATA);
    }
    const VirtualAccount *account = find(*name);
    if (!account) {
        return std::unexpected(NOT_FOUND);
    }
    if (account->touch && !isTouched(locker)) {
        return std::unexpected(NOT_TOUCHED);
    }
    VirtualAccount &touched = *find(*name);  // a test can add accounts during the wait
    if (touched.type != OathType::HOTP && touched.type != OathType::TOTP) {
        return std::unexpected(NOT_POSSIBLE);
    }
    if (touched.algorithm == OathAlgorithm::SHA512) {
        return std::unexpected(0x6A81);
    }
    return field(0x76, calculate(touched, *challenge));
}
