#pragma once

#include "Connection.h"
#include <optional>

namespace infinite::net {

class WebSocket {
public:
    WebSocket(const std::string& url, const std::function<void()>& checkpoint);
    void send(const std::string& text);
    std::optional<std::string> receive();
private:
    void frame(unsigned char opcode, const std::string& payload);
    Connection connection;
    std::string buffered;
    std::string message;
    bool fragmented = false;
};

}
