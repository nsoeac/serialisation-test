#include "serialisation.hpp"

#include <vector>
#include <cassert>
#include <span>

enum class Network_Status : uint32_t {
    Offline,
    Online,
};

int main() {
    uint64_t timeout_ms = 5'000;
    Network_Status network_status = Network_Status::Online;

    std::vector<std::byte> buffer(4);
    size_t bytes_written = serialise(timeout_ms, buffer);

    buffer.resize(8);
    bytes_written = serialise(timeout_ms, buffer, bytes_written);
    assert(bytes_written == sizeof(timeout_ms));

    buffer.resize(16);
    bytes_written = serialise(network_status, std::span<std::byte>{ buffer.begin() + bytes_written, buffer.end() });
    assert(bytes_written == sizeof(network_status));
}