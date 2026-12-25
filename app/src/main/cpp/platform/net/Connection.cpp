#include "Connection.h"
#include "core/Json.h"
#include "platform/crypto/Crypto.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <openssl/err.h>
#include <openssl/ssl.h>

namespace infinite::net {
namespace {
using Clock = std::chrono::steady_clock;
constexpr auto connectTimeout = std::chrono::seconds(8);
constexpr auto requestTimeout = std::chrono::seconds(30);

}

class Socket {
public:
    explicit Socket(int descriptor) : descriptor(descriptor) {}
    ~Socket() { close(descriptor); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    const int descriptor;
};

namespace {

void waitSocket(int descriptor, short events, Clock::time_point deadline, const std::function<void()>& checkpoint) {
    pollfd item{descriptor, events, 0};
    for (;;) {
        if (checkpoint) checkpoint();
        auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        if (remaining <= 0) throw Error("network_timeout", "网络请求超时");
        auto timeout = checkpoint ? std::min<int64_t>(remaining, 250) : remaining;
        int result = poll(&item, 1, static_cast<int>(timeout));
        if (result > 0) return;
        if (result < 0 && errno != EINTR) throw Error("network_io", std::strerror(errno));
    }
}

std::unique_ptr<Socket> connectTo(const Url& url, const std::function<void()>& checkpoint) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* raw = nullptr;
    int resolved = getaddrinfo(url.host.c_str(), url.port.c_str(), &hints, &raw);
    if (resolved != 0) throw Error("dns_failed", gai_strerror(resolved));
    std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> addresses(raw, freeaddrinfo);
    const auto deadline = Clock::now() + connectTimeout;
    for (auto* address = raw; address; address = address->ai_next) {
        if (checkpoint) checkpoint();
        auto socket = std::make_unique<Socket>(::socket(address->ai_family, address->ai_socktype, address->ai_protocol));
        if (socket->descriptor < 0) continue;
        fcntl(socket->descriptor, F_SETFL, O_NONBLOCK);
        if (::connect(socket->descriptor, address->ai_addr, address->ai_addrlen) == 0) return socket;
        if (errno != EINPROGRESS) continue;
        waitSocket(socket->descriptor, POLLOUT, deadline, checkpoint);
        int error = 0;
        socklen_t size = sizeof(error);
        if (getsockopt(socket->descriptor, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error == 0) return socket;
    }
    throw Error("connect_failed", "无法连接服务器");
}

}

class Connection::Impl {
public:
    Impl(const Url& url, const std::function<void()>& checkpoint)
        : socket(connectTo(url, checkpoint)), context(nullptr, freeCtx),
          session(nullptr, freeSsl), deadline(Clock::now() + requestTimeout), checkpoint(checkpoint) {
        if (url.scheme == "http") return;
        {
            std::lock_guard<std::recursive_mutex> guard(crypto::opensslLock());
            context.reset(SSL_CTX_new(TLS_client_method()));
            if (!context) throw Error("tls_failed", "TLS 初始化失败");
            if (SSL_CTX_set_min_proto_version(context.get(), TLS1_2_VERSION) != 1) failLocked();
            SSL_CTX_set_options(context.get(), SSL_OP_NO_COMPRESSION);
            SSL_CTX_set_verify(context.get(), SSL_VERIFY_PEER, nullptr);
#ifdef __ANDROID__
            if (SSL_CTX_set1_verify_cert_store(context.get(), androidTrustStore()) != 1) failLocked();
#else
            if (SSL_CTX_set_default_verify_paths(context.get()) != 1) failLocked();
#endif
            session.reset(SSL_new(context.get()));
            if (!session || SSL_set_tlsext_host_name(session.get(), url.host.c_str()) != 1 ||
                X509_VERIFY_PARAM_set1_host(SSL_get0_param(session.get()), url.host.c_str(), 0) != 1 ||
                SSL_set_fd(session.get(), socket->descriptor) != 1) failLocked();
        }
        for (;;) {
            int error = 0;
            {
                std::lock_guard<std::recursive_mutex> guard(crypto::opensslLock());
                const int result = SSL_connect(session.get());
                if (result == 1) break;
                error = SSL_get_error(session.get(), result);
                if (error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE) failLocked();
            }
            waitSslError(error);
        }
    }

    ~Impl() {
        std::lock_guard<std::recursive_mutex> guard(crypto::opensslLock());
        session.reset();
        context.reset();
    }

    size_t writeTlsChunk(const char* data, size_t remaining, int& sslError) {
        std::lock_guard<std::recursive_mutex> guard(crypto::opensslLock());
        size_t written = 0;
        const int result = SSL_write_ex(session.get(), data, remaining, &written);
        if (result == 1) {
            sslError = 0;
            return written;
        }
        sslError = SSL_get_error(session.get(), result);
        if (sslError != SSL_ERROR_WANT_READ && sslError != SSL_ERROR_WANT_WRITE) failLocked();
        return 0;
    }

