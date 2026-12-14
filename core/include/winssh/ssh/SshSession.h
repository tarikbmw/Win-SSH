#pragma once

#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>

typedef struct _LIBSSH2_SESSION LIBSSH2_SESSION;

namespace winssh::ssh {

enum class AuthMethod { Password, KeyFile, Agent };

struct ConnectionParams {
    std::string host;
    int port = 22;
    std::string user;
    AuthMethod auth = AuthMethod::Password;
    std::string password;       // AuthMethod::Password
    std::string keyPath;        // AuthMethod::KeyFile
    std::string passphrase;     // AuthMethod::KeyFile, empty if the key is not encrypted
    std::string knownHostsPath; // OpenSSH-format known_hosts file; created when needed
};

struct HostKeyInfo {
    std::string host;
    int port = 22;
    std::string fingerprint; // "SHA256:..." as printed by ssh-keygen -l
};

// Asked when the server is not in the known_hosts file. Return true to trust
// the key and remember it. Called on the thread that runs connect().
using HostKeyPrompt = std::function<bool(const HostKeyInfo&)>;

class SshError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// One authenticated SSH connection. Not thread-safe: the owner must make sure
// only one thread uses it at a time.
class SshSession {
public:
    SshSession();
    ~SshSession();
    SshSession(const SshSession&) = delete;
    SshSession& operator=(const SshSession&) = delete;

    // Connects, verifies the host key and authenticates. Throws SshError.
    // A host key that differs from the remembered one is always refused.
    void connect(const ConnectionParams& params, const HostKeyPrompt& hostKeyPrompt);

    LIBSSH2_SESSION* handle() const { return m_session; }
    std::intptr_t socket() const { return m_socket; }
    std::string lastError() const;

    // Sends a disconnect message. The session cannot be used afterwards.
    void disconnect();

    // Used by the keyboard-interactive callback.
    const std::string& password() const { return m_password; }

private:
    void verifyHostKey(const ConnectionParams& params, const HostKeyPrompt& hostKeyPrompt);
    void authenticate(const ConnectionParams& params);
    void authenticateWithAgent(const std::string& user);

    LIBSSH2_SESSION* m_session = nullptr;
    std::intptr_t m_socket = -1;
    std::string m_password;
};

} // namespace winssh::ssh
