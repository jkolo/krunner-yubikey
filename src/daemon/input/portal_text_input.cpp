/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "portal_text_input.h"
#include "../storage/secret_storage.h"
#include "../logging_categories.h"

#include <QDebug>
#include <QDateTime>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QThread>
#include <QEventLoop>
#include <QTimer>
#include <QPointer>

#include <libportal/portal.h>
#include <gio/gio.h>
#include <linux/input-event-codes.h>

#include <memory>

namespace YubiKeyOath {
namespace Daemon {

namespace {
// Shared state for a libportal async call (TASK-025). Held by a std::shared_ptr:
// one ref lives on the caller's stack, one ref is owned by the C callback via
// user_data. This survives the caller giving up (timeout) so the late callback
// never dereferences a destroyed QEventLoop or stack variable.
//
// Same-thread invariant: createSession() runs on the main (D-Bus) thread, whose
// Qt event dispatcher is glib-integrated, so the libportal callback dispatches on
// the SAME thread that runs loop.exec(). Hence `abandoned` need not be atomic and
// QEventLoop access is safe. If portal typing is ever moved onto a worker thread
// without a glib-integrated event loop, this whole mechanism must be revisited.
struct PortalAsyncState {
    bool success = false;
    QString error;
    bool abandoned = false;          // caller timed out and returned
    QPointer<QEventLoop> loop;       // auto-nulls if the local loop is destroyed
    XdpSession *session = nullptr;   // created session (create callback only)
    GCancellable *cancellable = nullptr;  // owned here; unref'd by the callback
};
} // namespace

// =============================================================================
// Constructor / Destructor
// =============================================================================

PortalTextInput::PortalTextInput(SecretStorage *secretStorage, QObject *parent)
    : QObject(parent)
    , m_secretStorage(secretStorage)
{
    qCDebug(TextInputLog) << "PortalTextInput: Constructor";
}

PortalTextInput::~PortalTextInput()
{
    qCDebug(TextInputLog) << "PortalTextInput: Destructor";
    cleanup();
}

// =============================================================================
// TextInputProvider Interface
// =============================================================================

bool PortalTextInput::typeText(const QString &text)
{
    QElapsedTimer totalTimer;
    totalTimer.start();

    qCDebug(TextInputLog) << "PortalTextInput: typeText() called with" << text.length()
                           << "characters, persistSession:" << m_persistSession;

    if (text.isEmpty()) {
        qCWarning(TextInputLog) << "PortalTextInput: Empty text provided";
        return false;
    }

    // Reset permission state
    m_waitingForPermission = false;
    m_permissionRejected = false;

    // Initialize portal if needed (portal handle is reused across operations)
    if (!m_portal) {
        QElapsedTimer portalTimer;
        portalTimer.start();

        if (!initializePortal()) {
            qCWarning(TextInputLog) << "PortalTextInput: Failed to initialize portal";
            return false;
        }

        qCDebug(TextInputLog) << "PortalTextInput: [TIMING] Portal initialization took"
                               << portalTimer.elapsed() << "ms";
    }

    // Session management depends on persist mode
    bool sessionCreatedHere = false;

    if (m_persistSession && m_sessionReady && isSessionValid()) {
        // Reuse existing persistent session
        qCDebug(TextInputLog) << "PortalTextInput: [SESSION-REUSE] Reusing persistent session";
    } else {
        // Need to create a new session
        QElapsedTimer sessionTimer;
        sessionTimer.start();

        // Close invalid/stale session first
        if (m_sessionReady || m_session) {
            qCDebug(TextInputLog) << "PortalTextInput: Closing"
                                   << (m_persistSession ? "invalid persistent" : "stale") << "session";
            closeSession();
        }

        if (!createSession()) {
            qCWarning(TextInputLog) << "PortalTextInput: Failed to create portal session";
            const qint64 failedTime = totalTimer.elapsed();
            qCWarning(TextInputLog) << "PortalTextInput: [TIMING] Operation failed after" << failedTime << "ms";
            return false;
        }

        qCDebug(TextInputLog) << "PortalTextInput: [TIMING] Session creation took"
                               << sessionTimer.elapsed() << "ms";
        sessionCreatedHere = true;
    }

    // Send key events
    QElapsedTimer typingTimer;
    typingTimer.start();

    const bool success = sendKeyEvents(text);

    qCDebug(TextInputLog) << "PortalTextInput: [TIMING] Key events sending took"
                           << typingTimer.elapsed() << "ms";

    // Close session after operation only in non-persist mode
    if (!m_persistSession) {
        QElapsedTimer closeTimer;
        closeTimer.start();

        closeSession();

        qCDebug(TextInputLog) << "PortalTextInput: [TIMING] Session close took"
                               << closeTimer.elapsed() << "ms";
    } else {
        qCDebug(TextInputLog) << "PortalTextInput: [SESSION-PERSIST] Keeping session alive for reuse";
    }

    const qint64 totalTime = totalTimer.elapsed();
    qCDebug(TextInputLog) << "PortalTextInput: [TIMING] Total operation time:"
                           << totalTime << "ms (success:" << success
                           << ", sessionReused:" << !sessionCreatedHere << ")";

    return success;
}

bool PortalTextInput::isCompatible() const
{
    // Only works on Wayland
    const QString platformName = QGuiApplication::platformName();
    const bool isWayland = platformName == QStringLiteral("wayland");

    qCDebug(TextInputLog) << "PortalTextInput: isCompatible() - platform:" << platformName
                           << "compatible:" << isWayland;

    return isWayland;
}

QString PortalTextInput::providerName() const
{
    return QStringLiteral("Portal (libportal RemoteDesktop)");
}

void PortalTextInput::preInitialize()
{
    qCDebug(TextInputLog) << "PortalTextInput: Pre-initializing Portal session";

    // Initialize portal if needed
    if (!m_portal) {
        if (!initializePortal()) {
            qCWarning(TextInputLog) << "PortalTextInput: Pre-init failed - portal initialization failed";
            return;
        }
    }

    // Create session if needed
    if (!m_sessionReady) {
        if (!createSession()) {
            qCWarning(TextInputLog) << "PortalTextInput: Pre-init failed - session creation failed";
            return;
        }
    }

    qCDebug(TextInputLog) << "PortalTextInput: Pre-initialization complete - session ready";
}

// =============================================================================
// Portal Initialization
// =============================================================================

bool PortalTextInput::initializePortal()
{
    qCDebug(TextInputLog) << "PortalTextInput: Initializing xdg-desktop-portal connection";

    // Create portal instance (GLib-based, but works with Qt)
    m_portal = xdp_portal_new();
    if (!m_portal) {
        qCWarning(TextInputLog) << "PortalTextInput: Failed to create XdpPortal";
        return false;
    }

    qCDebug(TextInputLog) << "PortalTextInput: Portal initialized successfully";
    return true;
}

// =============================================================================
// Session Management
// =============================================================================

bool PortalTextInput::createSession()
{
    qCDebug(TextInputLog) << "PortalTextInput: Creating RemoteDesktop portal session";

    if (!m_portal) {
        qCWarning(TextInputLog) << "PortalTextInput: Portal not initialized";
        return false;
    }

    // Prepare flags for RemoteDesktop session (keyboard only)
    const XdpDeviceType devices = XDP_DEVICE_KEYBOARD;
    const XdpOutputType outputs = XDP_OUTPUT_NONE;  // No screen sharing needed
    const XdpRemoteDesktopFlags flags = XDP_REMOTE_DESKTOP_FLAG_NONE;
    const XdpCursorMode cursor_mode = XDP_CURSOR_MODE_HIDDEN;  // Hide cursor (not needed for keyboard)
    const XdpPersistMode persist_mode = XDP_PERSIST_MODE_PERSISTENT;  // Save permission permanently

    // Shared async state (TASK-025): survives a caller timeout. The callback owns
    // one shared_ptr ref via user_data and releases it when it runs.
    auto createState = std::make_shared<PortalAsyncState>();
    QEventLoop loop;
    createState->loop = &loop;
    createState->cancellable = g_cancellable_new();

    // Session-creation callback (captureless lambda → C function pointer).
    auto callback = [](GObject *source_object, GAsyncResult *result, gpointer user_data) {
        auto *holder = static_cast<std::shared_ptr<PortalAsyncState>*>(user_data);
        const std::shared_ptr<PortalAsyncState> state = *holder;
        delete holder;  // release the callback's ref slot

        GError *g_error = nullptr;
        XdpSession *session = xdp_portal_create_remote_desktop_session_finish(  // NOLINT(misc-const-correctness) - ownership transfer
            XDP_PORTAL(source_object), result, &g_error);

        if (state->cancellable) {
            g_object_unref(state->cancellable);
            state->cancellable = nullptr;
        }

        if (state->abandoned) {
            // Caller already timed out and returned: never touch the (destroyed)
            // QEventLoop or caller stack. Release whatever we received.
            if (session) {
                xdp_session_close(session);
                g_object_unref(session);
            }
            if (g_error) {
                g_error_free(g_error);
            }
            return;
        }

        if (session) {
            qCDebug(TextInputLog) << "PortalTextInput: Session created successfully";
            state->success = true;
            state->session = session;
        } else {
            qCWarning(TextInputLog) << "PortalTextInput: Session creation failed:"
                                     << (g_error ? g_error->message : "Unknown error");
            state->error = g_error ? QString::fromUtf8(g_error->message) : QStringLiteral("Unknown error");
            state->success = false;
            if (g_error) {
                g_error_free(g_error);
            }
        }

        if (state->loop) {
            state->loop->quit();
        }
    };

    // Load restore token from KWallet, kept wrapped in SecureString (TASK-033).
    QElapsedTimer tokenTimer;
    tokenTimer.start();
    SecureMemory::SecureString restoreToken;
    if (m_secretStorage) {
        restoreToken = m_secretStorage->loadRestoreToken();
        qCDebug(TextInputLog) << "PortalTextInput: [TIMING] Restore token load took"
                               << tokenTimer.elapsed() << "ms, empty:" << restoreToken.isEmpty()
                               << "length:" << restoreToken.data().length();
    }

    // Transient UTF-8 copy for the libportal FFI boundary (const char*); wiped right
    // after the create call has consumed it (below) to shrink the exposure window.
    QByteArray tokenBytes = restoreToken.isEmpty() ? QByteArray() : restoreToken.data().toUtf8();
    const char * const restore_token = tokenBytes.isEmpty() ? nullptr : tokenBytes.constData();

    if (restore_token) {
        qCDebug(TextInputLog) << "PortalTextInput: Using restore token to skip permission dialog";
    } else {
        qCDebug(TextInputLog) << "PortalTextInput: No restore token - first time setup, permission dialog will appear";
    }

    QElapsedTimer createTimer;
    createTimer.start();

    xdp_portal_create_remote_desktop_session_full(
        m_portal,
        devices,
        outputs,
        flags,
        cursor_mode,
        persist_mode,
        restore_token,
        createState->cancellable,
        callback,
        new std::shared_ptr<PortalAsyncState>(createState)  // NOLINT(cppcoreguidelines-owning-memory) - freed by the C callback
    );

    // Wait for callback with timeout
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);  // 30s timeout
    loop.exec();

