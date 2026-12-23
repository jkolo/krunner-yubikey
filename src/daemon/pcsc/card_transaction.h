/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "card_connection.h"

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief Keeps other applications off a card for as long as this exists
 *
 * They can use the card in between and select another of its applications. So every transaction has to begin with a
 * SELECT, after which the key is locked again.
 */
class CardTransaction
{
public:
    /// @param card has to outlive the transaction
    explicit CardTransaction(CardConnection &card)
        : m_card(card)
        , m_begun(card.beginTransaction())
    {
    }

    ~CardTransaction()
    {
        if (m_begun) {
            m_card.endTransaction();
        }
    }
    Q_DISABLE_COPY_MOVE(CardTransaction)

    /// @return Why the card cannot be used, if it cannot
    [[nodiscard]] const OathResult<void> &begun() const { return m_begun; }

private:
    CardConnection &m_card;
    const OathResult<void> m_begun;
};

} // namespace Daemon
} // namespace YubiKeyOath
