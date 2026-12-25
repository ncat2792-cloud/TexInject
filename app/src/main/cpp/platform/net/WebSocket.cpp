#include "WebSocket.h"
#include "core/Json.h"
#include "infinite_rust.h"
#include "platform/crypto/Crypto.h"

namespace infinite::net {
namespace {
constexpr size_t maxPayload = 1024 * 1024;
constexpr size_t maxHandshakeHeader = 16384;

Url websocketUrl(const std::string& url) {
    if (!url.starts_with("wss://")) throw Error("invalid_url", "推送地址必须使用 WSS");
    return parseUrl("https://" + url.substr(6));
}
}

WebSocket::WebSocket(const std::string& url, const std::function<void()>& checkpoint)
    : connection(websocketUrl(url), checkpoint) {
    const Url target = websocketUrl(url);
    const std::string key = crypto::base64(crypto::random(16));
    connection.write("GET " + target.path + " HTTP/1.1\r\nHost: " + target.authority +
        "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " + key +
        "\r\nSec-WebSocket-Version: 13\r\n\r\n");
    size_t end = std::string::npos;
    while ((end = buffered.find("\r\n\r\n")) == std::string::npos) {
        const std::string next = connection.read();
        if (next.empty()) throw Error("ws_handshake", "推送握手提前关闭");
        buffered += next;
        if (buffered.find("\r\n\r\n") == std::string::npos && buffered.size() > maxHandshakeHeader)
            throw Error("ws_handshake", "推送握手响应过长");
    }
    const std::string headers = buffered.substr(0, end);
    buffered.erase(0, end + 4);
    // The deployed legacy client uses this service-specific GUID.
    const std::string combined = key + "00000000-0000-0000-0000-000000000000";
    const std::string accept = crypto::base64(crypto::digest(crypto::Digest::Sha1, combined));
    IrError err{};
    if (!ir_ws_validate_handshake(reinterpret_cast<const uint8_t*>(headers.data()), headers.size(),
                                  reinterpret_cast<const uint8_t*>(accept.data()), accept.size(), &err))
        throw Error(err.code, err.message);
}

void WebSocket::frame(unsigned char opcode, const std::string& payload) {
    const std::string mask = crypto::random(4);
    IrBytes encoded{};
    IrError err{};
    if (!ir_ws_encode_frame(opcode, reinterpret_cast<const uint8_t*>(payload.data()), payload.size(),
                            reinterpret_cast<const uint8_t*>(mask.data()), &encoded, &err))
        throw Error(err.code, err.message);
    struct Guard {
        IrBytes bytes;
        ~Guard() { ir_bytes_free(bytes); }
    } guard{encoded};
    connection.write(std::string_view(reinterpret_cast<const char*>(encoded.ptr), encoded.len));
}

void WebSocket::send(const std::string& text) { frame(1, text); }

std::optional<std::string> WebSocket::receive() {
    auto tryDecode = [&](IrWsFrameView& view) -> bool {
        IrError err{};
        const IrWsDecodeStatus status = ir_ws_decode_frame(
            reinterpret_cast<const uint8_t*>(buffered.data()), buffered.size(), maxPayload, &view, &err);
        if (status == IR_WS_ERROR) throw Error(err.code, err.message);
        return status == IR_WS_FRAME_READY;
    };
    IrWsFrameView view{};
    if (!tryDecode(view)) {
        try {
            const std::string next = connection.read(std::chrono::seconds(1));
            if (next.empty()) throw Error("ws_closed", "推送连接已关闭");
            buffered += next;
        } catch (const Error& error) {
            if (error.code == "network_timeout") return {};
            throw;
        }
        if (!tryDecode(view)) return {};
    }
    const std::string payload = buffered.substr(view.payload_offset, view.payload_len);
    buffered.erase(0, view.frame_len);
    if (view.opcode == 8) {
        frame(8, payload);
        throw Error("ws_closed", "服务端关闭推送连接");
    }
    if (view.opcode == 9) { frame(10, payload); return {}; }
    if (view.opcode == 10) return {};
    if ((view.opcode == 0) != fragmented) throw Error("ws_frame", "推送分片顺序错误");
    if (message.size() + payload.size() > maxPayload) throw Error("ws_frame", "推送消息过长");
    message += payload;
    fragmented = !view.fin;
    if (fragmented) return {};
    std::string complete = std::move(message);
    message.clear();
    return complete;
}

}
