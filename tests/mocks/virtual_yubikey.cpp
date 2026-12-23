/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "virtual_yubikey.h"

#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QtEndian>

#include <algorithm>
#include <utility>

using namespace YubiKeyOath::Shared;

namespace {

constexpr quint16 WRONG_DATA = 0x6A80;
constexpr quint16 NO_SUCH_OBJECT = 0x6984;
constexpr quint16 NO_SUCH_APPLICATION = 0x6A82;
constexpr quint16 LOCKED = 0x6982;
constexpr quint16 NOT_TOUCHED = 0x6982;  // what ykman expects then; the specification does not mention it
constexpr quint16 WRONG_PARAMETERS = 0x6A86;
constexpr quint16 UNKNOWN_COMMAND = 0x6D00;

QByteArray hmacSha1(const QByteArray &key, const QByteArray &message)
{
    return QMessageAuthenticationCode::hash(message, key, QCryptographicHash::Sha1);
}

} // namespace

VirtualYubiKey::VirtualYubiKey(const QString &id, const Version &firmware)
    : m_id(QByteArray::fromHex(id.toLatin1()))
    , m_firmware(firmware)
{
}

void VirtualYubiKey::setPassword(const QString &password)
{
    const QMutexLocker locker(&m_mutex);
    m_passwordKey = passwordKey(password);
    m_unlocked = false;
}

bool VirtualYubiKey::hasPassword(const QString &password) const
{
    const QMutexLocker locker(&m_mutex);
    return m_passwordKey == passwordKey(password);
}

void VirtualYubiKey::resetOath(const QString &newId)
{
    const QMutexLocker locker(&m_mutex);
    m_id = QByteArray::fromHex(newId.toLatin1());
    m_accounts.clear();
    m_passwordKey.clear();
    m_selected = false;
}

void VirtualYubiKey::setManagementPages(const QList<QByteArray> &pages)
{
    const QMutexLocker locker(&m_mutex);
    m_managementPages = pages;
}

void VirtualYubiKey::setOtp(const Version &version, quint32 serialNumber)
{
    const QMutexLocker locker(&m_mutex);
    m_otpVersion = version;
    m_serialNumber = serialNumber;
}

QByteArray VirtualYubiKey::execute(const Command &command)
{
    Locker locker(&m_mutex);
    if (command.instruction == 0xA5) {
        return sendPart(QByteArray(m_unsent), 256);
    }
    m_unsent.clear();
    const Answer answer = answerTo(command, locker);
    return answer ? sendPart(*answer, 256) : statusWord(answer.error());
}

VirtualYubiKey::Answer VirtualYubiKey::answerTo(const Command &command, Locker &locker)
{
    const bool isSelect = command.instruction == 0xA4 && command.p1 == 0x04;
    if (isSelect) {
        return select(command.data);
    }
    if (!m_selected) {  // also after a reset
        return m_application == Application::Management ? answerOfManagement(command) : answerOfOtp(command);
    }
    if (command.instruction == 0xA3) {
        return validate(command.data);
    }
    if (!m_unlocked) {
        return std::unexpected(LOCKED);
    }
    // P2 can also be 0 for both, which then give the whole HMAC, but the daemon never asks for it
    const bool calculates = command.instruction == 0xA2 || command.instruction == 0xA4;
    if (command.p1 != 0 || command.p2 != (calculates ? 1 : 0)) {
        return std::unexpected(WRONG_PARAMETERS);
    }
    switch (command.instruction) {
    case 0x01:
        return put(command.data);
    case 0x02:
        return remove(command.data);
    case 0x03:
        return setCode(command.data);
    case 0xA1:
        return list();
    case 0xA2:
        return calculateOne(command.data, locker);
    case 0xA4:
        return calculateAll(command.data);
    default:
        return std::unexpected(UNKNOWN_COMMAND);
    }
}

