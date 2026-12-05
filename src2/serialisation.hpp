#pragma once

#include <ranges>
#include <string>
#include <stdexcept>

template <typename R>
concept byte_buffer = requires {
    std::ranges::contiguous_range<R>;
    std::ranges::sized_range<R>;
    std::same_as<std::ranges::range_value_t<R>, std::byte>;
};

template <typename T>
concept trivially_serialisable = std::disjunction_v<
    std::is_arithmetic<T>,
    std::conjunction<std::is_array<T>, std::is_arithmetic<std::remove_all_extents_t<T>>>,
    std::is_enum<T>>;

struct serialise_state {
    size_t bytes_to_skip;
    size_t bytes_written = 0;

    serialise_state(size_t bytes_to_skip) : bytes_to_skip{ bytes_to_skip } {}
};

template <typename T>
struct serialiser;

template <byte_buffer R>
void serialise_bytes(const std::byte *bytes, size_t count, R &buffer, serialise_state &state) {
    const size_t write_size = std::min(count - std::min(count, state.bytes_to_skip), buffer.size());
    const std::byte *source = bytes + state.bytes_to_skip;
    std::byte *destination = buffer.data() + state.bytes_written + state.bytes_to_skip;
    std::memcpy(destination, source, write_size);

    state.bytes_to_skip -= std::min(write_size, state.bytes_to_skip);
    state.bytes_written += write_size;
}

template <trivially_serialisable T>
struct serialiser<T> {
    template <byte_buffer R>
    static void serialise(const T &value, R &buffer, serialise_state &state) {
        serialise_bytes(reinterpret_cast<const std::byte *>(&value), sizeof(value), buffer, state);
    }
};

template <std::convertible_to<std::string_view> T>
struct serialiser<T> {
    using size_type = uint16_t;

    template <byte_buffer R>
    static void serialise(const std::string_view &string, R &buffer, serialise_state &state) {
        const size_t string_size = string.size();

        if (string_size > std::numeric_limits<size_type>::max()) {
            throw std::runtime_error("String too large for size type");
        }

        serialiser<size_type>::serialise(static_cast<size_type>(string_size), buffer, state);
        serialise_bytes(string.data(), string_size, buffer, state);
    }
};

template <trivially_serialisable T, byte_buffer R>
[[nodiscard]] size_t serialise(const T &object, R &&buffer, size_t bytes_written = 0) {
    serialise_state state{ bytes_written };
    serialiser<T>::serialise(object, buffer, state);
    return state.bytes_written + bytes_written;
}