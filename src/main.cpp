#include <string>
#include <vector>
#include <cassert>
#include <algorithm>
#include <stdexcept>
#include <random>
#include <print>

#pragma region Meta

template <typename T>
struct Serialisation_Fields {
    static constexpr bool serialisable = false;
};

template <typename T, typename... Ts>
consteval auto append_type_to_tuple(std::tuple<Ts...>, T) {
    return std::tuple_cat(std::tuple<Ts...>{}, std::tuple<T>{});
}

template <typename Result, size_t Index, size_t Size, typename Next_Type, typename... Others>
consteval auto remove_last_type_from_tuple_inner() {
    if constexpr (Index == Size - 1) {
        return Result{};
    } else {
        using next_result = decltype(append_type_to_tuple(Result{}, Next_Type{}));
        return remove_last_type_from_tuple_inner<next_result, Index + 1, Size, Others...>();
    }
}

template <typename First_Type, typename... Rest>
consteval auto remove_last_type_from_tuple(std::tuple<First_Type, Rest...>) {
    static constexpr size_t size = std::tuple_size_v<std::tuple<First_Type, Rest...>>;
    static_assert(size > 1);

    return remove_last_type_from_tuple_inner<std::tuple<First_Type>, 1, size, Rest...>();
}

template <typename T, typename... Ts>
consteval auto replace_first_type_in_tuple(std::tuple<T, Ts...> tuple, auto new_first_element) {
    return std::tuple<decltype(new_first_element), Ts...>{};
}

template <typename T, typename... Ts>
consteval auto prepend_type_to_tuple(std::tuple<T, Ts...> tuple, auto new_first_element) {
    return std::tuple<decltype(new_first_element), T, Ts...>{};
}

#pragma endregion

#pragma region Input ops

template <typename T>
concept Innately_Serialisable = std::is_integral_v<T> || std::is_enum_v<T> || std::is_same_v<T, std::string>;

template <typename T>
concept Explicitly_Serialisable = Serialisation_Fields<T>::serialisable;

template <typename T>
concept Serialisable = Innately_Serialisable<T> || Explicitly_Serialisable<T>;

struct Memcpy_Tag {};

template <size_t Source_Offset, size_t Byte_Count>
struct Memcpy : Memcpy_Tag {
    static constexpr size_t source_offset = Source_Offset;
    static constexpr size_t byte_count = Byte_Count;
};

struct Copy_String_Tag {};

template <size_t Source_Offset>
struct Copy_String : Copy_String_Tag {
    static constexpr size_t source_offset = Source_Offset;
};

struct Vector_Of_Tag {};

template <size_t Source_Offset, typename Value_Type>
struct Vector_Of : Vector_Of_Tag {
    static constexpr size_t source_offset = Source_Offset;
    using value_type = Value_Type;
};

template <typename Field_Type, size_t Offset>
struct Field_Operation;

template <typename Field_Type, size_t Offset>
    requires std::is_integral_v<Field_Type> || std::is_enum_v<Field_Type>
struct Field_Operation<Field_Type, Offset> {
    using type = Memcpy<Offset, sizeof(Field_Type)>;
};

template <size_t Offset>
struct Field_Operation<std::string, Offset> {
    using type = Copy_String<Offset>;
};

template <typename Field_Type, size_t Offset>
    requires std::ranges::contiguous_range<Field_Type>
struct Field_Operation<Field_Type, Offset> {
    using type = Vector_Of<Offset, typename Field_Type::value_type>;
    static_assert(Serialisable<typename Field_Type::value_type>);
};

template <typename Operations>
struct Field_Ops;

template <typename... Operations>
struct Field_Ops<std::tuple<Operations...>> {
    using type = std::tuple<typename Operations::type...>;
};

template <typename Fields>
struct Field_Operations;

template <typename... Fields>
struct Field_Operations<std::tuple<Fields...>> {
    using operations = std::tuple<Field_Operation<typename Fields::field_type, Fields::offset>...>;
    using type = Field_Ops<operations>::type;
};

template <size_t Left_Source_Offset, size_t Left_Byte_Count, size_t Right_Source_Offset, size_t Right_Byte_Count>
consteval auto concatenate_memcpy_ops(Memcpy<Left_Source_Offset, Left_Byte_Count>, Memcpy<Right_Source_Offset, Right_Byte_Count>) {
    return Memcpy<Left_Source_Offset, Left_Byte_Count + Right_Byte_Count>{};
}