    void write(std::string_view value) {
        deadline = Clock::now() + requestTimeout;
        size_t position = 0;
        while (position < value.size()) {
            if (checkpoint) checkpoint();
            size_t written = 0;
            if (session) {
                int error = 0;
                written = writeTlsChunk(value.data() + position, value.size() - position, error);
                if (error != 0) { waitSslError(error); continue; }
            } else {
                const ssize_t result = send(socket->descriptor, value.data() + position, value.size() - position, MSG_NOSIGNAL);
                if (result < 0) { waitPlain(POLLOUT); continue; }
                written = static_cast<size_t>(result);
            }
            position += written;
            deadline = Clock::now() + requestTimeout;
        }
    }

    std::string read(std::chrono::milliseconds timeout) {
        deadline = Clock::now() + timeout;
        std::array<char, 16384> buffer{};
        for (;;) {
            if (checkpoint) checkpoint();
            if (!session) {
                const ssize_t size = recv(socket->descriptor, buffer.data(), buffer.size(), 0);
                if (size < 0) { waitPlain(POLLIN); continue; }
                deadline = Clock::now() + requestTimeout;
                return {buffer.data(), static_cast<size_t>(size)};
            }
            size_t size = 0;
            int error = 0;
            {
                std::lock_guard<std::recursive_mutex> guard(crypto::opensslLock());
                const int result = SSL_read_ex(session.get(), buffer.data(), buffer.size(), &size);
                if (result == 1) {
                    deadline = Clock::now() + requestTimeout;
                    return {buffer.data(), size};
                }
                error = SSL_get_error(session.get(), result);
                if (error == SSL_ERROR_ZERO_RETURN) return {};
                // Some HTTP/1.1 servers close the TCP connection without close_notify.
                if (error == SSL_ERROR_SYSCALL && result == 0 && ERR_peek_error() == 0) return {};
                if (error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE) failLocked();
            }
            waitSslError(error);
        }
    }

private:
    static void freeCtx(SSL_CTX* ctx) {
        if (!ctx) return;
        std::lock_guard<std::recursive_mutex> guard(crypto::opensslLock());
        SSL_CTX_free(ctx);
    }

    static void freeSsl(SSL* ssl) {
        if (!ssl) return;
        std::lock_guard<std::recursive_mutex> guard(crypto::opensslLock());
        SSL_free(ssl);
    }

    static X509_STORE* loadAndroidTrustStore(const std::filesystem::path& certificates) {
        std::unique_ptr<X509_STORE, decltype(&X509_STORE_free)> store(X509_STORE_new(), X509_STORE_free);
        if (!store) failLocked();
        // Android CA filenames use a subject hash that OpenSSL 4 cannot resolve as a CApath.
        for (const std::filesystem::directory_entry& certificate : std::filesystem::directory_iterator(certificates)) {
            if (X509_STORE_load_file(store.get(), certificate.path().c_str()) != 1) failLocked();
        }
        return store.release();
    }

    static X509_STORE* androidTrustStore() {
        const std::filesystem::path certificates = std::filesystem::is_directory("/apex/com.android.conscrypt/cacerts")
            ? "/apex/com.android.conscrypt/cacerts" : "/system/etc/security/cacerts";
        static std::unique_ptr<X509_STORE, decltype(&X509_STORE_free)> store(
            loadAndroidTrustStore(certificates), X509_STORE_free);
        return store.get();
    }

    void waitPlain(short events) {
        if (errno == EINTR) return;
        if (errno != EAGAIN && errno != EWOULDBLOCK) throw Error("network_io", std::strerror(errno));
        waitSocket(socket->descriptor, events, deadline, checkpoint);
    }

    [[noreturn]] static void failLocked() {
        std::array<char, 256> message{};
        ERR_error_string_n(ERR_get_error(), message.data(), message.size());
        throw Error("tls_failed", message.data());
    }

    void waitSslError(int error) {
        if (error == SSL_ERROR_WANT_READ) waitSocket(socket->descriptor, POLLIN, deadline, checkpoint);
        else waitSocket(socket->descriptor, POLLOUT, deadline, checkpoint);
    }

    std::unique_ptr<Socket> socket;
    std::unique_ptr<SSL_CTX, void(*)(SSL_CTX*)> context;
    std::unique_ptr<SSL, void(*)(SSL*)> session;
    Clock::time_point deadline;
    const std::function<void()> checkpoint;
};

Connection::Connection(const Url& url, const std::function<void()>& checkpoint)
    : impl(std::make_unique<Impl>(url, checkpoint)) {}
Connection::~Connection() = default;
void Connection::write(std::string_view value) { impl->write(value); }
std::string Connection::read(std::chrono::milliseconds timeout) { return impl->read(timeout); }

}
