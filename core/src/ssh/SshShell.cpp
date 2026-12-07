#include "winssh/ssh/SshShell.h"

#include <libssh2.h>

#include <chrono>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <sys/select.h>
#endif

namespace winssh::ssh {

namespace {

void waitReadable(std::intptr_t socket, int milliseconds)
{
    fd_set readable;
    FD_ZERO(&readable);
#ifdef _WIN32
    FD_SET(static_cast<SOCKET>(socket), &readable);
#else
    FD_SET(static_cast<int>(socket), &readable);
#endif
    timeval timeout{0, milliseconds * 1000};
    select(static_cast<int>(socket) + 1, &readable, nullptr, nullptr, &timeout);
}

} // namespace

SshShell::SshShell(std::unique_ptr<SshSession> session, const std::string& terminalType, int columns, int rows)
    : m_session(std::move(session))
{
    LIBSSH2_SESSION* s = m_session->handle();
    m_channel = libssh2_channel_open_session(s);
    if (!m_channel)
        throw SshError("Cannot open a shell channel: " + m_session->lastError());

    if (libssh2_channel_request_pty_ex(m_channel, terminalType.c_str(), static_cast<unsigned int>(terminalType.size()),
                                       nullptr, 0, columns, rows, 0, 0)
            != 0
        || libssh2_channel_shell(m_channel) != 0) {
        const std::string error = m_session->lastError();
        libssh2_channel_free(m_channel);
        m_channel = nullptr;
        throw SshError("Cannot start a remote shell: " + error);
    }
    libssh2_keepalive_config(s, 1, 30);
}

SshShell::~SshShell()
{
    m_stop = true;
    if (m_thread.joinable())
        m_thread.join();
    if (m_channel) {
        libssh2_session_set_blocking(m_session->handle(), 1);
        libssh2_session_set_timeout(m_session->handle(), 2000);
        libssh2_channel_free(m_channel);
    }
}

void SshShell::start(OutputHandler onOutput, ClosedHandler onClosed)
{
    m_thread = std::thread([this, onOutput = std::move(onOutput), onClosed = std::move(onClosed)] {
        run(onOutput, onClosed);
    });
}

void SshShell::write(std::string_view data)
{
    const std::lock_guard lock(m_mutex);
    m_outgoing.append(data);
}

void SshShell::resize(int columns, int rows)
{
    const std::lock_guard lock(m_mutex);
    m_columns = columns;
    m_rows = rows;
    m_resizePending = true;
}

void SshShell::run(const OutputHandler& onOutput, const ClosedHandler& onClosed)
{
    using Clock = std::chrono::steady_clock;
    LIBSSH2_SESSION* s = m_session->handle();
    libssh2_session_set_blocking(s, 0);

    char buffer[16384];
    std::string pending;
    auto nextKeepalive = Clock::now();
    bool closedByRemote = false;

    // libssh2 can report "try again" (or "bad use", when another request is
    // still half sent); such a call is simply repeated on a later round.
    const auto isRetry = [](ssize_t code) {
        return code == LIBSSH2_ERROR_EAGAIN || code == LIBSSH2_ERROR_BAD_USE;
    };
    bool resizePending = false;
    int columns = 0;
    int rows = 0;

    while (!m_stop) {
        {
            const std::lock_guard lock(m_mutex);
            pending += m_outgoing;
            m_outgoing.clear();
            if (m_resizePending) {
                m_resizePending = false;
                resizePending = true;
                columns = m_columns;
                rows = m_rows;
            }
        }

        bool progressed = false;
        bool failed = false;

        if (resizePending && pending.empty()
            && !isRetry(libssh2_channel_request_pty_size(m_channel, columns, rows)))
            resizePending = false;

        if (!pending.empty()) {
            const ssize_t written = libssh2_channel_write(m_channel, pending.data(), pending.size());
            if (written > 0) {
                pending.erase(0, static_cast<std::size_t>(written));
                progressed = true;
            } else if (written < 0 && !isRetry(written)) {
                failed = true;
            }
        }

        for (const int stream : {0, SSH_EXTENDED_DATA_STDERR}) {
            const ssize_t count = libssh2_channel_read_ex(m_channel, stream, buffer, sizeof(buffer));
            if (count > 0) {
                onOutput(std::string_view(buffer, static_cast<std::size_t>(count)));
                progressed = true;
            } else if (count < 0 && !isRetry(count)) {
                failed = true;
            }
        }

        if (failed || libssh2_channel_eof(m_channel)) {
            closedByRemote = true;
            break;
        }

        if (Clock::now() >= nextKeepalive) {
            int secondsToNext = 30;
            libssh2_keepalive_send(s, &secondsToNext);
            nextKeepalive = Clock::now() + std::chrono::seconds(secondsToNext > 0 ? secondsToNext : 30);
        }

        if (!progressed)
            waitReadable(m_session->socket(), 5); // short, so typed keys go out promptly
    }

    if (closedByRemote && onClosed)
        onClosed();
}

} // namespace winssh::ssh