template <size_t Left_Source_Offset, size_t Left_Byte_Count, size_t Right_Source_Offset, size_t Right_Byte_Count>
consteval bool memcpy_ops_can_be_concatenated(Memcpy<Left_Source_Offset, Left_Byte_Count>, Memcpy<Right_Source_Offset, Right_Byte_Count>) {
    return Right_Source_Offset == Left_Source_Offset + Left_Byte_Count;
}

template <typename Op, typename... Ops>
consteval auto optimise_input_ops_inner(auto stack, std::tuple<Op, Ops...> input_ops) {
    using top = std::tuple_element_t<std::tuple_size_v<decltype(stack)> - 1, decltype(stack)>;
    auto remaining_ops = std::tuple<Ops...>{};
    // This check strips the std::monostate element which was added to keep this function as one function.
    static constexpr bool no_more_ops = std::tuple_size_v<decltype(input_ops)> == 1;

    if constexpr (!no_more_ops) {
        if constexpr (std::derived_from<top, Memcpy_Tag> && std::derived_from<Op, Memcpy_Tag>) {
            if constexpr (memcpy_ops_can_be_concatenated(top{}, Op{})) {
                auto updated_top = concatenate_memcpy_ops(top{}, Op{});
                auto updated_stack = replace_first_type_in_tuple(stack, updated_top);
                return optimise_input_ops_inner(updated_stack, remaining_ops);
            } else {
                auto updated_stack = append_type_to_tuple(stack, Op{});
                return optimise_input_ops_inner(updated_stack, remaining_ops);
            }
        } else {
            auto updated_stack = append_type_to_tuple(stack, Op{});
            return optimise_input_ops_inner(updated_stack, remaining_ops);
        }
    } else {
        return stack;
    }
}

// For each subsequent op we pass the stack in and use std::element_type_t<0> to get the top of the stack.
// If we can optimise it we replace the top of the stack otherwise we push onto it.

template <typename Op, typename... Ops>
consteval auto optimise_input_ops(std::tuple<Op, Ops...> input_ops) {
    // Base case creates a stack of 1 op and passes it into the inner function.
    auto stack = std::tuple<Op>{};
    auto remaining_input_ops = std::tuple_cat(std::tuple<Ops...>{}, std::tuple<std::monostate>{});
    return optimise_input_ops_inner(stack, remaining_input_ops);
}

#pragma endregion

#pragma region Macros

template <typename Type, typename Field_Type, Field_Type Type::*Pointer, size_t Offset>
struct Field {
    using type = Type;
    using field_type = Field_Type;
    using op = Field_Operation<Field_Type, Offset>;
    static constexpr field_type type::*pointer = Pointer;
    static constexpr size_t offset = Offset;

    static const field_type &get(const type &object) {
        return object.*pointer;
    }
};

#define DEFINE_FIELD(identifier, field_type, field_identifier) \
    field_type field_identifier;

#define DEFINE_MEMBER(identifier, field_type, field_identifier) \
    Field<##identifier, field_type, &##identifier::##field_identifier, offsetof(##identifier, ##field_identifier)>,

