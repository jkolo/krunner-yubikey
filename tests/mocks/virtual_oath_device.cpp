/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "virtual_oath_device.h"

#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <utility>

using namespace YubiKeyOath::Shared;

namespace {

quint8 byteAt(const QByteArray &data, qsizetype index)
{
    return static_cast<quint8>(data.at(index));
}

QCryptographicHash::Algorithm hashFunction(OathAlgorithm algorithm)
{
    switch (algorithm) {
    case OathAlgorithm::SHA256:
        return QCryptographicHash::Sha256;
    case OathAlgorithm::SHA512:
        return QCryptographicHash::Sha512;
    case OathAlgorithm::SHA1:
        break;
    }
    return QCryptographicHash::Sha1;
}

} // namespace

QByteArray VirtualOathDevice::processApdu(const QByteArray &apdu)
{
    const QMutexLocker oneAtATime(&m_executing);
    {
        const QMutexLocker locker(&m_mutex);
        m_commands.append(apdu);
    }

    // CLA INS P1 P2 [length data] [length of the longest answer], where 0 stands for 256 bytes
    if (apdu.size() < 4) {
        return statusWord(0x6700);
    }
    if (byteAt(apdu, 0) != 0x00) {
        return statusWord(0x6E00);
    }
    Command command{.instruction = byteAt(apdu, 1), .p1 = byteAt(apdu, 2), .p2 = byteAt(apdu, 3)};
    qsizetype end = 4;
    if (apdu.size() > 5) {
        const qsizetype length = byteAt(apdu, 4);
        end += 1 + length;
        if (length == 0 || apdu.size() < end) {
            return statusWord(0x6700);
        }
        command.data = apdu.mid(5, length);
    }
    if (apdu.size() > end + 1) {
        return statusWord(0x6700);
    }
    if (apdu.size() == end + 1) {
        command.expected = apdu.back() == 0 ? 256 : byteAt(apdu, end);
    }
    return execute(command);
}

void VirtualOathDevice::reset()
{
    const QMutexLocker locker(&m_mutex);
    m_selected = false;
    m_unlocked = false;
    m_unsent.clear();
}

void VirtualOathDevice::addAccount(const VirtualAccount &account)
{
    const QMutexLocker locker(&m_mutex);
    if (VirtualAccount *existing = find(account.name)) {
        *existing = account;
    } else {
        m_accounts.append(account);
    }
}

std::optional<VirtualAccount> VirtualOathDevice::account(const QByteArray &name) const
{
    const QMutexLocker locker(&m_mutex);
    const auto it = std::ranges::find(m_accounts, name, &VirtualAccount::name);
    return it == m_accounts.end() ? std::nullopt : std::optional(*it);
}

QList<QByteArray> VirtualOathDevice::commands(quint8 instruction) const
{
    const QMutexLocker locker(&m_mutex);
    QList<QByteArray> found = m_commands;
    found.removeIf([instruction](const QByteArray &apdu) {
        return apdu.size() < 2 || byteAt(apdu, 1) != instruction;
    });
    return found;
}

void VirtualOathDevice::setTouch(std::function<bool()> waitForTouch)
{
    const QMutexLocker locker(&m_mutex);
    m_waitForTouch = std::move(waitForTouch);
}

std::optional<QByteArray> VirtualOathDevice::Fields::take(quint8 tag)
{
    if (m_rest.size() < 2 || byteAt(m_rest, 0) != tag) {
        return std::nullopt;
    }
    // From 128 on, the first byte says how many bytes of the length follow
    qsizetype start = 2;
    qsizetype length = byteAt(m_rest, 1);
    if (length == 0x81 && m_rest.size() >= 3) {
        start = 3;
        length = byteAt(m_rest, 2);
    } else if (length == 0x82 && m_rest.size() >= 4) {
        start = 4;
        length = byteAt(m_rest, 2) << 8 | byteAt(m_rest, 3);
    } else if (length >= 0x80) {
        return std::nullopt;
    }
    if (m_rest.size() < start + length) {
        return std::nullopt;
    }
    const QByteArray value = m_rest.mid(start, length);
    m_rest = m_rest.mid(start + length);
    return value;
}

