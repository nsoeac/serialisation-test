#pragma once

#include <stdexcept>
#include <cassert>
#include <vector>
#include <array>
#include <variant>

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

template <typename T, typename U>
using const_if_const = std::conditional_t<std::is_const_v<T>, std::add_const_t<U>, U>;

// TODO: Making everything generic on this will cause bloat.
template <typename R>
concept byte_buffer = requires {
    std::ranges::contiguous_range<R>;
    std::ranges::sized_range<R>;
    std::same_as<std::ranges::range_value_t<R>, std::byte>;
};

template <typename T, typename U = std::remove_cvref_t<T>>
concept trivially_serialisable = std::disjunction_v<
    std::is_arithmetic<U>,
    std::conjunction<std::is_array<U>, std::is_arithmetic<std::remove_all_extents_t<U>>>,
    std::is_enum<U>>;

template <typename T>
struct serialiser;

struct serialise_state {
    size_t bytes_to_skip;
    size_t bytes_read = 0;

    serialise_state(size_t bytes_to_skip = 0) noexcept : bytes_to_skip{ bytes_to_skip } {}
};

template <typename T>
concept implicitly_serialisable = requires(const T object, std::vector<std::byte> buffer, serialise_state state) {
    { serialiser<T>::serialise(object, buffer, state) } -> std::same_as<void>;
};

template <typename T>
using members = typename serialiser<T>::types;

template <typename T>
constexpr size_t member_count = std::tuple_size_v<members<T>>;

template <typename T>
concept string_serialisable = std::convertible_to<T, std::string_view>;

template <typename T>
struct vector_serialisable : std::bool_constant<false> {};

template <typename T>
struct vector_serialisable<std::vector<T>> : std::bool_constant<true> {};

struct copy_op_tag {};

template <size_t Offset, size_t Size>
struct copy_op : copy_op_tag {
    static constexpr size_t offset = Offset;
    static constexpr size_t size = Size;
};

template <size_t Offset>
struct copy_string_op {
    static constexpr size_t offset = Offset;
};

template <typename R>
concept string = requires {
    std::ranges::contiguous_range<R>;
    std::ranges::sized_range<R>;
    std::same_as<std::ranges::range_value_t<R>, char>;
};

template <typename T, size_t Offset>
using op = std::conditional_t<
    string<T>,
    copy_string_op<Offset>,
    copy_op<Offset, sizeof(T)>>;

struct new_copy_op {
    size_t offset{};
    size_t size{};
};

struct new_copy_string_op {
    size_t offset{};
};

using new_op = std::variant<new_copy_op, new_copy_string_op>;

template <typename... Ts>
struct overloads : Ts... {
    using Ts::operator()...;
};

consteval size_t align(size_t n, size_t m) {
    return ((n / m) + ((n % m) != 0)) * m;
}

template <typename T, typename U>
consteval size_t align(size_t offset) {
    size_t t_end = offset + sizeof(T);
    size_t next_t_start = align(t_end, std::alignment_of_v<T>);
    size_t u_start = align(next_t_start, std::alignment_of_v<U>);
    return u_start;
}

template <typename... Ts>
consteval std::vector<new_op> make_new_ops_inner(std::tuple<Ts...>) {
    auto get_aligned_inner = [](size_t n, size_t m) constexpr {
        return ((n / m) + ((n % m) != 0)) * m;
    };

    auto get_aligned = [=]<typename T, typename U>(size_t offset) constexpr {
        size_t t_end = offset + sizeof(T);
        size_t next_t_start = get_aligned_inner(t_end, std::alignment_of_v<T>);
        size_t u_start = get_aligned_inner(next_t_start, std::alignment_of_v<U>);
        return u_start;
    };

    using Tuple = std::tuple<Ts...>;
    std::vector<new_op> new_ops;
    size_t offset = 0;

    // Base case.

    {
        using type = std::tuple_element_t<0, Tuple>;
        if constexpr (std::convertible_to<type, std::string_view>) {
            new_ops.push_back(new_copy_string_op{ offset });
        } else {
            static_assert(trivially_serialisable<type>);
            new_ops.push_back(new_copy_op{ offset, sizeof(type) });
        }
    }

    auto for_each_subsequent_case = [&]<size_t I>() constexpr {
        constexpr size_t i = I + 1;
        using curr = std::tuple_element_t<i, Tuple>;
        using prev = std::tuple_element_t<i - 1, Tuple>;

        offset = get_aligned.template operator()<prev, curr>(offset);

        if constexpr (std::convertible_to<curr, std::string_view>) {
            new_ops.push_back(new_copy_string_op{ offset });
        } else {
            static_assert(trivially_serialisable<curr>);
            auto handlers = overloads{
                [&](new_copy_op prev_op) {
                    if (prev_op.offset + prev_op.size == offset) {
                        new_ops.pop_back();
                        prev_op.size += sizeof(curr);
                        new_ops.push_back(prev_op);
                    } else {
                        new_ops.push_back(new_copy_op{ offset, sizeof(curr) });
                    }
                },
                [&](new_copy_string_op) {
                    new_ops.push_back(new_copy_op{ offset, sizeof(curr) });
                },
            };

            std::visit(handlers, new_ops.back());
        }
    };

    if constexpr (sizeof...(Ts) > 1) {
        [&]<size_t... Is>(std::index_sequence<Is...>) constexpr {
            (for_each_subsequent_case.template operator()<Is>(), ...);
        }(std::make_index_sequence<sizeof...(Ts) - 1>{});
    }

    return new_ops;
}