    // The token has been consumed by the create call; wipe the transient copy (TASK-033).
    SecureMemory::wipeByteArray(tokenBytes);

    const bool sessionCreated = createState->success;
    const QString errorMessage = createState->error;

    qCDebug(TextInputLog) << "PortalTextInput: [TIMING] create_remote_desktop_session took"
                           << createTimer.elapsed() << "ms, success:" << sessionCreated;

    if (!sessionCreated) {
        // Timeout or failure: tell a late callback to stand down and cancel the GIO
        // op so its callback fires (releasing the shared_ptr ref → no leak). The
        // callback unrefs the cancellable; the caller never does.
        createState->abandoned = true;
        g_cancellable_cancel(createState->cancellable);

        qCWarning(TextInputLog) << "PortalTextInput: Session creation failed or timed out:" << errorMessage;

        if (errorMessage.contains(QStringLiteral("denied")) || errorMessage.contains(QStringLiteral("cancelled"))) {
            m_permissionRejected = true;
        } else {
            m_waitingForPermission = true;
        }

        return false;
    }

    m_session = createState->session;
    if (!m_session) {
        qCWarning(TextInputLog) << "PortalTextInput: Failed to retrieve session";
        return false;
    }

    qCDebug(TextInputLog) << "PortalTextInput: Session retrieved successfully";