VirtualYubiKey::Answer VirtualYubiKey::answerOfManagement(const Command &command) const
{
    if (command.instruction != 0x1D) {
        return std::unexpected(UNKNOWN_COMMAND);
    }
    if (command.p1 >= m_managementPages.size() || command.p2 != 0) {
        return std::unexpected(WRONG_PARAMETERS);
    }
    const QByteArray page = m_managementPages.at(command.p1);
    return QByteArray(1, static_cast<char>(page.size())) + page;
}

VirtualYubiKey::Answer VirtualYubiKey::answerOfOtp(const Command &command) const
{
    if (m_application != Application::Otp || command.instruction != 0x01 || command.p1 != 0x10) {
        return std::unexpected(UNKNOWN_COMMAND);
    }
    if (m_serialNumber == 0) {
        return std::unexpected(WRONG_DATA);
    }
    QByteArray bytes(4, Qt::Uninitialized);
    qToBigEndian(m_serialNumber, bytes.data());
    return bytes;
}

VirtualYubiKey::Answer VirtualYubiKey::select(const QByteArray &application)
{
    m_application = Application::None;
    m_selected = false;
    m_unlocked = false;
    if (application == QByteArray::fromHex("a000000527471117") && !m_managementPages.isEmpty()) {
        m_application = Application::Management;
        return "Virtual mgr - FW version " + m_firmware.toString().toLatin1();
    }
    if (application.startsWith(QByteArray::fromHex("a0000005272001")) && m_otpVersion) {  // the whole identifier is longer
        m_application = Application::Otp;
        // Version, how often it was configured, and which of its slots are in use
        return versionField(*m_otpVersion).sliced(2) + QByteArray::fromHex("010500");
    }
    if (application != QByteArray::fromHex("a0000005272101")) {
        return std::unexpected(NO_SUCH_APPLICATION);
    }
    m_application = Application::Oath;
    m_selected = true;
    m_unlocked = m_passwordKey.isEmpty();
    const QByteArray answer = versionField(m_firmware) + field(0x71, m_id);
    if (m_unlocked) {
        return answer;
    }
    const quint64 random = QRandomGenerator::global()->generate64();
    m_challenge = QByteArray(reinterpret_cast<const char *>(&random), sizeof(random));
    return answer + field(0x74, m_challenge) + field(0x7B, QByteArray(1, 0x01));
}

VirtualYubiKey::Answer VirtualYubiKey::validate(const QByteArray &data)
{
    if (m_passwordKey.isEmpty()) {
        return std::unexpected(NO_SUCH_OBJECT);
    }
    Fields fields(data);
    const std::optional<QByteArray> response = fields.take(0x75);
    const std::optional<QByteArray> challenge = fields.take(0x74);
    if (!response || !challenge || !fields.atEnd() || *response != hmacSha1(m_passwordKey, m_challenge)) {
        return std::unexpected(WRONG_DATA);
    }
    m_unlocked = true;
    return field(0x75, hmacSha1(m_passwordKey, *challenge));
}

VirtualYubiKey::Answer VirtualYubiKey::setCode(const QByteArray &data)
{
    Fields fields(data);
    const std::optional<QByteArray> key = fields.take(0x73);
    if (key && key->isEmpty() && fields.atEnd()) {
        m_passwordKey.clear();
        return QByteArray();
    }
    const std::optional<QByteArray> challenge = fields.take(0x74);
    const std::optional<QByteArray> response = fields.take(0x75);
    if (!key || key->size() != 17 || !challenge || !response || !fields.atEnd()) {
        return std::unexpected(WRONG_DATA);
    }
    const QByteArray newKey = key->mid(1);  // after the algorithm
    if (*response != hmacSha1(newKey, *challenge)) {
        return std::unexpected(NO_SUCH_OBJECT);
    }
    m_passwordKey = newKey;
    return QByteArray();
}