template <typename... Ts>
consteval size_t get_new_ops_count(std::tuple<Ts...>) {
    return make_new_ops_inner(std::tuple<Ts...>{}).size();
}

template <typename... Ts>
consteval auto make_new_ops(std::tuple<Ts...>) {
    constexpr size_t size = get_new_ops_count(std::tuple<Ts...>{});
    auto new_ops = make_new_ops_inner(std::tuple<Ts...>{});
    return [&]<size_t... Is>(std::index_sequence<Is...>) {
        return std::array<new_op, size>{ new_ops[Is]... };
    }(std::make_index_sequence<size>{});
}

template <typename Tuple>
struct ops;

template <typename T, typename... Ts>
struct append_to_tuple;

template <typename T, typename... Ts>
struct append_to_tuple<T, std::tuple<Ts...>> {
    using type = std::tuple<Ts..., T>;
};

template <size_t N, typename T, size_t I = 0>
consteval size_t nth_offset(size_t offset = 0) {
    if constexpr (I == N) {
        return offset;
    } else {
        using current = std::tuple_element_t<I, T>;
        using next = std::tuple_element_t<I + 1, T>;
        size_t next_offset = align<current, next>(offset);
        return nth_offset<N, T, I + 1>(next_offset);
    }
}

template <typename T, size_t I = 0, typename Result = std::monostate>
consteval auto make_ops() {
    if constexpr (I == std::tuple_size_v<T>) {
        return Result{};
    } else {
        using current_op = op<std::tuple_element_t<I, T>, nth_offset<I, T>()>;
        if constexpr (I == 0) {
            using result = std::tuple<current_op>;
            return make_ops<T, I + 1, result>();
        } else {
            using result = typename append_to_tuple<current_op, Result>::type;
            return make_ops<T, I + 1, result>();
        }
    }
}

template <typename... Types>
struct ops<std::tuple<Types...>> {
    using type = decltype(make_ops<std::tuple<Types...>>());
};

template <typename T, typename U>
consteval bool can_combine() {
    if constexpr (std::derived_from<T, copy_op_tag> && std::derived_from<U, copy_op_tag>) {
        return T::offset + T::size == U::offset;
    } else {
        return false;
    }
}

template <typename T, typename U>
consteval auto combine() {
    static_assert(can_combine<T, U>());
    return copy_op<T::offset, T::size + U::size>{};
}

template <typename T, size_t... Is>
consteval auto indexed_tuple(std::index_sequence<Is...>) {
    return std::tuple<std::tuple_element_t<Is, T>...>{};
}

template <typename T>
using tuple_pop_back = decltype(indexed_tuple<T>(std::make_index_sequence<std::tuple_size_v<T> - 1>{}));

template <typename T>
using tuple_back = std::tuple_element_t<std::tuple_size_v<T> - 1, T>;

template <typename T, typename U>
using tuple_replace_back = std::conditional_t<std::tuple_size_v<T> == 1, std::tuple<U>, typename append_to_tuple<U, tuple_pop_back<T>>::type>;

template <typename Previous, typename Current, typename Result>
consteval auto optimise_inner_result() {
    if constexpr (can_combine<Previous, Current>()) {
        using combined = decltype(combine<Previous, Current>());
        using result = tuple_replace_back<Result, combined>;
        return result{};
    } else {
        using result = typename append_to_tuple<Current, Result>::type;
        return result{};
    }
}

template <typename Ops, size_t I = 0, typename R>
consteval auto optimise_inner() {
    using previous = tuple_back<R>;
    using current = std::tuple_element_t<I, Ops>;
    using result = decltype(optimise_inner_result<previous, current, R>());
    if constexpr (I + 1 != std::tuple_size_v<Ops>) {
        return optimise_inner<Ops, I + 1, result>();
    } else {
        return result{};
    }
}