    // Start the session to activate it for keyboard emulation. Same shared-state
    // pattern as creation (TASK-025).
    auto startState = std::make_shared<PortalAsyncState>();
    QEventLoop startLoop;
    startState->loop = &startLoop;
    startState->cancellable = g_cancellable_new();

    // Session-start callback (captureless lambda → C function pointer).
    auto startCallback = [](GObject *source_object, GAsyncResult *result, gpointer user_data) {
        auto *holder = static_cast<std::shared_ptr<PortalAsyncState>*>(user_data);
        const std::shared_ptr<PortalAsyncState> state = *holder;
        delete holder;  // release the callback's ref slot

        GError *g_error = nullptr;
        const gboolean started = xdp_session_start_finish(XDP_SESSION(source_object), result, &g_error);

        if (state->cancellable) {
            g_object_unref(state->cancellable);
            state->cancellable = nullptr;
        }

        if (state->abandoned) {
            if (g_error) {
                g_error_free(g_error);
            }
            return;
        }

        if (started) {
            qCDebug(TextInputLog) << "PortalTextInput: Session started successfully";
            state->success = true;
        } else {
            qCWarning(TextInputLog) << "PortalTextInput: Session start failed:"
                                     << (g_error ? g_error->message : "Unknown error");
            state->error = g_error ? QString::fromUtf8(g_error->message) : QStringLiteral("Unknown error");
            state->success = false;
            if (g_error) {
                g_error_free(g_error);
            }
        }

        if (state->loop) {
            state->loop->quit();
        }
    };

