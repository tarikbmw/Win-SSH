#include "winssh/ssh/SshSession.h"

#include <libssh2.h>

#include <cstdlib>
#include <cstring>
#include <mutex>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace winssh::ssh {

namespace {

constexpr int kConnectTimeoutSeconds = 15;
constexpr long kOperationTimeoutMs = 30000;

void globalInit()
{
    static std::once_flag once;
    std::call_once(once, [] {
#ifdef _WIN32
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
#endif
        libssh2_init(0);
    });
}

#ifdef _WIN32
using NativeSocket = SOCKET;
const NativeSocket kInvalidSocket = INVALID_SOCKET;
void closeSocket(NativeSocket s) { closesocket(s); }
void setNonBlocking(NativeSocket s, bool on)
{
    u_long mode = on ? 1 : 0;
    ioctlsocket(s, FIONBIO, &mode);
}
bool connectInProgress() { return WSAGetLastError() == WSAEWOULDBLOCK; }
#else
using NativeSocket = int;
const NativeSocket kInvalidSocket = -1;
void closeSocket(NativeSocket s) { ::close(s); }
void setNonBlocking(NativeSocket s, bool on)
{
    const int flags = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, on ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK));
}
bool connectInProgress() { return errno == EINPROGRESS; }
#endif

// Connects with a timeout. Returns false if this address cannot be reached.
bool connectWithTimeout(NativeSocket s, const sockaddr* address, socklen_t length)
{
    setNonBlocking(s, true);
    if (::connect(s, address, length) != 0) {
        if (!connectInProgress())
            return false;

        fd_set writable;
        fd_set failed;
        FD_ZERO(&writable);
        FD_ZERO(&failed);
        FD_SET(s, &writable);
        FD_SET(s, &failed);
        timeval timeout{kConnectTimeoutSeconds, 0};
        if (select(static_cast<int>(s) + 1, nullptr, &writable, &failed, &timeout) <= 0)
            return false;

        int error = 0;
        socklen_t errorLength = sizeof(error);
        if (getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &errorLength) != 0 || error != 0)
            return false;
    }
    setNonBlocking(s, false);
    return true;
}

NativeSocket openSocket(const std::string& host, int port)
{
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* addresses = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &addresses) != 0)
        throw SshError("Cannot resolve host name: " + host);

    NativeSocket result = kInvalidSocket;
    for (const addrinfo* a = addresses; a && result == kInvalidSocket; a = a->ai_next) {
        const NativeSocket s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s == kInvalidSocket)
            continue;
#ifdef SO_NOSIGPIPE
        // macOS has no MSG_NOSIGNAL: without this, a write to a dropped
        // connection raises SIGPIPE and ends the program.
        const int noSigPipe = 1;
        setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &noSigPipe, sizeof(noSigPipe));
#endif
        if (connectWithTimeout(s, a->ai_addr, static_cast<socklen_t>(a->ai_addrlen)))
            result = s;
        else
            closeSocket(s);
    }
    freeaddrinfo(addresses);

    if (result == kInvalidSocket)
        throw SshError("Cannot connect to " + host + ":" + std::to_string(port)
                       + " (connection refused or timed out)");
    return result;
}

std::string base64(const unsigned char* data, std::size_t size)
{
    static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < size; i += 3) {
        const unsigned b0 = data[i];
        const unsigned b1 = i + 1 < size ? data[i + 1] : 0;
        const unsigned b2 = i + 2 < size ? data[i + 2] : 0;
        out += table[b0 >> 2];
        out += table[((b0 & 3) << 4) | (b1 >> 4)];
        if (i + 1 < size)
            out += table[((b1 & 15) << 2) | (b2 >> 6)];
        if (i + 2 < size)
            out += table[b2 & 63];
    }
    return out; // unpadded, like ssh-keygen prints fingerprints
}

