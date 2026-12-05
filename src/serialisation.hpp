#pragma once

#include <format>
#include <span>

#if defined(SERIALISATION_TEST_STANDALONE)
#include <iostream>
#endif

namespace serialisation {

#if defined(SERIALISATION_TEST_STANDALONE)
template <typename... Ts>
void print(const std::format_string<Ts...> &format_string, Ts &&...arguments) {
    std::cout << std::format(format_string, std::forward<Ts>(arguments)...) << std::endl;
}
#endif

template <typename E, typename... Ts>
    requires std::derived_from<E, std::exception>
[[noreturn]] void throw_exception(const std::format_string<Ts...> &format_string, Ts &&...arguments) {
    throw E(std::format(format_string, std::forward<Ts>(arguments)...));
}

#pragma region Tuple

template <typename T, typename... Ts>
consteval auto tuple_append(std::tuple<Ts...>, T) {
    return std::tuple_cat(std::tuple<Ts...>{}, std::tuple<T>{});
}

template <typename T, typename... Ts>
consteval auto tuple_swap_front(std::tuple<T, Ts...>, auto new_first_element) {
    return std::tuple<decltype(new_first_element), Ts...>{};
}

template <typename T, typename... Ts>
consteval auto tuple_prepend(std::tuple<T, Ts...>, auto new_first_element) {
    return std::tuple<decltype(new_first_element), T, Ts...>{};
}

#pragma endregion

template <typename Type, size_t Offset>
struct Field {
    using type = Type;
    static constexpr size_t offset = Offset;
};

template <typename T>
struct Serialisation {
    static constexpr bool serialisable = false;
};

template <typename T>
concept Innately_Serialisable = std::is_integral_v<T> || std::is_enum_v<T>;

template <typename T>
concept Explicitly_Serialisable = Serialisation<T>::serialisable;

template <typename T>
concept Serialisable = Innately_Serialisable<T> || Explicitly_Serialisable<T>;

enum class Tag {
    Memcpy,
    Copy_String,
    Copy_String_View,
    Vector_Of,
};

template <Tag Op_Tag, size_t Source_Offset>
struct Op_Base {
    static constexpr Tag tag = Op_Tag;
    static constexpr size_t source_offset = Source_Offset;
};

template <size_t Source_Offset, size_t Byte_Count>
struct Memcpy : Op_Base<Tag::Memcpy, Source_Offset> {
    static constexpr size_t byte_count = Byte_Count;
};

template <Tag Type_Tag, size_t Source_Offset>
    requires(Type_Tag == Tag::Copy_String || Type_Tag == Tag::Copy_String_View)
struct Copy_String : Op_Base<Type_Tag, Source_Offset> {};

template <size_t Source_Offset, typename Value_Type>
struct Vector_Of : Op_Base<Tag::Vector_Of, Source_Offset> {
    using value_type = Value_Type;
    static_assert(Serialisable<value_type>);
};

template <typename Field_Type, size_t Offset>
struct Operation;

template <typename Field_Type, size_t Offset>
    requires std::is_integral_v<Field_Type> || std::is_enum_v<Field_Type>
struct Operation<Field_Type, Offset> : Memcpy<Offset, sizeof(Field_Type)> {};

template <size_t Offset>
struct Operation<std::string, Offset> : Copy_String<Tag::Copy_String, Offset> {};

template <size_t Offset>
struct Operation<std::string_view, Offset> : Copy_String<Tag::Copy_String_View, Offset> {};

template <typename Field_Type, size_t Offset>
    requires(std::ranges::contiguous_range<Field_Type> && !(std::same_as<Field_Type, std::string> || std::same_as<Field_Type, std::string_view>))
struct Operation<Field_Type, Offset> : Vector_Of<Offset, typename Field_Type::value_type> {};

template <typename Fields>
struct Operations;

template <typename... Fields>
struct Operations<std::tuple<Fields...>> {
private:
    template <typename Field>
    using operation_type = Operation<typename Field::type, Field::offset>;
public:
    using type = std::tuple<operation_type<Fields>...>;
};

template <size_t Left_Offset, size_t Left_Size, size_t Right_Offset, size_t Right_Size>
consteval auto concatenate(Memcpy<Left_Offset, Left_Size>, Memcpy<Right_Offset, Right_Size>) {
    return Memcpy<Left_Offset, Left_Size + Right_Size>{};
}

template <size_t Left_Offset, size_t Left_Size, size_t Right_Offset, size_t Right_Size>
consteval bool can_concatenate(Memcpy<Left_Offset, Left_Size>, Memcpy<Right_Offset, Right_Size>) {
    return Right_Offset == Left_Offset + Left_Size;
}

template <typename Op, typename... Ops>
consteval auto optimise_inner(auto stack, std::tuple<Op, Ops...> input_ops) {
    using top = std::tuple_element_t<std::tuple_size_v<decltype(stack)> - 1, decltype(stack)>;
    auto remaining_ops = std::tuple<Ops...>{};
    // This check strips the std::monostate element which was added to keep this function as one function.
    if constexpr (std::tuple_size_v<decltype(input_ops)> != 1) {
        if constexpr (top::tag == Tag::Memcpy && Op::tag == Tag::Memcpy) {
            if constexpr (can_concatenate(top{}, Op{})) {
                auto updated_top = concatenate(top{}, Op{});
                auto updated_stack = tuple_swap_front(stack, updated_top);
                return optimise_inner(updated_stack, remaining_ops);
            } else {
                auto updated_stack = tuple_append(stack, Op{});
                return optimise_inner(updated_stack, remaining_ops);
            }
        } else {
            auto updated_stack = tuple_append(stack, Op{});
            return optimise_inner(updated_stack, remaining_ops);
        }
    } else {
        return stack;
    }
}

template <typename Op, typename... Ops>
consteval auto optimise(std::tuple<Op, Ops...>) {
    // Base case creates a stack of 1 op and passes it into the inner function.
    auto stack = std::tuple<Op>{};
    auto remaining_input_ops = std::tuple_cat(std::tuple<Ops...>{}, std::tuple<std::monostate>{});
    return optimise_inner(stack, remaining_input_ops);
}

template <typename T>
using ops_for = Serialisation<std::remove_cvref_t<T>>::ops;

template <typename T, size_t N>
using op_for = std::tuple_element_t<N, ops_for<T>>;

template <typename T>
constexpr size_t op_count = std::tuple_size_v<ops_for<T>>;

template <typename T>
    requires(std::is_trivially_copyable_v<T> && !std::same_as<T, std::string_view>)
struct Serialisation<T> {
    static constexpr bool serialisable = true;
private:
    using fields = std::tuple<Field<T, 0>>;
public:
    using ops = std::tuple<Memcpy<0, sizeof(T)>>;
};

template <typename T>
    requires std::same_as<T, std::string> || std::same_as<T, std::string_view>
struct Serialisation<T> {
    static constexpr bool serialisable = true;
private:
    using fields = std::tuple<Field<T, 0>>;
    using unoptimised_ops = Operations<fields>::type;
public:
    using ops = decltype(optimise(unoptimised_ops{}));
};

template <typename R>
concept Range = std::ranges::contiguous_range<R> && std::ranges::sized_range<R> && std::same_as<std::ranges::range_value_t<R>, std::byte>;

template <typename T, Range R>
struct Deserialise_State;

// At most, we'll store a string length and a counter for the next index of a Vector_Of op.
// TODO: Structures that nest more deeply will need a bigger stack. This supports strings within a std::vector.
struct Deserialise_Stack {
private:
    std::byte buffer[sizeof(size_t) + sizeof(uint16_t)];
    size_t size = 0;
public:
    Deserialise_Stack() = default;