template <typename Ops>
consteval auto optimise() {
    static_assert(std::tuple_size_v<Ops> == 3);
    return optimise_inner<Ops, 1, std::tuple<std::tuple_element_t<0, Ops>>>();
}

template <typename T, typename U = std::remove_cvref_t<T>>
concept explicitly_serialisable
    = string_serialisable<T>
    || vector_serialisable<T>::value
    || (!trivially_serialisable<U>
        && !implicitly_serialisable<U>
        && requires { typename serialiser<U>::types; }
        && default_constructible_from_tuple<U, typename serialiser<U>::types>::value);

template <typename T>
concept serialisable = trivially_serialisable<T> || explicitly_serialisable<T>;

template <typename T>
struct deserialise_stack_element {};

template <trivially_serialisable T>
struct deserialise_stack_element<T> {};

template <string_serialisable T>
struct deserialise_stack_element<T> {
    uint16_t string_size;
};

template <typename Tuple>
struct deserialise_stack_base;

// deserialise_stack is checked for standard layout in deserialise_state.
// The (mandatory) empty base optimisation allows for the stack to have a well-defined layout if the stack elements are subclasses.
// The second level of inheritance is just to make the declaration of the stack in deserialise_state nicer.
template <typename... Types>
struct deserialise_stack_base<std::tuple<Types...>> : deserialise_stack_element<Types>... {};

template <serialisable T>
struct deserialise_stack : deserialise_stack_base<members<T>> {};

template <serialisable T>
    requires std::is_standard_layout_v<deserialise_stack<T>>
struct deserialise_state {
    T value;
    deserialise_stack<T> stack;
    size_t bytes_to_skip = 0;
    size_t bytes_read = 0;
};

template <typename T, size_t N>
using nth_member = std::tuple_element_t<N, members<T>>;

template <serialisable T, size_t N, size_t I = 0>
consteval size_t member_offset(size_t offset = 0) {
    if constexpr (I == N) {
        return offset;
    } else {
        return member_offset<T, N, I + 1>(align<nth_member<T, I>, nth_member<T, I + 1>>(offset));
    }
}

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

template <typename T, size_t N>
using nth_stack_element = deserialise_stack_element<nth_member<T, N>>;

template <serialisable T, size_t N, size_t I = 0>
consteval size_t stack_offset(size_t offset = 0) {
    if constexpr (I == N) {
        return offset;
    } else {
        return stack_offset<T, N, I + 1>(align<nth_stack_element<T, I>, nth_stack_element<T, I + 1>>(offset));
    }
}

template <size_t N, typename T>
auto &get_stack(deserialise_state<T> &state) {
    static constexpr size_t offset = stack_offset<T, N>();
    auto &stack = *reinterpret_cast<nth_stack_element<T, N> *>(reinterpret_cast<std::byte *>(&state.stack) + offset);
    return stack;
}

size_t get_read_size_and_update_state(const byte_buffer auto &buffer, auto &state, size_t count) {
    assert(state.bytes_read <= buffer.size());
    const size_t bytes_remaining = buffer.size() - state.bytes_read;
    const size_t bytes_requested = count - std::min(count, state.bytes_to_skip);
    const size_t read_size = std::min(bytes_requested, bytes_remaining);
    state.bytes_to_skip -= std::min(read_size, state.bytes_to_skip);
    state.bytes_read += read_size;
    return read_size;
}

void serialise_bytes(const void *bytes, size_t count, byte_buffer auto &buffer, serialise_state &state) {
    const std::byte *source = reinterpret_cast<const std::byte *>(bytes) + state.bytes_to_skip;
    std::byte *destination = buffer.data() + state.bytes_read + state.bytes_to_skip;
    const size_t read_size = get_read_size_and_update_state(buffer, state, count);
    std::memcpy(destination, source, read_size);
}

size_t read_bytes(void *bytes, size_t count, const byte_buffer auto &buffer, auto &state) {
    const std::byte *source = buffer.data() + state.bytes_to_skip + state.bytes_read;
    std::byte *destination = reinterpret_cast<std::byte *>(bytes) + state.bytes_to_skip;
    const size_t read_size = get_read_size_and_update_state(buffer, state, count);
    std::memcpy(destination, source, read_size);
    return read_size;
}

template <trivially_serialisable T>
struct serialiser<T> {
    using types = std::tuple<T>;

    template <byte_buffer R>
    static void serialise(const T &value, R &buffer, serialise_state &state) {
        serialise_bytes(&value, sizeof(value), buffer, state);
    }
};

template <string_serialisable T>
struct serialiser<T> {
    using types = std::tuple<T>;
    using size_type = uint16_t;