int knownHostKeyBit(int hostKeyType)
{
    switch (hostKeyType) {
    case LIBSSH2_HOSTKEY_TYPE_RSA:
        return LIBSSH2_KNOWNHOST_KEY_SSHRSA;
    case LIBSSH2_HOSTKEY_TYPE_DSS:
        return LIBSSH2_KNOWNHOST_KEY_SSHDSS;
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_256:
        return LIBSSH2_KNOWNHOST_KEY_ECDSA_256;
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_384:
        return LIBSSH2_KNOWNHOST_KEY_ECDSA_384;
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_521:
        return LIBSSH2_KNOWNHOST_KEY_ECDSA_521;
    case LIBSSH2_HOSTKEY_TYPE_ED25519:
        return LIBSSH2_KNOWNHOST_KEY_ED25519;
    default:
        return LIBSSH2_KNOWNHOST_KEY_UNKNOWN;
    }
}

// Answers every keyboard-interactive prompt with the password. Servers that
// use PAM often offer only this instead of plain password authentication.
void keyboardInteractive(const char*, int, const char*, int, int promptCount,
                         const LIBSSH2_USERAUTH_KBDINT_PROMPT*, LIBSSH2_USERAUTH_KBDINT_RESPONSE* responses,
                         void** abstract)
{
    const auto* self = static_cast<const SshSession*>(*abstract);
    const std::string& password = self->password();
    for (int i = 0; i < promptCount; ++i) {
        // libssh2 releases the text with free().
        char* copy = static_cast<char*>(std::malloc(password.size() + 1));
        std::memcpy(copy, password.c_str(), password.size() + 1);
        responses[i].text = copy;
        responses[i].length = static_cast<unsigned int>(password.size());
    }
}

} // namespace

SshSession::SshSession()
{
    globalInit();
}

SshSession::~SshSession()
{
    if (m_session) {
        libssh2_session_set_blocking(m_session, 1);
        libssh2_session_set_timeout(m_session, 2000);
        disconnect();
        libssh2_session_free(m_session);
    }
    if (m_socket != -1)
        closeSocket(static_cast<NativeSocket>(m_socket));
}

std::string SshSession::lastError() const
{
    char* message = nullptr;
    libssh2_session_last_error(m_session, &message, nullptr, 0);
    return message ? message : "unknown error";
}

void SshSession::disconnect()
{
    if (m_session)
        libssh2_session_disconnect(m_session, "Closing");
}

void SshSession::connect(const ConnectionParams& params, const HostKeyPrompt& hostKeyPrompt)
{
    if (m_session)
        throw SshError("Session is already connected");

    m_socket = static_cast<std::intptr_t>(openSocket(params.host, params.port));

    m_session = libssh2_session_init_ex(nullptr, nullptr, nullptr, this);
    if (!m_session)
        throw SshError("Cannot create SSH session");
    libssh2_session_set_blocking(m_session, 1);
    libssh2_session_set_timeout(m_session, kOperationTimeoutMs);

    if (libssh2_session_handshake(m_session, static_cast<libssh2_socket_t>(m_socket)) != 0)
        throw SshError("SSH handshake failed: " + lastError());

    verifyHostKey(params, hostKeyPrompt);
    authenticate(params);
}