    Deserialise_Stack(const Deserialise_Stack &other) {
        std::memcpy(buffer, other.buffer, sizeof(buffer));
        size = other.size;
    }

    Deserialise_Stack &operator=(const Deserialise_Stack &other) {
        std::memcpy(buffer, other.buffer, sizeof(buffer));
        size = other.size;
        return *this;
    }

    Deserialise_Stack *operator&() = delete; // To catch old usages when this was just an array in a struct.

    template <typename T>
        requires std::same_as<T, size_t> || std::same_as<T, uint16_t>
    void push(const T &value) {
        const size_t new_size = size + sizeof(value);
        if (new_size > sizeof(buffer)) {
            throw_exception<std::runtime_error>("Out of deserialisation stack space; attempted to push {}-byte value to a {}-byte stack (maximum is {})", sizeof(T), size, sizeof(buffer));
        }

        std::byte *destination = buffer + size;
        std::memcpy(destination, &value, sizeof(value));
        size = new_size;
    }

    template <typename T>
    [[nodiscard]] T peek() const {
        if (sizeof(T) > size) {
            throw_exception<std::runtime_error>("Not enough on stack to peek {}-byte value - {} bytes are available", sizeof(T), size);
        }

        const std::byte *source = buffer + size - sizeof(T);
        T result;
        std::memcpy(&result, source, sizeof(T));
        return result;
    }