    static void serialise(const T &string, byte_buffer auto &buffer, serialise_state &state) {
        const size_t string_size = string.size();

        if (string_size > std::numeric_limits<size_type>::max()) {
            throw std::runtime_error("String too large for size type");
        }

        serialiser<size_type>::serialise(static_cast<size_type>(string_size), buffer, state);
        serialise_bytes(string.data(), string_size, buffer, state);
    }
};

template <serialisable T>
struct serialiser<std::vector<T>> {
    using types = std::tuple<std::vector<T>>;

    static void serialise(const std::vector<T> &object, byte_buffer auto &buffer, serialise_state &state) {
        for (const T &subobject : object) {
            serialiser<T>::serialise(subobject, buffer, state);
        }
    }
};

template <size_t N = 0, typename T>
void serialise_object_inner(const T &object, byte_buffer auto &buffer, serialise_state &state) {
    const auto &value = get_member<N>(object);
    serialiser<nth_member<T, N>>::serialise(value, buffer, state);

    // TODO: Use the dispatch trick here instead of recursion.
    if constexpr (N + 1 < member_count<T>) {
        serialise_object_inner<N + 1>(object, buffer, state);
    }
}

template <typename T>
void serialise_object(const T &object, byte_buffer auto &buffer, serialise_state &state) {
    serialise_object_inner(object, buffer, state);
}

template <serialisable T>
void serialise(T &&object, byte_buffer auto &&buffer, serialise_state &state) {
    state.bytes_to_skip = state.bytes_read;
    state.bytes_read = 0;
    if constexpr (explicitly_serialisable<T>) {
        serialise_object(object, buffer, state);
    } else {
        serialiser<T>::serialise(object, buffer, state);
    }
}

template <serialisable T>
[[nodiscard]] serialise_state serialise(T &&object, byte_buffer auto &&buffer) {
    serialise_state state;
    serialise(object, buffer, state);
    return state;
}

template <size_t N = 0, serialisable T, trivially_serialisable U>
void deserialise_value(const byte_buffer auto &buffer, deserialise_state<T> &state, U &member) {
    read_bytes(&member, sizeof(member), buffer, state);
}

template <size_t N = 0, serialisable T, string_serialisable U>
void deserialise_value(const byte_buffer auto &buffer, deserialise_state<T> &state, U &string) {
    using size_type = uint16_t;

    auto &stack = get_stack<N>(state);
    const size_t size_bytes_read = read_bytes(&stack.string_size, sizeof(stack.string_size), buffer, state);

    assert(size_bytes_read <= sizeof(size_type));

    if (size_bytes_read != sizeof(size_type)) {
        return;
    }

    string.resize(stack.string_size);

    read_bytes(string.data(), stack.string_size, buffer, state);
}

template <size_t N = 0, serialisable T>
    requires string_serialisable<nth_member<T, N>>
void deserialise_inner(const byte_buffer auto &buffer, deserialise_state<T> &state) {
    std::string &string = get_member<N>(state);
    deserialise_value<N>(buffer, state, string);
}

template <size_t N = 0, serialisable T>
    requires trivially_serialisable<nth_member<T, N>>
void deserialise_inner(const byte_buffer auto &buffer, deserialise_state<T> &state) {
    auto &member = get_member<N>(state);
    deserialise_value<N>(buffer, state, member);
}

template <size_t N = 0, serialisable T>
    requires vector_serialisable<nth_member<T, N>>::value
void deserialise_inner(const byte_buffer auto &buffer, deserialise_state<T> &state) {
    using value_type = typename nth_member<T, N>::value_type;
    std::vector<value_type> &vector = get_member<N>(state);
    for (size_t i = 0; state.bytes_read < buffer.size(); ++i) {
        if (i < vector.size()) {
            deserialise_value<N>(buffer, state, vector[i]);
        } else {
            assert(i == vector.size());
            vector.emplace_back();
            deserialise_value<N>(buffer, state, vector.back());
        }
    }
}

template <size_t N = 0, serialisable T>
void deserialise_outer(const byte_buffer auto &buffer, deserialise_state<T> &state) {
    deserialise_inner<N>(buffer, state);

    // TODO: Use the dispatch trick here instead of recursion.
    if constexpr (N + 1 < member_count<T>) {
        deserialise_outer<N + 1>(buffer, state);
    }
}

template <serialisable T>
void deserialise(byte_buffer auto &&buffer, deserialise_state<T> &state) {
    deserialise_outer(buffer, state);
}

template <serialisable T>
[[nodiscard]] deserialise_state<T> deserialise(byte_buffer auto &&buffer) {
    deserialise_state<T> state;
    deserialise(buffer, state);
    return state;
}