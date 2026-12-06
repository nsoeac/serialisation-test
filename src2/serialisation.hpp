#pragma once

#include <ranges>
#include <string>
#include <stdexcept>
#include <cassert>

struct placeholder {
    template <typename T>
    operator T() { return {}; }
};

template <typename T, typename Tuple>
struct default_constructible_from_tuple : std::bool_constant<false> {};

template <typename T, typename... Ts>
struct default_constructible_from_tuple<T, std::tuple<Ts...>>
    : std::bool_constant<
          std::default_initializable<T>
          && std::constructible_from<T, Ts...>
          && !std::constructible_from<T, Ts..., placeholder>> {};

template <typename T>
concept trivially_serialisable = std::disjunction_v<
    std::is_arithmetic<T>,
    std::conjunction<std::is_array<T>, std::is_arithmetic<std::remove_all_extents_t<T>>>,
    std::is_enum<T>>;

template <typename T>
struct serialiser;

template <typename T>
using members = typename serialiser<T>::types;

template <typename T, size_t N>
using nth_member = std::tuple_element_t<N, members<T>>;

template <typename T>
constexpr size_t member_count = std::tuple_size_v<members<T>>;

template <typename T>
concept string_serialisable = std::convertible_to<T, std::string_view>;

template <typename T>
concept explicitly_serialisable
    = string_serialisable<T>
    || (!trivially_serialisable<T>
        && requires { typename serialiser<T>::types; }
        && default_constructible_from_tuple<T, typename serialiser<T>::types>::value);

template <typename T>
concept serialisable = trivially_serialisable<T> || explicitly_serialisable<T>;

consteval size_t align(size_t n, size_t m) {
    return ((n / m) + (n % m != 0)) * m;
}

template <typename T, typename U>
consteval size_t align(size_t offset) {
    size_t t_end = offset + sizeof(T);
    size_t next_t_start = align(t_end, std::alignment_of_v<T>);
    size_t u_start = align(next_t_start, std::alignment_of_v<U>);
    return u_start;
}

// TODO: Making everything generic on this will cause bloat.
template <typename R>
concept byte_buffer = requires {
    std::ranges::contiguous_range<R>;
    std::ranges::sized_range<R>;
    std::same_as<std::ranges::range_value_t<R>, std::byte>;
};

struct serialise_state {
    size_t bytes_to_skip;
    size_t bytes_written = 0;

    serialise_state(size_t bytes_to_skip) noexcept : bytes_to_skip{ bytes_to_skip } {}
};

template <typename T>
struct deserialise_stack_element;

template <trivially_serialisable T>
struct deserialise_stack_element<T> {};

template <string_serialisable T>
struct deserialise_stack_element<T> {
    uint16_t string_size;
};

template <typename T, size_t N>
using nth_stack_element = deserialise_stack_element<nth_member<T, N>>;

template <serialisable T, typename Types>
struct deserialise_stack_base;

// deserialise_stack is checked for standard layout in deserialise_state.
// The (mandatory) empty base optimisation allows for the stack to have a well-defined layout if the stack elements are subclasses.
// The second level of inheritance is just to make the declaration of the stack in deserialise_state nicer.
template <serialisable T, typename... Types>
struct deserialise_stack_base<T, std::tuple<Types...>> : deserialise_stack_element<Types...> {};

template <serialisable T>
struct deserialise_stack : deserialise_stack_base<T, members<T>> {};

template <serialisable T, size_t N, size_t I = 0>
consteval size_t stack_offset(size_t offset = 0) {
    if constexpr (I == N) {
        return offset;
    } else {
        return stack_offset<T, N, I + 1>(align<nth_stack_element<T, I>, nth_stack_element<T, I + 1>>(offset));
    }
}

template <serialisable T, size_t N, size_t I = 0>
consteval size_t member_offset(size_t offset = 0) {
    if constexpr (I == N) {
        return offset;
    } else {
        return stack_offset<T, N, I + 1>(align<nth_member<T, I>, nth_member<T, I + 1>>(offset));
    }
}

template <serialisable T>
    requires std::is_standard_layout_v<deserialise_stack<T>>
struct deserialise_state {
    T value;
    deserialise_stack<T> stack;

    template <size_t N>
    using nth_member = nth_member<T, N>;

    static constexpr size_t member_count = member_count<T>;

    size_t bytes_to_skip = 0;
    size_t bytes_read = 0;
};

template <typename T, typename U>
using const_if_const = std::conditional_t<std::is_const_v<T>, std::add_const_t<U>, U>;

template <size_t N, typename T, typename U = std::remove_cvref_t<T>>
decltype(auto) get_member(T &value) {
    static constexpr size_t offset = member_offset<U, N>();
    auto &member = *reinterpret_cast<const_if_const<T, nth_member<U, N>> *>(reinterpret_cast<const_if_const<T, std::byte> *>(&value) + offset);
    return member;
}

template <size_t N, typename T>
auto &get_member(deserialise_state<T> &state) {
    return get_member<N>(state.value);
}

template <size_t N, typename T>
auto &get_stack(deserialise_state<T> &state) {
    static constexpr size_t offset = stack_offset<T, N>();
    auto &stack = *reinterpret_cast<nth_stack_element<T, N> *>(reinterpret_cast<std::byte *>(&state.stack) + offset);
    return stack;
}