    template <typename T>
    [[nodiscard]] T *pointer_to() {
        if (sizeof(T) > size) {
            throw_exception<std::runtime_error>("Not enough on stack to peek {}-byte value - {} bytes are available", sizeof(T), size);
        }

        std::byte *source = buffer + size - sizeof(T);
        return reinterpret_cast<T *>(source);
    }

    template <typename T>
    void pop() {
        if (sizeof(T) > size) {
            throw_exception<std::runtime_error>("Not enough on stack to pop {}-byte value - {} bytes are available", sizeof(T), size);
        }

        size -= sizeof(T);
    }
};

template <typename T>
struct Deserialise_Result {
private:
#if defined(_MSC_VER)
    friend Deserialise_State;
#else
    template <typename U, Range R>
    friend struct Deserialise_State;
#endif

    T value{};
    size_t bytes_read = 0;
    bool can_complete_ = false;
    Deserialise_Stack stack;
public:
    Deserialise_Result() = default;

    Deserialise_Result(T &&value, size_t bytes_read, Deserialise_Stack &stack, bool can_complete) :
        value{ std::move(value) },
        bytes_read{ bytes_read },
        can_complete_{ can_complete },
        stack{ stack } {}

    bool can_complete() const noexcept {
        return can_complete_;
    }

    T extract_value() {
        if (!can_complete_) {
            throw_exception<std::runtime_error>("Can't extract value for a deserialise result ({} bytes read) that can't complete - was everything deserialised?", bytes_read);
        }

        can_complete_ = false;
        return std::move(value);
    }
};

template <typename T, Range R>
struct Deserialise_State {
private:
    const R &buffer;
    decltype(std::ranges::cbegin(std::declval<R &>())) head;
    T value;
    size_t bytes_read;
    size_t bytes_to_skip;
    Deserialise_Stack stack;

    enum class Copy_Result {
        Skipped,
        None,
        Partial,
        Finished,
    };

    [[nodiscard]] Copy_Result copy_bytes(void *data, size_t byte_count) {
        if (bytes_to_skip < byte_count) {
            const size_t remaining = std::distance(head, buffer.end());
            const size_t requested = byte_count - bytes_to_skip;
            const size_t bytes_to_read = std::min(remaining, requested);

            if (bytes_to_read == 0) {
                return Copy_Result::None;
            }

            print("In addition to source offset, adding offset of {} to {}-byte read", bytes_to_skip, bytes_to_read);

            std::memcpy(reinterpret_cast<std::byte *>(data) + bytes_to_skip, std::to_address(head), bytes_to_read);

            std::advance(head, bytes_to_read);
            bytes_read += bytes_to_read;
            bytes_to_skip = 0;

            print("\t(bytes read is now {} and bytes to skip is now {})", bytes_read, bytes_to_skip);

            return remaining >= requested ? Copy_Result::Finished : Copy_Result::Partial;
        } else {
            print("Skipping {} bytes", byte_count);
            bytes_to_skip -= byte_count;
            return Copy_Result::Skipped;
        }
    }