void SshSession::verifyHostKey(const ConnectionParams& params, const HostKeyPrompt& hostKeyPrompt)
{
    std::size_t keyLength = 0;
    int keyType = 0;
    const char* key = libssh2_session_hostkey(m_session, &keyLength, &keyType);
    if (!key)
        throw SshError("Server did not present a host key");

    LIBSSH2_KNOWNHOSTS* hosts = libssh2_knownhost_init(m_session);
    if (!hosts)
        throw SshError("Cannot check host key: " + lastError());
    struct Free {
        LIBSSH2_KNOWNHOSTS* hosts;
        ~Free() { libssh2_knownhost_free(hosts); }
    } freeHosts{hosts};

    // A missing file simply means no host is known yet.
    if (!params.knownHostsPath.empty())
        libssh2_knownhost_readfile(hosts, params.knownHostsPath.c_str(), LIBSSH2_KNOWNHOST_FILE_OPENSSH);

    const int check = libssh2_knownhost_checkp(hosts, params.host.c_str(), params.port, key, keyLength,
                                               LIBSSH2_KNOWNHOST_TYPE_PLAIN | LIBSSH2_KNOWNHOST_KEYENC_RAW,
                                               nullptr);
    if (check == LIBSSH2_KNOWNHOST_CHECK_MATCH)
        return;

    if (check == LIBSSH2_KNOWNHOST_CHECK_MISMATCH) {
        throw SshError("The host key of " + params.host
                       + " has changed since the last connection. This can mean that someone is "
                         "intercepting the connection. The connection was refused.\n\n"
                         "If the server was reinstalled, remove its line from:\n"
                       + params.knownHostsPath);
    }
    if (check != LIBSSH2_KNOWNHOST_CHECK_NOTFOUND)
        throw SshError("Cannot check host key: " + lastError());

    HostKeyInfo info;
    info.host = params.host;
    info.port = params.port;
    if (const char* hash = libssh2_hostkey_hash(m_session, LIBSSH2_HOSTKEY_HASH_SHA256))
        info.fingerprint = "SHA256:" + base64(reinterpret_cast<const unsigned char*>(hash), 32);

    if (!hostKeyPrompt || !hostKeyPrompt(info))
        throw SshError("The host key was not accepted");

    if (params.knownHostsPath.empty())
        return;
    const std::string name = params.port == 22
        ? params.host
        : "[" + params.host + "]:" + std::to_string(params.port);
    libssh2_knownhost_addc(hosts, name.c_str(), nullptr, key, keyLength, nullptr, 0,
                           LIBSSH2_KNOWNHOST_TYPE_PLAIN | LIBSSH2_KNOWNHOST_KEYENC_RAW | knownHostKeyBit(keyType),
                           nullptr);
    if (libssh2_knownhost_writefile(hosts, params.knownHostsPath.c_str(), LIBSSH2_KNOWNHOST_FILE_OPENSSH) != 0)
        throw SshError("Cannot save host key to " + params.knownHostsPath);
}

void SshSession::authenticate(const ConnectionParams& params)
{
    const char* user = params.user.c_str();
    const auto userLength = static_cast<unsigned int>(params.user.size());

    // Also tells us which methods the server accepts. NULL with an
    // authenticated session means the server needs no authentication.
    const char* methods = libssh2_userauth_list(m_session, user, userLength);
    if (!methods && libssh2_userauth_authenticated(m_session))
        return;
    const std::string offered = methods ? methods : "";

    switch (params.auth) {
    case AuthMethod::Password:
        m_password = params.password;
        if (offered.find("password") != std::string::npos
            && libssh2_userauth_password(m_session, user, params.password.c_str()) == 0)
            break;
        if (offered.find("keyboard-interactive") != std::string::npos)
            libssh2_userauth_keyboard_interactive(m_session, user, &keyboardInteractive);
        break;
    case AuthMethod::KeyFile:
        libssh2_userauth_publickey_fromfile(m_session, user, nullptr, params.keyPath.c_str(),
                                            params.passphrase.c_str());
        break;
    case AuthMethod::Agent:
        authenticateWithAgent(params.user);
        break;
    }
    m_password.clear();

    if (!libssh2_userauth_authenticated(m_session)) {
        throw SshError("Authentication failed for user " + params.user + ": " + lastError()
                       + "\n\nThe server accepts: " + (offered.empty() ? "(unknown)" : offered));
    }
}

void SshSession::authenticateWithAgent(const std::string& user)
{
    LIBSSH2_AGENT* agent = libssh2_agent_init(m_session);
    if (!agent)
        throw SshError("Cannot use the SSH agent: " + lastError());
    struct Free {
        LIBSSH2_AGENT* agent;
        ~Free()
        {
            libssh2_agent_disconnect(agent);
            libssh2_agent_free(agent);
        }
    } freeAgent{agent};

    if (libssh2_agent_connect(agent) != 0)
        throw SshError("Cannot connect to the SSH agent. Is it running?");
    if (libssh2_agent_list_identities(agent) != 0)
        throw SshError("Cannot read keys from the SSH agent: " + lastError());

    libssh2_agent_publickey* identity = nullptr;
    while (libssh2_agent_get_identity(agent, &identity, identity) == 0) {
        if (libssh2_agent_userauth(agent, user.c_str(), identity) == 0)
            return;
    }
}

} // namespace winssh::ssh