    QElapsedTimer startTimer;
    startTimer.start();

    xdp_session_start(
        m_session,
        nullptr,  // parent window
        startState->cancellable,
        startCallback,
        new std::shared_ptr<PortalAsyncState>(startState)  // NOLINT(cppcoreguidelines-owning-memory) - freed by the C callback
    );

    // Wait for callback with timeout
    QTimer::singleShot(30000, &startLoop, &QEventLoop::quit);  // 30s timeout
    startLoop.exec();

    const bool sessionStarted = startState->success;
    const QString startErrorMessage = startState->error;

    qCDebug(TextInputLog) << "PortalTextInput: [TIMING] xdp_session_start took"
                           << startTimer.elapsed() << "ms, success:" << sessionStarted;

    if (!sessionStarted) {
        // Timeout or failure: stand down a late callback and cancel the GIO op.
        startState->abandoned = true;
        g_cancellable_cancel(startState->cancellable);

        qCWarning(TextInputLog) << "PortalTextInput: Session start failed or timed out:" << startErrorMessage;

        if (startErrorMessage.contains(QStringLiteral("denied")) || startErrorMessage.contains(QStringLiteral("cancelled"))) {
            m_permissionRejected = true;
        } else {
            m_waitingForPermission = true;
        }

        return false;
    }

    // Log persist mode for diagnostics
    qCDebug(TextInputLog) << "PortalTextInput: [DIAGNOSTIC] Session persist mode:"
                           << static_cast<int>(xdp_session_get_persist_mode(m_session));

    // Get restore token for future sessions (to skip permission dialog)
    char *token = xdp_session_get_restore_token(m_session);  // NOLINT(misc-const-correctness) - needs g_free()
    if (token) {
        const QString newToken = QString::fromUtf8(token);
        g_free(token);  // Free GLib-allocated string

        qCDebug(TextInputLog) << "PortalTextInput: [DIAGNOSTIC] Got new restore token, length:" << newToken.length();

        // Save to KWallet for persistence across daemon restarts
        if (m_secretStorage) {
            if (m_secretStorage->saveRestoreToken(newToken)) {
                qCDebug(TextInputLog) << "PortalTextInput: Restore token saved to KWallet for future sessions";
            } else {
                qCWarning(TextInputLog) << "PortalTextInput: Failed to save restore token to KWallet";
            }
        } else {
            qCWarning(TextInputLog) << "PortalTextInput: No SecretStorage available, token won't persist across restarts";
        }
    } else {
        qCWarning(TextInputLog) << "PortalTextInput: [DIAGNOSTIC] No restore token returned by portal"
                                 << "- compositor may not support token persistence";
    }