    template <size_t Op_Number, typename T_, typename Op = op_for<T_, Op_Number>>
    [[nodiscard]] bool read(T_ &object) {
        if constexpr (Op::tag == Tag::Memcpy) {
            print("\tMemcpy {}", Op::byte_count);

            std::byte *destination = reinterpret_cast<std::byte *>(&object) + Op::source_offset;

            if (auto result = copy_bytes(destination, Op::byte_count); result == Copy_Result::Partial || result == Copy_Result::None) {
                return false;
            }
        } else if constexpr (Op::tag == Tag::Copy_String) {
            print("\tString");

            std::string &string = *reinterpret_cast<std::string *>(reinterpret_cast<std::byte *>(&object) + Op::source_offset);

            if (string.size() > std::numeric_limits<uint16_t>::max()) {
                throw std::runtime_error(std::format("String size is greater than limit {}", std::numeric_limits<uint16_t>::max()));
            }

            uint16_t string_size = static_cast<uint16_t>(string.size());

            if (bytes_to_skip >= sizeof(string_size)) {
                std::ignore = copy_bytes(&string_size, sizeof(uint16_t)); // Should read nothing.
            } else if (bytes_to_skip > 0) {
                uint16_t *string_size_on_stack = stack.pointer_to<uint16_t>();

                if (copy_bytes(string_size_on_stack, sizeof(uint16_t)) != Copy_Result::Finished) {
                    return false;
                }

                string_size = *string_size_on_stack;
            } else {
                auto result = copy_bytes(&string_size, sizeof(uint16_t));

                if (result == Copy_Result::Partial || result == Copy_Result::Finished) {
                    stack.push(string_size);
                } else {
                    return false;
                }
            }

            print("String size {} read", string_size);
            string.resize(string_size);

            if (auto result = copy_bytes(string.data(), string_size); result == Copy_Result::Partial || result == Copy_Result::None) {
                return false;
            } else if (result == Copy_Result::Finished) {
                stack.pop<uint16_t>(); // Remove string size.
            }

            // TODO: Apparently this is otherwise ambiguous on MSVC?
            serialisation::print("Deserialised string \"{}\" ({} bytes)", string, string_size);
        } else if constexpr (Op::tag == Tag::Vector_Of) {
            auto &vector = *reinterpret_cast<std::vector<typename Op::value_type> *>(reinterpret_cast<std::byte *>(&object) + Op::source_offset);
            for (size_t i = 0; std::distance(head, buffer.end()) > 0; ++i) {
                if (i < vector.size()) {
                    typename Op::value_type &subobject = vector[i];

                    if (!deserialise_inner<0>(subobject)) {
                        return false;
                    }
                } else {
                    typename Op::value_type subobject{};
                    bool result = deserialise_inner<0>(subobject);
                    vector.push_back(std::move(subobject));

                    if (!result) {
                        return false;
                    }
                }
            }
        } else if constexpr (Op::tag == Tag::Copy_String_View) {
            throw std::logic_error("Can't deserialise non-freestanding std::string_view");
        } else {
            throw_exception<std::logic_error>("Unrecognised deserialise op");
        }

        return true;
    }

    template <size_t Op_Number, typename T_>
    [[nodiscard]] bool deserialise_inner(T_ &object) {
        if (!read<Op_Number>(object)) {
            return false;
        }

        if constexpr (Op_Number + 1 == op_count<T_>) {
            return true;
        } else {
            return read<Op_Number + 1>(object);
        }
    }
public:
    Deserialise_State(const R &buffer, Deserialise_Result<T> &&previous_result) :
        buffer{ buffer },
        head{ buffer.begin() },
        value{ std::move(previous_result.value) },
        bytes_read{ previous_result.bytes_read },
        bytes_to_skip{ previous_result.bytes_read },
        stack{ previous_result.stack } {
    }