VirtualYubiKey::Answer VirtualYubiKey::put(const QByteArray &data)
{
    const std::optional<VirtualAccount> account = readAccount(data);
    const qsizetype blockSize = account && account->algorithm == OathAlgorithm::SHA512 ? 128 : 64;
    if (!account || account->name.isEmpty() || account->name.size() > 64
        || (account->type != OathType::HOTP && account->type != OathType::TOTP)
        || account->algorithm < OathAlgorithm::SHA1 || account->algorithm > OathAlgorithm::SHA512
        || account->digits < 6 || account->digits > 8
        || account->secret.size() < 14 || account->secret.size() > blockSize) {
        return std::unexpected(WRONG_DATA);
    }
    // A YubiKey does not ask before it overwrites an account. With firmware 4.0.1 to 4.3.4, the new name can also be
    // just the beginning of the old one. This is what ykman takes care of; nobody has tried it with a real key.
    const bool comparesBeginning = m_firmware > Version(4, 0, 0) && m_firmware < Version(4, 3, 5);
    const auto existing = std::ranges::find_if(m_accounts, [&account, comparesBeginning](const VirtualAccount &other) {
        return comparesBeginning ? other.name.startsWith(account->name) : other.name == account->name;
    });
    if (existing != m_accounts.end()) {
        *existing = *account;
    } else {
        m_accounts.append(*account);
    }
    return QByteArray();
}

VirtualYubiKey::Answer VirtualYubiKey::remove(const QByteArray &data)
{
    Fields fields(data);
    const std::optional<QByteArray> name = fields.take(0x71);
    if (!name || !fields.atEnd()) {
        return std::unexpected(WRONG_DATA);
    }
    if (m_accounts.removeIf([&name](const VirtualAccount &account) { return account.name == *name; }) == 0) {
        return std::unexpected(NO_SUCH_OBJECT);
    }
    return QByteArray();
}

VirtualYubiKey::Answer VirtualYubiKey::list() const
{
    QByteArray answer;
    for (const VirtualAccount &account : m_accounts) {
        answer += field(0x72, static_cast<char>(typeAndAlgorithm(account)) + account.name);
    }
    return answer;
}

VirtualYubiKey::Answer VirtualYubiKey::calculateOne(const QByteArray &data, Locker &locker)
{
    Fields fields(data);
    const std::optional<QByteArray> name = fields.take(0x71);
    const std::optional<QByteArray> challenge = fields.take(0x74);
    if (!name || !challenge || !fields.atEnd()) {
        return std::unexpected(WRONG_DATA);
    }
    const VirtualAccount *account = find(*name);
    if (!account) {
        return std::unexpected(NO_SUCH_OBJECT);
    }
    if (account->touch && !isTouched(locker)) {
        return std::unexpected(NOT_TOUCHED);
    }
    return field(0x76, calculate(*find(*name), *challenge));  // a test can add accounts during the wait
}

VirtualYubiKey::Answer VirtualYubiKey::calculateAll(const QByteArray &data)
{
    Fields fields(data);
    const std::optional<QByteArray> challenge = fields.take(0x74);
    if (!challenge || !fields.atEnd()) {
        return std::unexpected(WRONG_DATA);
    }
    QByteArray answer;
    for (VirtualAccount &account : m_accounts) {
        const QByteArray digits(1, static_cast<char>(account.digits));
        answer += field(0x71, account.name);
        if (account.type == OathType::HOTP) {
            answer += field(0x77, digits);
        } else if (account.touch) {
            answer += field(0x7C, digits);
        } else {
            answer += field(0x76, calculate(account, *challenge));
        }
    }
    return answer;
}

QByteArray VirtualYubiKey::passwordKey(const QString &password) const
{
    if (password.isEmpty()) {
        return {};
    }
    // PBKDF2 with 1000 rounds, of which only the first block is needed
    const QByteArray secret = password.toUtf8();
    QByteArray round = hmacSha1(secret, m_id + QByteArray::fromHex("00000001"));
    QByteArray key = round;
    for (int i = 1; i < 1000; ++i) {
        round = hmacSha1(secret, round);
        for (qsizetype j = 0; j < key.size(); ++j) {
            key[j] = static_cast<char>(key.at(j) ^ round.at(j));
        }
    }
    return key.left(16);
}
