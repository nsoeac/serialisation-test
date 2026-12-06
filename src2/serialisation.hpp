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

template <serialisable T, typename Types>
struct deserialise_stack_base;

template <serialisable T, typename... Types>
struct deserialise_stack_base<T, std::tuple<Types...>> : deserialise_stack_element<Types...> {};

template <serialisable T>
struct deserialise_stack : deserialise_stack_base<T, typename serialiser<T>::types> {};

template <serialisable T>
    requires std::is_standard_layout_v<deserialise_stack<T>>
struct deserialise_state {
    T value;
    deserialise_stack<T> stack;

    size_t bytes_to_skip;
    size_t bytes_read = 0;

    deserialise_state(size_t bytes_to_skip) noexcept : bytes_to_skip{ bytes_to_skip } {}
};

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

template <size_t Type_Index = 0, size_t Offset = 0, explicitly_serialisable T>
void serialise_class(const T &object, byte_buffer auto &&buffer, serialise_state &state) {
    using types = typename serialiser<T>::types;
    using type = std::tuple_element_t<Type_Index, types>;
    using type_serialiser = serialiser<type>;

    const type &value = *reinterpret_cast<const type *>(reinterpret_cast<const std::byte *>(&object) + Offset);
    type_serialiser::serialise(value, buffer, state);

    // TODO: Use the dispatch trick here instead of recursion.
    if constexpr (Type_Index + 1 < std::tuple_size_v<types>) {
        using next_type = std::tuple_element_t<Type_Index + 1, types>;
        static constexpr size_t next_offset = align<type, next_type>(Offset);
        serialise_class<Type_Index + 1, next_offset>(object, buffer, state);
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

// TODO: Move this elsewhere.
using string_size_type = uint16_t;

template <string_serialisable T>
size_t deserialise_string_size(deserialise_stack_element<T> &string_size, auto &state, const byte_buffer auto &buffer) {
    const size_t read_size = sizeof(string_size_type) - std::min(sizeof(string_size_type), state.bytes_to_skip);
    const std::byte *source = buffer.data() + state.bytes_to_skip;
    std::byte *destination = reinterpret_cast<std::byte *>(&string_size);
    std::memcpy(destination, source, read_size);

    state.bytes_to_skip -= std::min(read_size, state.bytes_to_skip);
    state.bytes_read += read_size;

    return read_size;
}

template <size_t Type_Index = 0, size_t Offset = 0, size_t Stack_Offset = 0, string_serialisable T>
void deserialise(const byte_buffer auto &buffer, deserialise_state<T> &state = {}) {
    using types = typename serialiser<T>::types;
    using type = std::tuple_element_t<Type_Index, types>;
    using stack_element = deserialise_stack_element<type>;

    // TODO: Working this out can be done in deserialise_state<T> with reference to Type_Index.
    stack_element &stack = *reinterpret_cast<stack_element *>(reinterpret_cast<std::byte *>(&state.stack) + Stack_Offset);
    const size_t size_bytes_read = deserialise_string_size(stack, state, buffer);

    assert(size_bytes_read <= sizeof(string_size_type));

    if (size_bytes_read != sizeof(string_size_type)) {
        return;
    }

    std::string &string = *reinterpret_cast<std::string *>(reinterpret_cast<std::byte *>(&state.value) + Offset);
    string.resize(stack.string_size);

    const size_t read_size = stack.string_size - std::min(static_cast<size_t>(stack.string_size), state.bytes_to_skip);
    const std::byte *source = buffer.data() + sizeof(string_size_type) + state.bytes_to_skip;
    std::byte *destination = reinterpret_cast<std::byte *>(string.data()) + state.bytes_to_skip;
    std::memcpy(destination, source, read_size);

    state.bytes_to_skip -= std::min(read_size, state.bytes_to_skip);
    state.bytes_read += read_size;

    // TODO: Use the dispatch trick here instead of recursion.
    if constexpr (Type_Index + 1 < std::tuple_size_v<types>) {
        using next_type = std::tuple_element_t<Type_Index + 1, types>;
        using next_stack_element = deserialise_stack_element<next_type>;
        static constexpr size_t next_offset = align<type, next_type>(Offset);
        static constexpr size_t next_stack_offset = align<stack_element, next_stack_element>(Stack_Offset);
        deserialise<Type_Index + 1, next_offset, next_stack_offset>(buffer, state);
    }
}

template <size_t Type_Index = 0, size_t Offset = 0, size_t Stack_Offset = 0, trivially_serialisable T>
void deserialise(const byte_buffer auto &buffer, deserialise_state<T> &state) {
    using types = typename serialiser<T>::types;
    using type = std::tuple_element_t<Type_Index, types>;
    using type_serialiser = serialiser<type>;
    using stack_element = deserialise_stack_element<type>;

    const size_t read_size = sizeof(T) - std::min(sizeof(T), state.bytes_to_skip);
    const std::byte *source = buffer.data() + state.bytes_to_skip;
    std::byte *destination = reinterpret_cast<std::byte *>(&state.value) + Offset;
    std::memcpy(destination, source, read_size);

    state.bytes_to_skip -= std::min(read_size, state.bytes_to_skip);
    state.bytes_read += read_size;

    // TODO: Use the dispatch trick here instead of recursion.
    if constexpr (Type_Index + 1 < std::tuple_size_v<types>) {
        using next_type = std::tuple_element_t<Type_Index + 1, types>;
        using next_stack_element = deserialise_stack_element<next_type>;
        static constexpr size_t next_offset = align<type, next_type>(Offset);
        static constexpr size_t next_stack_offset = align<stack_element, next_stack_element>(Stack_Offset);
        deserialise<Type_Index + 1, next_offset, next_stack_offset>(buffer, state);
    }
}

template <trivially_serialisable T>
[[nodiscard]] deserialise_state<T> deserialise(const byte_buffer auto &buffer, size_t bytes_read = 0) {
    deserialise_state<T> state{ bytes_read };
    deserialise(buffer, state);
    return state;
}