    [[nodiscard]] Deserialise_Result<T> deserialise() {
        print("Deserialising with state: bytes to skip {} bytes read {} and buffer size {}", bytes_to_skip, bytes_read, buffer.size());

        bool can_complete = deserialise_inner<0>(value);
        return { std::move(value), bytes_read, stack, can_complete };
    }
};

template <Range R>
struct Serialise_State;

struct Serialise_Result {
private:
#if defined(_MSC_VER)
    friend Serialise_State;
#else
    template <Range R>
    friend struct Serialise_State;
#endif

    size_t bytes_read_ = 0;
    bool complete_ = false;
public:
    Serialise_Result() = default;

    Serialise_Result(size_t bytes_read, bool finished) noexcept :
        bytes_read_{ bytes_read },
        complete_{ finished } {}

    bool complete() const noexcept {
        return complete_;
    }

    size_t bytes_read() const noexcept {
        if (!complete_) {
            throw_exception<std::runtime_error>("Can't extract value for a deserialise result ({} bytes read) that can't complete - was everything deserialised?", bytes_read_);
        }

        return bytes_read_;
    }
};

template <Range R>
struct Serialise_State {
private:
    R &buffer;
    std::ranges::iterator_t<R> head;
    size_t bytes_to_skip;
    size_t bytes_read;

    [[nodiscard]] bool copy_bytes(const void *data, size_t byte_count) {
        if (bytes_to_skip < byte_count) {
            const size_t remaining = std::distance(head, buffer.end());
            const size_t requested = byte_count - bytes_to_skip;
            const size_t bytes_to_read = std::min(requested, remaining);

            if (bytes_to_read != requested) {
                print("Reading {} bytes while {} were requested with {} to skip ", bytes_to_read, byte_count, bytes_to_skip);
            } else {
                print("Reading {} bytes while skipping {}", bytes_to_read, bytes_to_skip);
            }

            const std::byte *source = reinterpret_cast<const std::byte *>(data) + bytes_to_skip;
            std::memcpy(std::to_address(head), source, bytes_to_read);

            std::advance(head, bytes_to_read);

            bytes_read += bytes_to_read;
            bytes_to_skip = 0;

            return remaining >= requested;
        } else {
            print("Skipping {} bytes", byte_count);
            bytes_to_skip -= byte_count;
        }

        return true;
    }

    template <typename T>
    [[nodiscard]] bool do_string_like_op(const T &string) {
        if (string.size() > std::numeric_limits<uint16_t>::max()) {
            throw std::runtime_error(std::format("The maximum string length is hardcoded to be {}", std::numeric_limits<uint16_t>::max()));
        }

        const uint16_t string_size = static_cast<uint16_t>(string.size());

        if (!copy_bytes(&string_size, sizeof(string_size))) {
            return false;
        }

        if (!copy_bytes(string.data(), string_size)) {
            return false;
        }

        print("Serialised string \"{}\" ({} bytes)", string.data(), string_size);

        return true;
    }

    template <typename Op>
    [[nodiscard]] bool do_op(const auto &object) {
        if constexpr (Op::tag == Tag::Memcpy) {
            const std::byte *source = reinterpret_cast<const std::byte *>(&object) + Op::source_offset;

            if (!copy_bytes(source, Op::byte_count)) {
                return false;
            }
        } else if constexpr (Op::tag == Tag::Copy_String) {
            const std::string &string = *reinterpret_cast<const std::string *>(reinterpret_cast<const std::byte *>(&object) + Op::source_offset);
            if (!do_string_like_op(string)) {
                return false;
            }
        } else if constexpr (Op::tag == Tag::Copy_String_View) {
            const std::string_view &string = *reinterpret_cast<const std::string_view *>(reinterpret_cast<const std::byte *>(&object) + Op::source_offset);
            if (!do_string_like_op(string)) {
                return false;
            }
        } else if constexpr (Op::tag == Tag::Vector_Of) {
            const auto &vector = *reinterpret_cast<const std::vector<typename Op::value_type> *>(reinterpret_cast<const std::byte *>(&object) + Op::source_offset);
            for (const typename Op::value_type &subobject : vector) {
                if (!serialise_inner<0>(subobject)) {
                    return false;
                }
            }
        } else {
            throw_exception<std::logic_error>("Unrecognised serialise op");
        }

        return true;
    }

