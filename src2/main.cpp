#include "serialisation.hpp"

#include <vector>
#include <span>
#include <numeric>

enum class Network_Status : uint32_t {
    Offline,
    Online,
};

struct Network {
    std::string name;
    uint64_t timeout_ms;
    Network_Status status;
    std::vector<uint32_t> device_ids;
    bool operator==(const Network &) const = default;
};

template <>
struct serialiser<Network> {
    using types = std::tuple<std::string, uint64_t, Network_Status, std::vector<uint32_t>>;
};

std::vector<std::byte> test_serialise_loose() {
    uint64_t timeout_ms = 5'000;
    Network_Status network_status = Network_Status::Online;

    std::vector<std::byte> buffer(4);
    auto state = serialise(timeout_ms, buffer);

    buffer.resize(8);
    serialise(timeout_ms, buffer, state);
    assert(state.bytes_read == 4);

    buffer.resize(16);
    state = serialise(network_status, std::span<std::byte>{ buffer.begin() + sizeof(timeout_ms), buffer.end() });
    assert(state.bytes_read == sizeof(network_status));

    return buffer;
}

void test_deserialise_loose(const std::vector<std::byte> &buffer) {
    auto timeout_state = deserialise<uint64_t>(buffer);

    std::span<const std::byte> remaining{ buffer.begin() + timeout_state.bytes_read, buffer.end() };
    auto network_status_state = deserialise<Network_Status>(remaining);

    assert(timeout_state.value == 5'000);
    assert(network_status_state.value == Network_Status::Online);
}

void test_deserialise_loose_string() {
    std::vector<std::byte> buffer(5'000);
    std::string string{ "Hello, World!" };
    auto result = serialise(string, buffer);

    deserialise_state<std::string> state;
    deserialise(buffer, state);

    assert(state.value == string);
}

void test_class() {
    Network network;
    network.name = "Home Network";
    network.timeout_ms = 5'000;
    network.status = Network_Status::Online;
    network.device_ids.resize(50);
    std::iota(network.device_ids.begin(), network.device_ids.end(), 0);

    std::vector<std::byte> buffer(250);
    auto state = serialise(network, buffer);
    assert(state.bytes_read == 226);
    buffer.resize(state.bytes_read);

    auto deserialise_state = deserialise<Network>(buffer);
    Network &deserialised = deserialise_state.value;
    assert(deserialised == network);
}

void test_string() {
    std::string_view string = "Hello, World!";

    std::vector<std::byte> buffer(16);
    auto state = serialise(string, buffer);
    assert(state.bytes_read == 15);
}

int main() {
    using t = typename ops<std::tuple<int, int, std::string>>::type;
    static_assert(std::same_as<std::tuple_element_t<0, t>, copy_op<0, 4>>);
    static_assert(std::same_as<std::tuple_element_t<1, t>, copy_op<4, 4>>);
    static_assert(std::same_as<std::tuple_element_t<2, t>, copy_string_op<8>>);
    using o = decltype(optimise<t>());
    static_assert(std::same_as<std::tuple_element_t<0, o>, copy_op<0, 8>>);
    static_assert(std::same_as<std::tuple_element_t<1, o>, copy_string_op<8>>);

    constexpr auto new_ops = make_new_ops(std::tuple<int, int, std::string>{});

    auto buffer = test_serialise_loose();
    test_deserialise_loose(buffer);
    test_deserialise_loose_string();
    test_class();
    test_string();
}