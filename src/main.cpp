#include <cassert>
#include <format>
#include <span>

#if defined(SERIALISATION_TEST_STANDALONE)
#include <iostream>
#endif

namespace serialisation {

template <typename... Ts>
void print(const std::format_string<Ts...> &format_string, Ts &&...arguments) {
#if defined(SERIALISATION_TEST_STANDALONE)
    std::cout << std::format(format_string, std::forward<Ts>(arguments)...) << std::endl;
#endif
}

#pragma region Tuple

template <typename Result, size_t Index, size_t Size, typename Next_Type, typename... Others>
consteval auto tuple_pop_back_inner() {
    if constexpr (Index == Size - 1) {
        return Result{};
    } else {
        using next_result = decltype(tuple_append(Result{}, Next_Type{}));
        return tuple_pop_back_inner<next_result, Index + 1, Size, Others...>();
    }
}

template <typename T, typename... Ts>
consteval auto tuple_append(std::tuple<Ts...>, T) {
    return std::tuple_cat(std::tuple<Ts...>{}, std::tuple<T>{});
}

template <typename First_Type, typename... Rest>
consteval auto tuple_pop_back(std::tuple<First_Type, Rest...>) {
    static constexpr size_t size = std::tuple_size_v<std::tuple<First_Type, Rest...>>;
    static_assert(size > 1);

    return serialisation::tuple_pop_back_inner<std::tuple<First_Type>, 1, size, Rest...>();
}

template <typename T, typename... Ts>
consteval auto tuple_swap_front(std::tuple<T, Ts...> tuple, auto new_first_element) {
    return std::tuple<decltype(new_first_element), Ts...>{};
}

template <typename T, typename... Ts>
consteval auto tuple_prepend(std::tuple<T, Ts...> tuple, auto new_first_element) {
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

template <size_t Source_Offset>
struct Copy_String : Op_Base<Tag::Copy_String, Source_Offset> {};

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
struct Operation<std::string, Offset> : Copy_String<Offset> {};

template <typename Field_Type, size_t Offset>
    requires std::ranges::contiguous_range<Field_Type>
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
    static constexpr bool no_more_ops = std::tuple_size_v<decltype(input_ops)> == 1;

    if constexpr (!no_more_ops) {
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
consteval auto optimise(std::tuple<Op, Ops...> input_ops) {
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

template <typename R>
concept Range = std::ranges::contiguous_range<R> && std::ranges::sized_range<R> && std::same_as<std::ranges::range_value_t<R>, std::byte>;

template <typename T, Range R>
struct Deserialise_State;

// This is used to store the string length which is the only thing we need to store on the stack.
using Deserialise_Stack = std::byte[2];

template <typename T>
struct Deserialise_Result {
private:
    friend Deserialise_State;

    T value{};
    size_t bytes_read = 0;
    bool can_complete_ = false;
    Deserialise_Stack stack;
public:
    Deserialise_Result() = default;

    Deserialise_Result(T &&value, size_t bytes_read, Deserialise_Stack stack, bool can_complete) :
        value{ std::move(value) },
        bytes_read{ bytes_read },
        can_complete_{ can_complete } {
        std::memcpy(this->stack, stack, sizeof(stack));
    }

    bool can_complete() const noexcept {
        return can_complete_;
    }

    T extract_value() {
        assert(can_complete_);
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

    [[nodiscard]] bool copy_bytes(void *data, size_t byte_count) {
        if (bytes_to_skip < byte_count) {
            const size_t remaining = std::distance(head, buffer.end());
            const size_t requested = byte_count - bytes_to_skip;
            const size_t bytes_to_read = std::min(remaining, requested);

            print("In additino to source offset, adding offset of {} to {}-byte read", bytes_to_skip, bytes_to_read);

            std::memcpy(reinterpret_cast<std::byte *>(data) + bytes_to_skip, std::to_address(head), bytes_to_read);

            std::advance(head, bytes_to_read);
            bytes_read += bytes_to_read;
            bytes_to_skip = 0;

            print("\t(bytes read is now {} and bytes to skip is now {})", bytes_read, bytes_to_skip);

            return remaining >= requested;
        } else {
            print("Skipping {} bytes", byte_count);
            bytes_to_skip -= byte_count;
            return true;
        }
    }

    template <size_t Op_Number, typename T_, typename Op = op_for<T_, Op_Number>>
    [[nodiscard]] bool read(T_ &object) {
        if constexpr (Op::tag == Tag::Memcpy) {
            print("\tMemcpy {}", Op::byte_count);

            std::byte *destination = reinterpret_cast<std::byte *>(&object) + Op::source_offset;

            if (!copy_bytes(destination, Op::byte_count)) {
                return false;
            }
        } else if constexpr (Op::tag == Tag::Copy_String) {
            print("\tString");

            std::string &string = *reinterpret_cast<std::string *>(reinterpret_cast<std::byte *>(&object) + Op::source_offset);

            if (string.size() > std::numeric_limits<uint16_t>::max()) {
                throw std::runtime_error(std::format("String size is greater than limit {}", std::numeric_limits<uint16_t>::max()));
            }

            if (!copy_bytes(&stack, sizeof(uint16_t))) {
                print("String size read failed");
                return false;
            }

            uint16_t string_size;
            static_assert(sizeof(stack) >= sizeof(string_size));
            std::memcpy(&string_size, stack, sizeof(string_size));

            print("String size {} read", string_size);

            // Won't reallocate if only one byte of the length is read.
            string.resize(string_size);

            if (!copy_bytes(string.data(), string_size)) {
                return false;
            }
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
        } else {
            assert(false); // Unrecognised op.
        }

        return true;
    }

    template <size_t Op_Number, typename T>
    [[nodiscard]] bool deserialise_inner(T &object) {
        if (!read<Op_Number>(object)) {
            return false;
        }

        if constexpr (Op_Number + 1 < op_count<T>) {
            if (!read<Op_Number + 1>(object)) {
                return false;
            }
        }

        return true;
    }
public:
    Deserialise_State(const R &buffer, Deserialise_Result<T> &&previous_result) :
        buffer{ buffer },
        head{ buffer.begin() },
        value{ std::move(previous_result.value) },
        bytes_to_skip{ previous_result.bytes_read },
        bytes_read{ previous_result.bytes_read } {
        std::memcpy(stack, previous_result.stack, sizeof(stack));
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
    friend Serialise_State;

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
        // It's an error to get the number of bytes read (e.g. to resize a range) when the serialisation is not complete.
        assert(complete_);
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

    template <typename Op>
    [[nodiscard]] bool do_op(const auto &object) {
        if constexpr (Op::tag == Tag::Memcpy) {
            const std::byte *source = reinterpret_cast<const std::byte *>(&object) + Op::source_offset;

            if (!copy_bytes(source, Op::byte_count)) {
                return false;
            }
        } else if constexpr (Op::tag == Tag::Copy_String) {
            const std::string &string = *reinterpret_cast<const std::string *>(reinterpret_cast<const std::byte *>(&object) + Op::source_offset);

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
        } else if constexpr (Op::tag == Tag::Vector_Of) {
            const auto &vector = *reinterpret_cast<const std::vector<typename Op::value_type> *>(reinterpret_cast<const std::byte *>(&object) + Op::source_offset);
            for (const Op::value_type &subobject : vector) {
                if (!serialise_inner<0>(subobject)) {
                    return false;
                }
            }
        } else {
            assert(false); // Unrecognised op.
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

        if constexpr (Op_Number + 1 < std::tuple_size_v<ops>) {
            if (!serialise_inner<Op_Number + 1>(object)) {
                return false;
            }
        }

        return true;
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
    Field<field_type, offsetof(##identifier, ##field_identifier)>,

#define SERIALISABLE_STRUCT(identifier, X_FIELDS)                                                                                 \
    struct Serialisable_##identifier {                                                                                            \
        X_FIELDS(type, SERIALISABLE_FIELD)                                                                                        \
        bool operator==(const Serialisable_##identifier &) const = default;                                                       \
    };                                                                                                                            \
                                                                                                                                  \
    namespace serialisation {                                                                                                     \
    using Serialisable_Fields_##identifier = std::tuple<X_FIELDS(Serialisable_##identifier, SERIALISABLE_MEMBER) std::monostate>; \
                                                                                                                                  \
    template <>                                                                                                                   \
    struct Serialisation<Serialisable_##identifier> {                                                                             \
        static constexpr bool serialisable = true;                                                                                \
    private:                                                                                                                      \
        using fields = decltype(tuple_pop_back(Serialisable_Fields_##identifier{}));                                              \
        using unoptimised_ops = Operations<fields>::type;                                                                         \
    public:                                                                                                                       \
        using ops = decltype(optimise(unoptimised_ops{}));                                                                        \
    };                                                                                                                            \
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

#include <random>

#pragma region User-defined type

enum class Status {
    Zero,
    One,
};

#define SOMETHING_FIELDS(SERIALISATION_struct_name, X) \
    X(##SERIALISATION_struct_name, Status, status)     \
    X(##SERIALISATION_struct_name, int, number)        \
    X(##SERIALISATION_struct_name, uint64_t, value)    \
    X(##SERIALISATION_struct_name, int32_t, offset)    \
    X(##SERIALISATION_struct_name, std::string, string)

SERIALISABLE_STRUCT(Something, SOMETHING_FIELDS)

#define NAMED_VECTOR_OF_SOMETHINGS_FIELDS(SERIALISATION_struct_name, X) \
    X(##SERIALISATION_struct_name, std::string, name)                   \
    X(##SERIALISATION_struct_name, std::vector<Serialisable_Something>, somethings)

SERIALISABLE_STRUCT(Named_Vector_Of_Somethings, NAMED_VECTOR_OF_SOMETHINGS_FIELDS)

#pragma endregion

void print_serialise_result(std::string_view name, Serialise_Result result) {
    if (result.complete()) {
        serialisation::print("Serialised all {} bytes of {}", result.bytes_read(), name);
    } else {
        serialisation::print("Only serialised some of {}", name);
    }
}

void test_fully_serialising_something(const Serialisable_Something &something) {
    std::vector<std::byte> buffer(5'000);
    Serialise_Result serialise_result = serialise(something, buffer);
    print_serialise_result("Something", serialise_result);
    buffer.resize(serialise_result.bytes_read());

    auto deserialise_result = deserialise<Serialisable_Something>(buffer);

    serialisation::print("DESERIALISING SOMETHING");

    Serialisable_Something deserialised_something = deserialise_result.extract_value();

    assert(something == deserialised_something);
}

template <typename T>
T deserialise_incrementally(const std::vector<std::byte> &buffer, size_t increment) {
    assert(increment > 0);

    std::span<const std::byte> read_span{ buffer.begin(), increment };
    Deserialise_Result<T> deserialise_result;
    while (true) {
        deserialise_result = deserialise<T>(read_span, std::move(deserialise_result));
        const size_t offset = read_span.data() - buffer.data() + increment;
        const size_t end = std::min(buffer.size(), offset + increment);
        if (deserialise_result.can_complete() && end == buffer.size()) {
            break;
        } else {
            assert(offset != end);
            serialisation::print("Deserialising for buffer size {} - moving sliding window to offset {}", increment, offset);
            read_span = { buffer.begin() + offset, buffer.begin() + std::min(buffer.size(), end) };
        }
    }

    return deserialise_result.extract_value();
}

void test_partially_serialising_something(const Serialisable_Something &something) {
    // In each instance pass buffers of increasing capacity until one succeeds first try.

    for (size_t buffer_size = 1;; ++buffer_size) {
        serialisation::print("Trying to serialise Something with an initial buffer size of {}", buffer_size);

        std::vector<std::byte> buffer(buffer_size);
        std::span<std::byte> write_span{ buffer };
        Serialise_Result result;
        while (true) {
            result = serialise(something, write_span, std::move(result));
            print_serialise_result("Something", result);
            if (result.complete()) {
                buffer.resize(result.bytes_read());
                break;
            } else {
                const size_t old_size = buffer.size();
                buffer.resize(old_size * 2);
                write_span = { buffer.begin() + old_size, buffer.end() };
            }
        }

        Serialisable_Something deserialised_something = deserialise_incrementally<Serialisable_Something>(buffer, buffer_size);
        assert(something == deserialised_something);
        if (buffer.size() == buffer_size) {
            break;
        }
    }
}

void test_something() {
    Serialisable_Something something;
    something.status = Status::One;
    something.number = 4;
    something.value = 2llu;
    something.offset = 3;
    something.string = "Hello, World!";

    test_fully_serialising_something(something);
    test_partially_serialising_something(something);
}

Serialisable_Named_Vector_Of_Somethings generate_named_vector_of_somethings() {
    std::random_device random_device;
    std::default_random_engine random_engine(random_device());
    std::uniform_int_distribution<int32_t> i_distribution(INT32_MIN, INT32_MAX);
    std::uniform_int_distribution<uint64_t> ull_distribution(0, UINT64_MAX);
    std::uniform_int_distribution<short> char_distribution('a', 'z');

    auto generate_string = [&]() {
        std::string string;
        string.resize(32);
        std::ranges::generate(string, [&]() { return static_cast<char>(char_distribution(random_engine)); });
        return string;
    };

    Serialisable_Named_Vector_Of_Somethings named_vector_of_somethings;
    named_vector_of_somethings.somethings.resize(50);
    named_vector_of_somethings.name = generate_string();
    std::ranges::generate(named_vector_of_somethings.somethings, [&]() {
        Serialisable_Something s;
        s.status = Status::One;
        s.number = i_distribution(random_engine);
        s.offset = i_distribution(random_engine);
        s.value = ull_distribution(random_engine);
        s.string = generate_string();
        return s;
    });
    return named_vector_of_somethings;
}

void serialise_named_vector_of_somethings() {
    auto object = generate_named_vector_of_somethings();
    std::vector<std::byte> buffer;
    buffer.resize(1'500);
    Serialise_Result result = serialise(object, buffer);
    print_serialise_result("Named_Vector_Of_Somethings", result);
    buffer.resize(3'000);
    std::span<std::byte> remaining_span{ buffer.begin() + 1'500, buffer.end() };
    result = serialise(object, remaining_span, std::move(result));
    print_serialise_result("Named_Vector_Of_Somethings", result);

    buffer.resize(result.bytes_read());

    auto deserialised = deserialise<Serialisable_Named_Vector_Of_Somethings>(buffer).extract_value();
    assert(deserialised == object);

    auto incrementally = deserialise_incrementally<Serialisable_Named_Vector_Of_Somethings>(buffer, 64);
    assert(incrementally == object);

    serialisation::print("breakpoint here");
}

int main() {
    using T = Serialisable_Something;
    static_assert(serialisation::op_count<T> == 2);
    static_assert(std::derived_from<serialisation::op_for<T, 0>, serialisation::Memcpy<0, 20>>);
    static_assert(std::derived_from<serialisation::op_for<T, 1>, serialisation::Copy_String<24>>);

    test_something();
    serialise_named_vector_of_somethings();
}