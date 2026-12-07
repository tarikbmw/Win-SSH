#pragma once

#include "winssh/ssh/SshSession.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

typedef struct _LIBSSH2_CHANNEL LIBSSH2_CHANNEL;

namespace winssh::ssh {

// Interactive remote shell on its own connection, with a reader thread.
class SshShell {
public:
    using OutputHandler = std::function<void(std::string_view)>;
    using ClosedHandler = std::function<void()>;

    // Takes a connected session and opens a shell with a pseudo-terminal of
    // the given type (the TERM value, e.g. "xterm-256color") and size.
    // Throws SshError.
    SshShell(std::unique_ptr<SshSession> session, const std::string& terminalType, int columns, int rows);
    // Stops the reader thread and closes the connection.
    ~SshShell();

    // Starts reading. Both handlers are called on the reader thread.
    // onClosed fires when the remote side ends the shell or the connection
    // is lost; it must not destroy this object directly (hand over to
    // another thread first).
    void start(OutputHandler onOutput, ClosedHandler onClosed);

    // Queues bytes to send to the shell. Safe to call from any thread.
    void write(std::string_view data);

    // Tells the server the new size of the terminal. Safe to call from any thread.
    void resize(int columns, int rows);

private:
    void run(const OutputHandler& onOutput, const ClosedHandler& onClosed);

    std::unique_ptr<SshSession> m_session;
    LIBSSH2_CHANNEL* m_channel = nullptr;
    std::thread m_thread;
    std::atomic<bool> m_stop{false};
    std::mutex m_mutex;
    std::string m_outgoing;
    int m_columns = 0;
    int m_rows = 0;
    bool m_resizePending = false;
};

} // namespace winssh::ssh
