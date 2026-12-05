#include "serialisation.hpp"

#include <vector>
#include <cassert>
#include <span>

enum class Network_Status : uint32_t {
    Offline,
    Online,
};

struct Network {
    std::string name;
    uint64_t timeout_ms;
    Network_Status status;
};

template <>
struct serialiser<Network> {
    using types = std::tuple<std::string, uint64_t, Network_Status>;
};

void test_loose() {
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

void test_class() {
    Network network;
    network.name = "Home Network";
    network.timeout_ms = 5'000;
    network.status = Network_Status::Online;

    static_assert(constructible_from_tuple_types<Network, typename serialiser<Network>::types>);

    std::vector<std::byte> buffer(28);
    size_t bytes_written = serialise(network, buffer);
    assert(bytes_written == 26);
}

void test_string() {
    std::string_view string = "Hello, World!";

    std::vector<std::byte> buffer(16);
    size_t bytes_written = serialise(string, buffer);
    assert(bytes_written == 15);
}

int main() {
    test_loose();
    test_class();
    test_string();
}