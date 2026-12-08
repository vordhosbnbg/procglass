#pragma once

#include "collect/linux/CollectorProtocol.hpp"

#include <string>
#include <string_view>

namespace procglass::collector {

class Client {
  public:
    explicit Client(std::string_view path) : path_(path) {}
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    [[nodiscard]] std::expected<void, int> request(std::uint16_t fields = cpu);
    [[nodiscard]] std::expected<SnapshotHeader, int> receive(std::span<ProcessCounters> records);
    void disconnect();
    [[nodiscard]] int pendingFd() const {
        return pending_ ? socket_ : -1;
    }

  private:
    std::expected<void, int> connect();
    std::string path_;
    Request request_;
    int socket_{-1};
    bool pending_{};
};

} // namespace procglass::collector