    template <size_t Op_Number>
    [[nodiscard]] bool serialise_inner(const auto &object) {
        using ops = Serialisation<std::remove_cvref_t<decltype(object)>>::ops;
        using op = std::tuple_element_t<Op_Number, ops>;

        if (!do_op<op>(object)) {
            return false;
        }

        // TODO: Use the dispatch trick to make the op number a compile-time constant otherwise this is going to recurse for each op.

        if constexpr (Op_Number + 1 == std::tuple_size_v<ops>) {
            return true;
        } else {
            return serialise_inner<Op_Number + 1>(object);
        }
    }
public:
    Serialise_State(R &buffer, Serialise_Result &&previous_result) :
        buffer{ buffer },
        head{ buffer.begin() },
        bytes_to_skip{ previous_result.bytes_read_ },
        bytes_read{ previous_result.bytes_read_ } {}

    [[nodiscard]] Serialise_Result serialise(const auto &object) {
        const bool result = serialise_inner<0>(object);
        return { bytes_read, result };
    }
};

}

template <typename T>
using Deserialise_Result = serialisation::Deserialise_Result<T>;

using Serialise_Result = serialisation::Serialise_Result;

#pragma region Macros

#define SERIALISABLE_FIELD(identifier, field_type, field_identifier) \
    field_type field_identifier;

#define SERIALISABLE_MEMBER(identifier, field_type, field_identifier) \
    serialisation::Field<field_type, offsetof(identifier, field_identifier)>{},

#define SERIALISABLE_STRUCT(identifier, X_FIELDS)                                                                              \
    struct Serialisable_##identifier {                                                                                         \
        X_FIELDS(type, SERIALISABLE_FIELD)                                                                                     \
        bool operator==(const Serialisable_##identifier &) const = default;                                                    \
    };                                                                                                                         \
                                                                                                                               \
    namespace serialisation {                                                                                                  \
    using Serialisable_Fields_##identifier = decltype(std::tuple{ X_FIELDS(Serialisable_##identifier, SERIALISABLE_MEMBER) }); \
                                                                                                                               \
    template <>                                                                                                                \
    struct Serialisation<Serialisable_##identifier> {                                                                          \
        static constexpr bool serialisable = true;                                                                             \
    private:                                                                                                                   \
        using fields = Serialisable_Fields_##identifier;                                                                       \
        using unoptimised_ops = Operations<fields>::type;                                                                      \
    public:                                                                                                                    \
        using ops = decltype(optimise(unoptimised_ops{}));                                                                     \
    };                                                                                                                         \
    }

#pragma endregion

#pragma region Interface

// Returns the number of bytes read including those previously read and whether serialisation finished.
template <typename T, serialisation::Range R>
[[nodiscard]] Serialise_Result serialise(const T &object, R &buffer, Serialise_Result &&previous_result = {}) {
    serialisation::Serialise_State<R> state{ buffer, std::move(previous_result) };
    return state.serialise(object);
}

template <typename T, serialisation::Range R>
[[nodiscard]] Deserialise_Result<T> deserialise(const R &buffer, Deserialise_Result<T> &&previous_result = {}) {
    serialisation::Deserialise_State<T, R> state{ buffer, std::move(previous_result) };
    return state.deserialise();
}

#pragma endregion