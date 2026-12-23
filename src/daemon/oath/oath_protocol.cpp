/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "oath_protocol.h"
#include "tlv.h"
#include "../logging_categories.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QRegularExpression>
#include <QtEndian>

#include <utility>

namespace YubiKeyOath {
namespace Daemon {
namespace OathProtocol {

namespace {

constexpr quint8 INS_PUT = 0x01;
constexpr quint8 INS_DELETE = 0x02;
constexpr quint8 INS_SET_CODE = 0x03;
constexpr quint8 INS_LIST = 0xA1;
constexpr quint8 INS_CALCULATE = 0xA2;
constexpr quint8 INS_VALIDATE = 0xA3;
constexpr quint8 INS_CALCULATE_ALL = 0xA4;

constexpr quint8 TAG_NAME = 0x71;  // the salt in the answer to SELECT
constexpr quint8 TAG_LIST_ENTRY = 0x72;
constexpr quint8 TAG_KEY = 0x73;
constexpr quint8 TAG_CHALLENGE = 0x74;
constexpr quint8 TAG_RESPONSE = 0x75;
constexpr quint8 TAG_TRUNCATED_RESPONSE = 0x76;
constexpr quint8 TAG_HOTP = 0x77;
constexpr quint8 TAG_PROPERTY = 0x78;
constexpr quint8 TAG_VERSION = 0x79;
constexpr quint8 TAG_COUNTER = 0x7A;
constexpr quint8 TAG_TOUCH = 0x7C;
constexpr quint8 TAG_SERIAL_NUMBER = 0x8F;

constexpr char PROPERTY_TOUCH = 0x02;
constexpr quint8 LISTED_PROPERTY_TOUCH = 0x01;

constexpr qsizetype MAX_NAME_SIZE = 64;
constexpr qsizetype MIN_SECRET_SIZE = 14;

/// The upper four bits are the type, the lower four bits the algorithm
char typeAndAlgorithm(OathType type, OathAlgorithm algorithm)
{
    return static_cast<char>(static_cast<int>(type) << 4 | static_cast<int>(algorithm));
}

QCryptographicHash::Algorithm hashAlgorithm(OathAlgorithm algorithm)
{
    switch (algorithm) {
    case OathAlgorithm::SHA1:
        return QCryptographicHash::Sha1;
    case OathAlgorithm::SHA256:
        return QCryptographicHash::Sha256;
    case OathAlgorithm::SHA512:
        return QCryptographicHash::Sha512;
    }
    Q_UNREACHABLE_RETURN(QCryptographicHash::Sha1);
}

/// Makes a secret as long as a key wants it. The codes stay the same, because HMAC does this, too (RFC 2104).
QByteArray fitSecret(const QByteArray &secret, OathAlgorithm algorithm)
{
    const qsizetype blockSize = algorithm == OathAlgorithm::SHA512 ? 128 : 64;
    return secret.size() > blockSize ? QCryptographicHash::hash(secret, hashAlgorithm(algorithm))
                                     : secret.leftJustified(MIN_SECRET_SIZE, '\0');
}

/// Takes a name apart as yubikit does: "[issuer:]account", and for TOTP also "period/" in front of it
OathCredential toCredential(const QByteArray &name, OathType type)
{
    OathCredential credential;
    credential.originalName = QString::fromUtf8(name);
    credential.type = type;
    credential.isTotp = type == OathType::TOTP;
    credential.period = credential.isTotp ? DEFAULT_PERIOD : 0;
    credential.account = credential.originalName;

    static const QRegularExpression periodPrefix(QStringLiteral("^(\\d+)/(?=.)"));
    if (const QRegularExpressionMatch match = periodPrefix.match(credential.account); credential.isTotp && match.hasMatch()) {
        if (const int period = match.capturedView(1).toInt(); period > 0) {
            credential.period = period;
        }
        credential.account.remove(0, match.capturedLength());
    }
    const qsizetype colon = credential.account.indexOf(QLatin1Char(':'));
    if (colon > 0 && colon < credential.account.size() - 1) {
        credential.issuer = credential.account.first(colon);
        credential.account.remove(0, colon + 1);
    }
    return credential;
}

/// @return The entries, each of which starts with a byte for type and algorithm
std::optional<QList<QByteArray>> parseList(const QByteArray &data)
{
    const std::optional<QList<Tlv>> fields = parseTlvs(data);
    if (!fields) {
        return std::nullopt;
    }
    QList<QByteArray> entries;
    for (const Tlv &field : *fields) {
        if (field.tag != TAG_LIST_ENTRY || field.value.isEmpty()) {
            return std::nullopt;
        }
        entries.append(field.value);
    }
    return entries;
}

} // namespace

TimeStep currentTimeStep(int period)
{
    const qint64 step = QDateTime::currentSecsSinceEpoch() / period;
    QByteArray challenge(sizeof(step), Qt::Uninitialized);
    qToBigEndian(step, challenge.data());
    return {.challenge = challenge, .validUntil = (step + 1) * period};
}

QByteArray storedName(const QString &name)
{
    QByteArray bytes = name.toUtf8();
    if (bytes.size() > MAX_NAME_SIZE) {
        // All bytes of a letter but the first one start with the bits 10
        qsizetype size = MAX_NAME_SIZE;
        while (size > 0 && (static_cast<quint8>(bytes.at(size)) & 0xC0) == 0x80) {
            --size;
        }
        bytes.truncate(size);
    }
    return bytes;
}

QByteArray decodeBase32(const QString &base32)
{
    static constexpr QLatin1StringView alphabet("ABCDEFGHIJKLMNOPQRSTUVWXYZ234567");
    QByteArray bytes;
    quint32 buffer = 0;
    int bits = 0;
    for (const QChar character : base32.toUpper().remove(QLatin1Char('='))) {
        const qsizetype value = alphabet.indexOf(character);
        if (value < 0) {
            return {};  // Not to be logged: it is a part of the secret
        }
        buffer = buffer << 5 | static_cast<quint32>(value);
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            bytes += static_cast<char>(buffer >> bits & 0xFF);
        }
    }
    return bytes;
}

// Commands

CommandApdu createSelectCommand()
{
    CommandApdu command = CommandApdu::select(QByteArray::fromHex("a0000005272101"));
    command.expectsData = true;  // otherwise a Nitrokey only tells how much there is to fetch
    return command;
}

CommandApdu createListCommand(bool withProperties)
{
    return {.instruction = INS_LIST, .data = withProperties ? QByteArray(1, 0x01) : QByteArray(), .expectsData = true};
}

CommandApdu createCalculateCommand(const QString &name, const QByteArray &challenge)
{
    CommandApdu command{.instruction = INS_CALCULATE, .p2 = 0x01};  // only the bytes that the code is made from
    appendTlv(command.data, TAG_NAME, name.toUtf8());
    appendTlv(command.data, TAG_CHALLENGE, challenge);
    return command;
}

CommandApdu createCalculateAllCommand(const QByteArray &challenge)
{
    CommandApdu command{.instruction = INS_CALCULATE_ALL, .p2 = 0x01};
    appendTlv(command.data, TAG_CHALLENGE, challenge);
    return command;
}

CommandApdu createValidateCommand(const QByteArray &response, const QByteArray &challenge)
{
    CommandApdu command{.instruction = INS_VALIDATE};
    appendTlv(command.data, TAG_RESPONSE, response);
    appendTlv(command.data, TAG_CHALLENGE, challenge);
    return command;
}

std::optional<CommandApdu> createPutCommand(const OathCredentialData &data)
{
    const QByteArray secret = decodeBase32(data.secret);
    if (secret.isEmpty()) {
        return std::nullopt;
    }
    QByteArray key(1, typeAndAlgorithm(data.type, data.algorithm));
    key += static_cast<char>(data.digits);
    key += fitSecret(secret, data.algorithm);

    CommandApdu command{.instruction = INS_PUT};
    appendTlv(command.data, TAG_NAME, storedName(data.name));
    appendTlv(command.data, TAG_KEY, key);
    if (data.requireTouch) {
        command.data += static_cast<char>(TAG_PROPERTY);  // the only field without a length
        command.data += PROPERTY_TOUCH;
    }
    if (data.type == OathType::HOTP) {
        QByteArray counter(sizeof(data.counter), Qt::Uninitialized);
        qToBigEndian(data.counter, counter.data());
        appendTlv(command.data, TAG_COUNTER, counter);
    }
    return command;
}

CommandApdu createDeleteCommand(const QString &name)
{
    CommandApdu command{.instruction = INS_DELETE};
    appendTlv(command.data, TAG_NAME, name.toUtf8());
    return command;
}

CommandApdu createSetCodeCommand(const QByteArray &key, const QByteArray &challenge, const QByteArray &response)
{
    QByteArray typedKey(1, typeAndAlgorithm(OathType::TOTP, OathAlgorithm::SHA1));
    typedKey += key;

    CommandApdu command{.instruction = INS_SET_CODE};
    appendTlv(command.data, TAG_KEY, typedKey);
    appendTlv(command.data, TAG_CHALLENGE, challenge);
    appendTlv(command.data, TAG_RESPONSE, response);
    return command;
}

CommandApdu createRemoveCodeCommand()
{
    CommandApdu command{.instruction = INS_SET_CODE};
    appendTlv(command.data, TAG_KEY, {});
    return command;
}

// Answers

std::optional<SelectResponse> parseSelectResponse(const QByteArray &data)
{
    const std::optional<QList<Tlv>> fields = parseTlvs(data);
    if (!fields) {
        return std::nullopt;
    }
    SelectResponse response;
    response.salt = findTlv(*fields, TAG_NAME).value_or(QByteArray());
    response.challenge = findTlv(*fields, TAG_CHALLENGE).value_or(QByteArray());
    const QByteArray version = findTlv(*fields, TAG_VERSION).value_or(QByteArray());
    if (version.size() == 3) {
        response.version = Version(static_cast<quint8>(version.at(0)), static_cast<quint8>(version.at(1)),
                                   static_cast<quint8>(version.at(2)));
    }
    // A Nitrokey with a PIN sends no salt, so the ID of all Nitrokeys comes from the serial number
    const QByteArray serialNumber = findTlv(*fields, TAG_SERIAL_NUMBER).value_or(QByteArray());
    if (std::cmp_equal(serialNumber.size(), sizeof(response.serialNumber))) {
        response.serialNumber = qFromBigEndian<quint32>(serialNumber.constData());
        response.deviceId = QString::fromLatin1(serialNumber.toHex()).rightJustified(16, QLatin1Char('0'));
    } else {
        response.deviceId = QString::fromLatin1(response.salt.toHex());
    }
    return response.deviceId.isEmpty() ? std::nullopt : std::optional(response);
}

std::optional<QList<OathCredential>> parseListResponse(const QByteArray &data, bool withProperties)
{
    const std::optional<QList<QByteArray>> entries = parseList(data);
    if (!entries) {
        return std::nullopt;
    }
    QList<OathCredential> credentials;
    for (const QByteArray &entry : *entries) {
        const auto type = static_cast<OathType>(static_cast<quint8>(entry.front()) >> 4);
        if (type != OathType::HOTP && type != OathType::TOTP) {
            continue;
        }
        QByteArray name = entry.sliced(1);
        quint8 properties = 0;
        if (withProperties && !name.isEmpty()) {
            properties = static_cast<quint8>(name.back());
            name.chop(1);
        }
        OathCredential credential = toCredential(name, type);
        credential.algorithm = static_cast<OathAlgorithm>(entry.front() & 0x0F);
        credential.requiresTouch = (properties & LISTED_PROPERTY_TOUCH) != 0;
        credentials.append(credential);
    }
    return credentials;
}

std::optional<QStringList> parseListedNames(const QByteArray &data)
{
    const std::optional<QList<QByteArray>> entries = parseList(data);
    if (!entries) {
        return std::nullopt;
    }
    QStringList names;
    for (const QByteArray &entry : *entries) {
        names.append(QString::fromUtf8(entry.sliced(1)));
    }
    return names;
}

std::optional<QString> parseCalculateResponse(const QByteArray &data)
{
    const std::optional<QList<Tlv>> fields = parseTlvs(data);
    const std::optional<QByteArray> value = fields ? findTlv(*fields, TAG_TRUNCATED_RESPONSE) : std::nullopt;
    const QString code = formatCode(value.value_or(QByteArray()));
    return code.isEmpty() ? std::nullopt : std::optional(code);
}

std::optional<QList<OathCredential>> parseCalculateAllResponse(const QByteArray &data, qint64 validUntil)
{
    // Every name is followed by a field whose tag says what kind of credential it is
    const std::optional<QList<Tlv>> fields = parseTlvs(data);
    if (!fields || fields->size() % 2 != 0) {
        return std::nullopt;
    }
    QList<OathCredential> credentials;
    for (qsizetype i = 0; i < fields->size(); i += 2) {
        const Tlv &name = fields->at(i);
        const Tlv &answer = fields->at(i + 1);
        if (name.tag != TAG_NAME || answer.value.isEmpty()) {
            return std::nullopt;
        }
        OathCredential credential = toCredential(name.value, answer.tag == TAG_HOTP ? OathType::HOTP : OathType::TOTP);
        credential.digits = static_cast<quint8>(answer.value.front());
        credential.requiresTouch = answer.tag == TAG_TOUCH;
        // The key knows no periods and has calculated all codes for the same moment
        if (answer.tag == TAG_TRUNCATED_RESPONSE && credential.period == DEFAULT_PERIOD) {
            credential.code = formatCode(answer.value);
            credential.validUntil = validUntil;
        }
        credentials.append(credential);
    }
    return credentials;
}

std::optional<QByteArray> parseValidateResponse(const QByteArray &data)
{
    const std::optional<QList<Tlv>> fields = parseTlvs(data);
    return fields ? findTlv(*fields, TAG_RESPONSE) : std::nullopt;
}

QString formatCode(const QByteArray &value)
{
    if (value.size() < 5) {
        return {};
    }
    const int digits = static_cast<quint8>(value.front());
    const quint32 number = qFromBigEndian<quint32>(value.sliced(1).constData()) & 0x7FFFFFFF;  // RFC 4226 leaves out the highest bit
    return QString::number(number).rightJustified(digits, QLatin1Char('0')).right(digits);
}

OathError errorOf(const CommandApdu &command, quint16 statusWord)
{
    const bool usesCredential = command.instruction == INS_CALCULATE || command.instruction == INS_DELETE;
    switch (statusWord) {
    case 0x6982:  // ykman says for this that nobody has touched the key
        return {.kind = command.instruction == INS_VALIDATE ? OathError::Kind::WrongPassword : OathError::Kind::TouchTimeout};
    case 0x6985:  // the same, as other applications of YubiKeys tell it
        if (command.instruction == INS_CALCULATE) {
            return {.kind = OathError::Kind::TouchTimeout};
        }
        break;
    case 0x6983:  // from a Nitrokey since firmware 1.6. All others overwrite the credential.
        return {.kind = OathError::Kind::AlreadyExists};
    case 0x6984:
        if (usesCredential) {
            return {.kind = OathError::Kind::NoSuchCredential};
        }
        break;
    case 0x6A80:
        if (command.instruction == INS_VALIDATE) {
            return {.kind = OathError::Kind::WrongPassword};
        }
        if (command.instruction == INS_PUT) {
            return {.kind = OathError::Kind::InvalidData};
        }
        break;
    case 0x6A82:  // A Nitrokey also uses it for credentials
        return {.kind = usesCredential ? OathError::Kind::NoSuchCredential : OathError::Kind::NotSupported};
    case 0x6A84:
        return {.kind = OathError::Kind::KeyFull};
    case 0x6A81:  // from a Nitrokey for SHA-512
    case 0x6D00:
    case 0x6E00:
        return {.kind = OathError::Kind::NotSupported};
    default:
        break;
    }
    return {.kind = OathError::Kind::Protocol, .code = statusWord};
}

// Serial number of a YubiKey

CommandApdu createSelectOtpCommand()
{
    return CommandApdu::select(QByteArray::fromHex("a000000527200101"));
}

CommandApdu createOtpGetSerialCommand()
{
    return {.instruction = 0x01, .p1 = 0x10};
}

CommandApdu createSelectPivCommand()
{
    return CommandApdu::select(QByteArray::fromHex("a00000030800001000"));
}

CommandApdu createPivGetSerialCommand()
{
    return {.instruction = 0xF8};
}

std::optional<quint32> parseSerialResponse(const QByteArray &data)
{
    return std::cmp_equal(data.size(), sizeof(quint32)) ? std::optional(qFromBigEndian<quint32>(data.constData())) : std::nullopt;
}

ReaderNameInfo parseReaderNameInfo(const QString &readerName)
{
    ReaderNameInfo info;
    if (readerName.contains(QStringLiteral("NEO"), Qt::CaseInsensitive)) {
        info.isNEO = true;
        info.formFactor = 0x01;
        info.valid = true;
    }
    static const QRegularExpression serialNumber(QStringLiteral("\\((\\d{10})\\)"));
    if (const QRegularExpressionMatch match = serialNumber.match(readerName); match.hasMatch()) {
        info.serialNumber = match.capturedView(1).toUInt();
        info.valid = info.valid || info.serialNumber != 0;
    }
    return info;
}

} // namespace OathProtocol
} // namespace Daemon
} // namespace YubiKeyOath