std::optional<quint8> VirtualOathDevice::Fields::takeByte(quint8 tag)
{
    if (m_rest.size() < 2 || byteAt(m_rest, 0) != tag) {
        return std::nullopt;
    }
    const quint8 value = byteAt(m_rest, 1);
    m_rest = m_rest.mid(2);
    return value;
}

QByteArray VirtualOathDevice::field(quint8 tag, const QByteArray &value)
{
    Q_ASSERT(value.size() < 0x80);
    return static_cast<char>(tag) + QByteArray(1, static_cast<char>(value.size())) + value;
}

QByteArray VirtualOathDevice::versionField(const Version &version)
{
    const std::array numbers{static_cast<char>(version.major()), static_cast<char>(version.minor()),
                             static_cast<char>(version.patch())};
    return field(0x79, QByteArray(numbers.data(), numbers.size()));
}

QByteArray VirtualOathDevice::statusWord(quint16 value)
{
    QByteArray bytes(2, Qt::Uninitialized);
    qToBigEndian(value, bytes.data());
    return bytes;
}

quint8 VirtualOathDevice::typeAndAlgorithm(const VirtualAccount &account)
{
    return static_cast<quint8>(static_cast<int>(account.type) << 4 | static_cast<int>(account.algorithm));
}

std::optional<VirtualAccount> VirtualOathDevice::readAccount(const QByteArray &data)
{
    Fields fields(data);
    const std::optional<QByteArray> name = fields.take(0x71);
    const std::optional<QByteArray> key = fields.take(0x73);
    const quint8 properties = fields.takeByte(0x78).value_or(0);
    const std::optional<QByteArray> counter = fields.take(0x7A);
    if (!name || !key || key->size() < 3 || (counter && counter->size() != 4) || !fields.atEnd()) {
        return std::nullopt;
    }
    return VirtualAccount{
        .name = *name,
        .secret = key->mid(2),
        .type = static_cast<OathType>(byteAt(*key, 0) >> 4),
        .algorithm = static_cast<OathAlgorithm>(byteAt(*key, 0) & 0x0F),
        .digits = byteAt(*key, 1),
        .touch = (properties & 0x02) != 0,
        .counter = counter ? qFromBigEndian<quint32>(counter->constData()) : 0,
    };
}

QByteArray VirtualOathDevice::calculate(VirtualAccount &account, const QByteArray &challenge)
{
    QByteArray message = challenge;
    if (account.type == OathType::HOTP) {
        message.resize(8);
        qToBigEndian<quint64>(account.counter++, message.data());
    }
    const QByteArray mac = QMessageAuthenticationCode::hash(message, account.secret, hashFunction(account.algorithm));
    QByteArray bytes = mac.mid(mac.back() & 0x0F, 4);
    bytes[0] = static_cast<char>(bytes.at(0) & 0x7F);
    return static_cast<char>(account.digits) + bytes;
}

VirtualAccount *VirtualOathDevice::find(const QByteArray &name)
{
    const auto it = std::ranges::find(m_accounts, name, &VirtualAccount::name);
    return it == m_accounts.end() ? nullptr : &*it;
}

bool VirtualOathDevice::isTouched(Locker &locker)
{
    const std::function<bool()> waitForTouch = m_waitForTouch;
    if (!waitForTouch) {
        return true;
    }
    locker.unlock();
    const bool touched = waitForTouch();
    locker.relock();
    return touched;
}

QByteArray VirtualOathDevice::sendPart(const QByteArray &data, qsizetype limit)
{
    m_unsent = data.mid(limit);
    if (m_unsent.isEmpty()) {
        return data + statusWord(0x9000);
    }
    const qsizetype left = m_unsent.size() > 0xFF ? 0 : m_unsent.size();
    return data.left(limit) + statusWord(static_cast<quint16>(0x6100 + left));
}
