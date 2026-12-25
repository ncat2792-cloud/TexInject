#pragma once

#include "HttpClient.h"
#include <chrono>
#include <memory>

namespace infinite::net {

// One worker owns a connection. Checkpoints interrupt connect, TLS and socket I/O.
class Connection {
public:
    Connection(const Url& url, const std::function<void()>& checkpoint);
    ~Connection();
    void write(std::string_view value);
    std::string read(std::chrono::milliseconds timeout = std::chrono::seconds(30));
private:
    class Impl;
    std::unique_ptr<Impl> impl;
};

}