    m_sessionReady = true;
    qCDebug(TextInputLog) << "PortalTextInput: Session ready for keyboard emulation";
    return true;
}

// =============================================================================
// Keyboard Emulation via libportal API
// =============================================================================

bool PortalTextInput::sendKeycode(uint32_t keycode, bool pressed)
{
    if (!m_session || !m_sessionReady) {
        qCWarning(TextInputLog) << "PortalTextInput: Session not ready for keycode" << keycode;
        return false;
    }

    // Use libportal's keyboard emulation API
    // Parameters:
    // - session: XdpSession pointer
    // - keysym: FALSE = evdev keycode (not X11 keysym)
    // - key: evdev keycode value
    // - state: XDP_KEY_PRESSED (1) or XDP_KEY_RELEASED (0)
    const XdpKeyState state = pressed ? XDP_KEY_PRESSED : XDP_KEY_RELEASED;

    xdp_session_keyboard_key(m_session, FALSE, static_cast<int>(keycode), state);

    return true;
}

bool PortalTextInput::sendKeyEvents(const QString &text)
{
    qCDebug(TextInputLog) << "PortalTextInput: Sending" << text.length() << "characters via libportal";
    qCDebug(TextInputLog) << "PortalTextInput: [TIMING] Started at" << QDateTime::currentMSecsSinceEpoch();

    bool success = true;

    for (const QChar &ch : text) {
        uint32_t keycode = 0;
        bool needShift = false;

        if (!convertCharToKeycode(ch, keycode, needShift)) {
            qCWarning(TextInputLog) << "PortalTextInput: Failed to convert character:" << ch;
            success = false;
            continue;
        }

        // Press shift if needed
        if (needShift) {
            if (!sendKeycode(KEY_LEFTSHIFT, true)) {
                success = false;
                continue;
            }
            QThread::msleep(KEY_DELAY_MS);
        }

        // Press key
        if (!sendKeycode(keycode, true)) {
            success = false;
            if (needShift) {
                sendKeycode(KEY_LEFTSHIFT, false);  // Release shift even on error
            }
            continue;
        }
        QThread::msleep(KEY_DELAY_MS);

        // Release key
        if (!sendKeycode(keycode, false)) {
            success = false;
            if (needShift) {
                sendKeycode(KEY_LEFTSHIFT, false);
            }
            continue;
        }
        QThread::msleep(KEY_DELAY_MS);

        // Release shift if needed
        if (needShift) {
            if (!sendKeycode(KEY_LEFTSHIFT, false)) {
                success = false;
            }
            QThread::msleep(KEY_DELAY_MS);
        }
    }

    qCDebug(TextInputLog) << "PortalTextInput: [TIMING] Finished at" << QDateTime::currentMSecsSinceEpoch();
    qCDebug(TextInputLog) << "PortalTextInput: Sent" << text.length() << "characters, success:" << success;

    return success;
}

// =============================================================================
// Character to Keycode Conversion (US Keyboard Layout)
// =============================================================================

bool PortalTextInput::convertCharToKeycode(QChar ch, uint32_t &keycode, bool &needShift)
{
    needShift = false;
    char16_t const unicode = ch.unicode();

    // Numbers (0-9)
    if (unicode >= '0' && unicode <= '9') {
        keycode = KEY_1 + (unicode - '1');
        if (unicode == '0') {
            keycode = KEY_0;
        }
        return true;
    }

    // Lowercase letters (a-z)
    if (unicode >= 'a' && unicode <= 'z') {
        keycode = KEY_A + (unicode - 'a');
        return true;
    }

    // Uppercase letters (A-Z)
    if (unicode >= 'A' && unicode <= 'Z') {
        keycode = KEY_A + (unicode - 'A');
        needShift = true;
        return true;
    }

    // Special characters (unshifted)
    switch (ch.unicode()) {
    case ' ':  keycode = KEY_SPACE; break;
    case '-':  keycode = KEY_MINUS; break;
    case '=':  keycode = KEY_EQUAL; break;
    case '[':  keycode = KEY_LEFTBRACE; break;
    case ']':  keycode = KEY_RIGHTBRACE; break;
    case ';':  keycode = KEY_SEMICOLON; break;
    case '\'': keycode = KEY_APOSTROPHE; break;
    case '`':  keycode = KEY_GRAVE; break;
    case '\\': keycode = KEY_BACKSLASH; break;
    case ',':  keycode = KEY_COMMA; break;
    case '.':  keycode = KEY_DOT; break;
    case '/':  keycode = KEY_SLASH; break;
    case '\n': keycode = KEY_ENTER; break;
    case '\t': keycode = KEY_TAB; break;

    // Shifted special characters
    case '!':  keycode = KEY_1; needShift = true; break;
    case '@':  keycode = KEY_2; needShift = true; break;
    case '#':  keycode = KEY_3; needShift = true; break;
    case '$':  keycode = KEY_4; needShift = true; break;
    case '%':  keycode = KEY_5; needShift = true; break;
    case '^':  keycode = KEY_6; needShift = true; break;
    case '&':  keycode = KEY_7; needShift = true; break;
    case '*':  keycode = KEY_8; needShift = true; break;
    case '(':  keycode = KEY_9; needShift = true; break;
    case ')':  keycode = KEY_0; needShift = true; break;
    case '_':  keycode = KEY_MINUS; needShift = true; break;
    case '+':  keycode = KEY_EQUAL; needShift = true; break;
    case '{':  keycode = KEY_LEFTBRACE; needShift = true; break;
    case '}':  keycode = KEY_RIGHTBRACE; needShift = true; break;
    case ':':  keycode = KEY_SEMICOLON; needShift = true; break;
    case '"':  keycode = KEY_APOSTROPHE; needShift = true; break;
    case '~':  keycode = KEY_GRAVE; needShift = true; break;
    case '|':  keycode = KEY_BACKSLASH; needShift = true; break;
    case '<':  keycode = KEY_COMMA; needShift = true; break;
    case '>':  keycode = KEY_DOT; needShift = true; break;
    case '?':  keycode = KEY_SLASH; needShift = true; break;

    default:
        qCWarning(TextInputLog) << "PortalTextInput: Unsupported character:" << ch;
        return false;
    }

    return true;
}

// =============================================================================
// Session Lifecycle Management
// =============================================================================

void PortalTextInput::closeSession()
{
    qCDebug(TextInputLog) << "PortalTextInput: Closing session (keeping portal handle for reuse)";

    m_sessionReady = false;

    if (m_session) {
        // Close session via portal
        xdp_session_close(m_session);
        m_session = nullptr;
        qCDebug(TextInputLog) << "PortalTextInput: Session closed successfully";
    }

    // Keep m_portal alive for fast session recreation
}

void PortalTextInput::cleanup()
{
    qCDebug(TextInputLog) << "PortalTextInput: Full cleanup (session + portal)";

    // Close session first
    closeSession();

    // Then close portal
    if (m_portal) {
        g_object_unref(m_portal);
        m_portal = nullptr;
        qCDebug(TextInputLog) << "PortalTextInput: Portal handle released";
    }
}

bool PortalTextInput::isSessionValid() const
{
    if (!m_session || !m_sessionReady) {
        return false;
    }

    const XdpSessionState state = xdp_session_get_session_state(m_session);
    const bool valid = (state == XDP_SESSION_ACTIVE);

    if (!valid) {
        qCDebug(TextInputLog) << "PortalTextInput: Session state is"
                               << static_cast<int>(state) << "(not ACTIVE)";
    }

    return valid;
}

void PortalTextInput::setPersistSession(bool persist)
{
    qCDebug(TextInputLog) << "PortalTextInput: setPersistSession:" << persist;
    m_persistSession = persist;
}

} // namespace Daemon
} // namespace YubiKeyOath