void serialise_bytes(const std::byte *bytes, size_t count, byte_buffer auto &buffer, serialise_state &state) {
    assert(state.bytes_written <= buffer.size());

    const size_t bytes_remaining = buffer.size() - state.bytes_written;
    const size_t bytes_requested = count - std::min(count, state.bytes_to_skip);
    const size_t write_size = std::min(bytes_requested, bytes_remaining);
    const std::byte *source = bytes + state.bytes_to_skip;
    std::byte *destination = buffer.data() + state.bytes_written + state.bytes_to_skip;
    std::memcpy(destination, source, write_size);

    state.bytes_to_skip -= std::min(write_size, state.bytes_to_skip);
    state.bytes_written += write_size;
}

size_t read_bytes(void *bytes, size_t count, const byte_buffer auto &buffer, size_t &bytes_read, size_t &bytes_to_skip) {
    assert(bytes_read <= buffer.size());

    const size_t bytes_remaining = buffer.size() - bytes_read;
    const size_t bytes_requested = count - std::min(count, bytes_to_skip);
    const size_t read_size = std::min(bytes_requested, bytes_remaining);
    const std::byte *source = buffer.data() + bytes_to_skip + bytes_read;
    std::byte *destination = reinterpret_cast<std::byte *>(bytes) + bytes_to_skip;
    std::memcpy(destination, source, read_size);

    bytes_to_skip -= std::min(read_size, bytes_to_skip);
    bytes_read += read_size;

    return read_size;
}

template <trivially_serialisable T>
struct serialiser<T> {
    using types = std::tuple<T>;

    template <byte_buffer R>
    static void serialise(const T &value, R &buffer, serialise_state &state) {
        serialise_bytes(reinterpret_cast<const std::byte *>(&value), sizeof(value), buffer, state);
    }
};

template <std::convertible_to<std::string_view> T>
struct serialiser<T> {
    using types = std::tuple<T>;
    using size_type = uint16_t;

    template <byte_buffer R>
    static void serialise(const std::string_view &string, R &buffer, serialise_state &state) {
        const size_t string_size = string.size();

        if (string_size > std::numeric_limits<size_type>::max()) {
            throw std::runtime_error("String too large for size type");
        }

        serialiser<size_type>::serialise(static_cast<size_type>(string_size), buffer, state);
        serialise_bytes(reinterpret_cast<const std::byte *>(string.data()), string_size, buffer, state);
    }
};

template <size_t N = 0, size_t Offset = 0, explicitly_serialisable T>
void serialise_class(const T &object, byte_buffer auto &&buffer, serialise_state &state) {
    const auto &value = get_member<N>(object);
    serialiser<nth_member<T, N>>::serialise(value, buffer, state);

    // TODO: Use the dispatch trick here instead of recursion.
    if constexpr (N + 1 < member_count<T>) {
        serialise_class<N + 1>(object, buffer, state);
    }
}

[[nodiscard]] size_t serialise(const explicitly_serialisable auto &object, byte_buffer auto &&buffer, size_t bytes_written = 0) {
    serialise_state state{ bytes_written };
    serialise_class(object, buffer, state);
    return state.bytes_written + bytes_written;
}

template <trivially_serialisable T>
[[nodiscard]] size_t serialise(const T &object, byte_buffer auto &&buffer, size_t bytes_written = 0) {
    serialise_state state{ bytes_written };
    serialiser<T>::serialise(object, buffer, state);
    return state.bytes_written + bytes_written;
}

template <size_t N = 0, string_serialisable T>
void deserialise_inner(const byte_buffer auto &buffer, deserialise_state<T> &state = {}) {
    using size_type = uint16_t;

    auto &stack = get_stack<N>(state);
    const size_t size_bytes_read = read_bytes(&stack.string_size, sizeof(stack.string_size), buffer, state.bytes_read, state.bytes_to_skip);

    assert(size_bytes_read <= sizeof(size_type));

    if (size_bytes_read != sizeof(size_type)) {
        return;
    }

    std::string &string = get_member<N>(state);
    string.resize(stack.string_size);

    read_bytes(string.data(), stack.string_size, buffer, state.bytes_read, state.bytes_to_skip);
}

template <size_t N = 0, trivially_serialisable T>
void deserialise_inner(const byte_buffer auto &buffer, deserialise_state<T> &state) {
    auto &member = get_member<N>(state);
    read_bytes(&member, sizeof(member), buffer, state.bytes_read, state.bytes_to_skip);
}

template <size_t N = 0, serialisable T>
void deserialise_outer(const byte_buffer auto &buffer, deserialise_state<T> &state) {
    deserialise_inner<N>(buffer, state);

    // TODO: Use the dispatch trick here instead of recursion.
    if constexpr (N + 1 < state.member_count) {
        deserialise_outer<N + 1>(buffer, state);
    }
}

template <serialisable T>
void deserialise(const byte_buffer auto &buffer, deserialise_state<T> &state) {
    deserialise_outer(buffer, state);
}

template <serialisable T>
[[nodiscard]] deserialise_state<T> deserialise(const byte_buffer auto &buffer) {
    deserialise_state<T> state;
    deserialise(buffer, state);
    return state;
}