#define DEFINE_STRUCT(identifier, X_FIELDS)                                                                                   \
    struct Serialisation_##identifier {                                                                                       \
        X_FIELDS(type, DEFINE_FIELD)                                                                                          \
    };                                                                                                                        \
                                                                                                                              \
    using Serialisation_Fields_##identifier = std::tuple<X_FIELDS(Serialisation_##identifier, DEFINE_MEMBER) std::monostate>; \
                                                                                                                              \
    template <>                                                                                                               \
    struct Serialisation_Fields<Serialisation_##identifier> {                                                                 \
        static constexpr bool serialisable = true;                                                                            \
        using type = decltype(remove_last_type_from_tuple(Serialisation_Fields_##identifier{}));                              \
    };

#pragma endregion

#pragma region Input format

template <typename T>
struct Input_Format {
    using fields = Serialisation_Fields<T>::type;
    using unoptimised_ops = Field_Operations<fields>::type;
    using ops = decltype(optimise_input_ops(unoptimised_ops{}));
};

#pragma endregion

#pragma region Interface

// Returns new destination.
std::byte *raw_copy(const void *source, std::byte *destination, size_t byte_count) {
    std::memcpy(destination, source, byte_count);
    return destination + byte_count;
}

template <size_t Op_Number>
void serialise_inner(const auto &object, std::vector<std::byte> &buffer);

template <typename op>
void copy(const auto &object, std::vector<std::byte> &buffer) {
    const size_t old_buffer_size = buffer.size();

    if constexpr (std::derived_from<op, Memcpy_Tag>) {
        buffer.resize(buffer.size() + op::byte_count);
        std::byte *destination = buffer.data() + old_buffer_size;
        const std::byte *source = reinterpret_cast<const std::byte *>(&object) + op::source_offset;
        std::memcpy(destination, source, op::byte_count);
    } else if constexpr (std::derived_from<op, Copy_String_Tag>) {
        const std::string &string = *reinterpret_cast<const std::string *>(reinterpret_cast<const std::byte *>(&object) + op::source_offset);
        const uint16_t string_size = static_cast<uint16_t>(string.size());
        buffer.resize(buffer.size() + sizeof(string_size) + string_size);
        std::byte *destination = buffer.data() + old_buffer_size;
        destination = raw_copy(&string_size, destination, sizeof(string_size));
        raw_copy(string.data(), destination, string.size());
    } else if constexpr (std::derived_from<op, Vector_Of_Tag>) {
        using value_type = op::value_type;
        const std::vector<value_type> &vector = *reinterpret_cast<const std::vector<value_type> *>(reinterpret_cast<const std::byte *>(&object) + op::source_offset);
        for (const value_type &subobject : vector) {
            serialise_inner<0>(subobject, buffer);
        }
    } else {
        assert(false); // Unrecognised op.
    }
}

template <size_t Op_Number>
void serialise_inner(const auto &object, std::vector<std::byte> &buffer) {
    using ops = Input_Format<std::remove_cvref_t<decltype(object)>>::ops;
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

template <typename T, size_t Op_Number>
size_t deserialise_inner(const std::vector<std::byte> &buffer, T &object, size_t byte_offset);

template <typename op, typename T>
size_t read(const std::vector<std::byte> &buffer, T &object, size_t byte_offset) {
    if constexpr (std::derived_from<op, Memcpy_Tag>) {
        const std::byte *source = buffer.data() + byte_offset;
        std::byte *destination = reinterpret_cast<std::byte *>(&object) + op::source_offset;
        std::memcpy(destination, source, op::byte_count);
        return byte_offset += op::byte_count;
    } else if constexpr (std::derived_from<op, Copy_String_Tag>) {
        const std::byte *source = buffer.data() + byte_offset;
        uint16_t string_size;
        std::memcpy(&string_size, source, sizeof(string_size));
        source += sizeof(string_size);
        std::string &string = *reinterpret_cast<std::string *>(reinterpret_cast<std::byte *>(&object) + op::source_offset);
        string.resize(string_size);
        std::memcpy(string.data(), source, string_size);
        return byte_offset += sizeof(string_size) + string_size;
    } else if constexpr (std::derived_from<op, Vector_Of_Tag>) {
        using value_type = op::value_type;
        std::vector<value_type> &vector = *reinterpret_cast<std::vector<value_type> *>(reinterpret_cast<std::byte *>(&object) + op::source_offset);
        while (byte_offset < buffer.size()) {
            value_type subobject;
            byte_offset = deserialise_inner<value_type, 0>(buffer, subobject, byte_offset);
            vector.push_back(std::move(subobject));
        }
        return byte_offset;
    } else {
        assert(false); // Unrecognised op.
    }
}

template <typename T, size_t Op_Number>
size_t deserialise_inner(const std::vector<std::byte> &buffer, T &object, size_t byte_offset) {
    using ops = Input_Format<std::remove_cvref_t<decltype(object)>>::ops;
    using op = std::tuple_element_t<Op_Number, ops>;
    byte_offset = read<op>(buffer, object, byte_offset);
    if constexpr (std::tuple_size_v<ops> < Op_Number - 1) {
        byte_offset = deserialise_inner<T, Op_Number + 1>(buffer, object, byte_offset);
    }
    return byte_offset;
}

template <typename T>
T deserialise(const std::vector<std::byte> &buffer) {
    T object{};
    deserialise_inner<T, 0>(buffer, object, 0);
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
    using input_format = Input_Format<Serialisation_Something>;
    using fields_type = input_format::fields;
    static_assert(std::is_same_v<std::tuple_element_t<4, fields_type>, Field<Serialisation_Something, std::string, &Serialisation_Something::string, offsetof(Serialisation_Something, string)>>);
    static_assert(std::tuple_size_v<fields_type> == 5);
    using T = Serialisation_Something;
    using ops = Input_Format<T>::ops;
    static_assert(std::tuple_size_v<ops> == 2);
    static_assert(std::same_as<std::tuple_element_t<0, ops>, Memcpy<0, 20>>);
    static_assert(std::same_as<std::tuple_element_t<1, ops>, Copy_String<24>>);

    serialise_something();
    serialise_named_vector_of_somethings();
}