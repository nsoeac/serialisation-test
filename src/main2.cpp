#include <string>
#include <vector>
#include <cassert>

#pragma region Meta

template <typename T, typename... Ts>
constexpr auto append_type_to_tuple(std::tuple<Ts...>) {
    return std::tuple_cat(std::tuple<Ts...>{}, std::tuple<T>{});
}

template <typename Result, size_t Index, size_t Size, typename Next_Type, typename... Others>
constexpr auto remove_last_type_from_tuple_inner() {
    if constexpr (Index == Size - 1) {
        return Result{};
    } else {
        using next_result = decltype(append_type_to_tuple<Next_Type>(Result{}));
        return remove_last_type_from_tuple_inner<next_result, Index + 1, Size, Others...>();
    }
}

template <typename First_Type, typename... Rest>
constexpr auto remove_last_type_from_tuple(std::tuple<First_Type, Rest...>) {
    static constexpr size_t size = std::tuple_size_v<std::tuple<First_Type, Rest...>>;
    static_assert(size > 1);

    return remove_last_type_from_tuple_inner<std::tuple<First_Type>, 1, size, Rest...>();
}

#pragma endregion

#pragma region Input ops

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

template <typename Fields>
struct Field_Operations;

template <typename... Fields>
struct Field_Operations<std::tuple<Fields...>> {
    using type = std::tuple<Field_Operation<typename Fields::field_type, Fields::offset>...>;
};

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

template <typename T>
struct Serialisation_Fields;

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
        using type = decltype(remove_last_type_from_tuple(Serialisation_Fields_##identifier{}));                              \
    };

#pragma endregion

#pragma region Input format

template <typename Field, typename... Fields>
consteval auto get_input_format(std::tuple<Field, Fields...>) {
    static_assert(!std::is_same_v<Field, std::monostate>); // Assert that the struct has fields.
}

template <typename T>
struct Input_Format {
    using fields = Serialisation_Fields<T>::type;
    using ops = Field_Operations<fields>::type;
};

#pragma endregion

#pragma region User-defined type

enum class Status {
    Zero,
    One,
};

#define SOMETHING_FIELDS(name, X) \
    X(##name, Status, status)     \
    X(##name, uint64_t, value)    \
    X(##name, int32_t, offset)    \
    X(##name, std::string, string)

DEFINE_STRUCT(Something, SOMETHING_FIELDS)

#pragma endregion

// Returns new destination.
std::byte *raw_copy(const void *source, std::byte *destination, size_t byte_count) {
    std::memcpy(destination, source, byte_count);
    return destination + byte_count;
}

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
    } else {
        assert(false); // Unrecognised op.
    }
}

int main() {
    using input_format = Input_Format<Serialisation_Something>;
    using fields_type = input_format::fields;
    static_assert(std::is_same_v<std::tuple_element_t<3, fields_type>, Field<Serialisation_Something, std::string, &Serialisation_Something::string, offsetof(Serialisation_Something, string)>>);
    static_assert(std::tuple_size_v<fields_type> == 4);

    Serialisation_Something something;
    something.status = Status::One;
    something.value = 2;
    something.offset = 3;
    something.string = "Hello, World!";

    using T = Serialisation_Something;
    using ops = Input_Format<T>::ops;

    std::vector<std::byte> buffer;

    copy<std::tuple_element_t<0, ops>::type>(something, buffer);
    copy<std::tuple_element_t<1, ops>::type>(something, buffer);
    copy<std::tuple_element_t<2, ops>::type>(something, buffer);
    copy<std::tuple_element_t<3, ops>::type>(something, buffer);

    return 0;
}