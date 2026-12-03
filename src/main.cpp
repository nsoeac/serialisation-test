#include <string>
#include <vector>
#include <cassert>
#include <algorithm>
#include <stdexcept>
#include <random>
#include <print>

#pragma region Macros

#define DEFINE_FIELD(identifier, field_type, field_identifier) \
    field_type field_identifier;

#define DEFINE_MEMBER(identifier, field_type, field_identifier) \
    Field<field_type, offsetof(##identifier, ##field_identifier)>,

#define DEFINE_STRUCT(identifier, X_FIELDS)                                                                     \
    struct Serialisation_##identifier {                                                                         \
        X_FIELDS(type, DEFINE_FIELD)                                                                            \
    };                                                                                                          \
                                                                                                                \
    namespace serialisation {                                                                                   \
    using Fields_##identifier = std::tuple<X_FIELDS(Serialisation_##identifier, DEFINE_MEMBER) std::monostate>; \
    }                                                                                                           \
                                                                                                                \
    template <>                                                                                                 \
    struct Serialisation<Serialisation_##identifier> {                                                          \
        static constexpr bool serialisable = true;                                                              \
    private:                                                                                                    \
        using fields = decltype(tuple_pop_back(serialisation::Fields_##identifier{}));                          \
        using unoptimised_ops = Operations<fields>::type;                                                       \
    public:                                                                                                     \
        using ops = decltype(optimise(unoptimised_ops{}));                                                      \
    };

#pragma endregion

#pragma region Meta

namespace serialisation {

template <typename Result, size_t Index, size_t Size, typename Next_Type, typename... Others>
consteval auto tuple_pop_back_inner() {
    if constexpr (Index == Size - 1) {
        return Result{};
    } else {
        using next_result = decltype(tuple_append(Result{}, Next_Type{}));
        return tuple_pop_back_inner<next_result, Index + 1, Size, Others...>();
    }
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

#pragma region Input ops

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

template <size_t Source_Offset, size_t Byte_Count>
struct Memcpy {
    static constexpr Tag tag = Tag::Memcpy;
    static constexpr size_t source_offset = Source_Offset;
    static constexpr size_t byte_count = Byte_Count;
};

template <size_t Source_Offset>
struct Copy_String {
    static constexpr Tag tag = Tag::Copy_String;
    static constexpr size_t source_offset = Source_Offset;
};

template <size_t Source_Offset, typename Value_Type>
struct Vector_Of {
    static constexpr Tag tag = Tag::Vector_Of;
    static constexpr size_t source_offset = Source_Offset;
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

#pragma endregion

template <typename Type, size_t Offset>
struct Field {
    using type = Type;
    static constexpr size_t offset = Offset;
};

#pragma region Input format

template <typename T>
using ops_for = Serialisation<std::remove_cvref_t<T>>::ops;

template <typename T, size_t N>
using op_for = std::tuple_element_t<N, ops_for<T>>;

template <typename T>
constexpr size_t op_count = std::tuple_size_v<ops_for<T>>;

#pragma endregion

#pragma region Interface

// Returns new destination.
std::byte *raw_copy(const void *source, std::byte *destination, size_t byte_count) {
    std::memcpy(destination, source, byte_count);
    return destination + byte_count;
}

template <size_t Op_Number>
void serialise_inner(const auto &object, std::vector<std::byte> &buffer);

template <typename Op>
void copy(const auto &object, std::vector<std::byte> &buffer) {
    const size_t old_buffer_size = buffer.size();

    if constexpr (Op::tag == Tag::Memcpy) {
        buffer.resize(buffer.size() + Op::byte_count);
        std::byte *destination = buffer.data() + old_buffer_size;
        const std::byte *source = reinterpret_cast<const std::byte *>(&object) + Op::source_offset;
        std::memcpy(destination, source, Op::byte_count);
    } else if constexpr (Op::tag == Tag::Copy_String) {
        const std::string &string = *reinterpret_cast<const std::string *>(reinterpret_cast<const std::byte *>(&object) + Op::source_offset);
        const uint16_t string_size = static_cast<uint16_t>(string.size());
        buffer.resize(buffer.size() + sizeof(string_size) + string_size);
        std::byte *destination = buffer.data() + old_buffer_size;
        destination = raw_copy(&string_size, destination, sizeof(string_size));
        raw_copy(string.data(), destination, string.size());
    } else if constexpr (Op::tag == Tag::Vector_Of) {
        using value_type = Op::value_type;
        const std::vector<value_type> &vector = *reinterpret_cast<const std::vector<value_type> *>(reinterpret_cast<const std::byte *>(&object) + Op::source_offset);
        for (const value_type &subobject : vector) {
            serialise_inner<0>(subobject, buffer);
        }
    } else {
        assert(false); // Unrecognised op.
    }
}

template <size_t Op_Number>
void serialise_inner(const auto &object, std::vector<std::byte> &buffer) {
    using ops = Serialisation<std::remove_cvref_t<decltype(object)>>::ops;
    using op = std::tuple_element_t<Op_Number, ops>;
    copy<op>(object, buffer);
    if constexpr (std::tuple_size_v<ops> < Op_Number - 1) {
        serialise_inner<Op_Number + 1>(object, buffer);
    }
}

template <typename T>
void serialise(const T &object, std::vector<std::byte> &buffer) {
    serialise_inner<0>(object, buffer);
}

template <size_t Op_Number>
size_t deserialise_inner(const std::vector<std::byte> &buffer, auto &object, size_t byte_offset);

template <size_t Op_Number, typename T, typename Op = op_for<T, Op_Number>>
size_t read(const std::vector<std::byte> &buffer, T &object, size_t byte_offset) {
    if constexpr (Op::tag == Tag::Memcpy) {
        const std::byte *source = buffer.data() + byte_offset;
        std::byte *destination = reinterpret_cast<std::byte *>(&object) + Op::source_offset;
        std::memcpy(destination, source, Op::byte_count);
        return byte_offset += Op::byte_count;
    } else if constexpr (Op::tag == Tag::Copy_String) {
        const std::byte *source = buffer.data() + byte_offset;
        uint16_t string_size;
        std::memcpy(&string_size, source, sizeof(string_size));
        source += sizeof(string_size);
        std::string &string = *reinterpret_cast<std::string *>(reinterpret_cast<std::byte *>(&object) + Op::source_offset);
        string.resize(string_size);
        std::memcpy(string.data(), source, string_size);
        return byte_offset += sizeof(string_size) + string_size;
    } else if constexpr (Op::tag == Tag::Vector_Of) {
        using value_type = Op::value_type;
        std::vector<value_type> &vector = *reinterpret_cast<std::vector<value_type> *>(reinterpret_cast<std::byte *>(&object) + Op::source_offset);
        while (byte_offset < buffer.size()) {
            value_type subobject;
            byte_offset = deserialise_inner<0>(buffer, subobject, byte_offset);
            vector.push_back(std::move(subobject));
        }
        return byte_offset;
    } else {
        assert(false); // Unrecognised op.
    }
}

template <size_t Op_Number>
size_t deserialise_inner(const std::vector<std::byte> &buffer, auto &object, size_t byte_offset) {
    byte_offset = read<Op_Number>(buffer, object, byte_offset);
    if constexpr (op_count<decltype(object)> < Op_Number - 1) {
        byte_offset = deserialise_inner<Op_Number + 1>(buffer, object, byte_offset);
    }
    return byte_offset;
}

template <typename T>
T deserialise(const std::vector<std::byte> &buffer) {
    T object{};
    deserialise_inner<0>(buffer, object, 0);
    return object;
}

#pragma endregion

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

DEFINE_STRUCT(Something, SOMETHING_FIELDS)

#define NAMED_VECTOR_OF_SOMETHINGS_FIELDS(SERIALISATION_struct_name, X) \
    X(##SERIALISATION_struct_name, std::string, name)                   \
    X(##SERIALISATION_struct_name, std::vector<Serialisation_Something>, somethings)

DEFINE_STRUCT(Named_Vector_Of_Somethings, NAMED_VECTOR_OF_SOMETHINGS_FIELDS)

#pragma endregion

void serialise_something() {
    Serialisation_Something something;
    something.status = Status::One;
    something.number = 4;
    something.value = 2llu;
    something.offset = 3;
    something.string = "Hello, World!";

    std::vector<std::byte> buffer;
    serialise(something, buffer);

    Serialisation_Something deserialised_something = deserialise<Serialisation_Something>(buffer);

    assert(std::memcmp(&something, &deserialised_something, 20) == 0);
    assert(something.string == deserialised_something.string);
}

Serialisation_Named_Vector_Of_Somethings generate_named_vector_of_somethings() {
    std::random_device random_device;
    std::default_random_engine random_engine(random_device());
    std::uniform_int_distribution<int32_t> i_distribution(INT32_MIN, INT32_MAX);
    std::uniform_int_distribution<uint64_t> ull_distribution(0, UINT64_MAX);
    std::uniform_int_distribution<size_t> string_length_distribution(32, 64);
    std::uniform_int_distribution<short> char_distribution('a', 'z');

    auto generate_string = [&]() {
        std::string string;
        string.resize(string_length_distribution(random_engine));
        std::ranges::generate(string, [&]() { return static_cast<char>(char_distribution(random_engine)); });
        return string;
    };

    Serialisation_Named_Vector_Of_Somethings named_vector_of_somethings;
    named_vector_of_somethings.somethings.resize(50);
    named_vector_of_somethings.name = generate_string();
    std::ranges::generate(named_vector_of_somethings.somethings, [&]() {
        Serialisation_Something s;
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
    serialise(object, buffer);
    auto deserialised = deserialise<Serialisation_Named_Vector_Of_Somethings>(buffer);

    std::println("breakpoint here");
}

int main() {
    using T = Serialisation_Something;
    static_assert(op_count<T> == 2);
    static_assert(std::derived_from<op_for<T, 0>, Memcpy<0, 20>>);
    static_assert(std::derived_from<op_for<T, 1>, Copy_String<24>>);

    serialise_something();
    serialise_named_vector_of_somethings();
}