#include <string>

#pragma region Input ops

template <size_t Source_Offset, size_t Byte_Count>
struct Memcpy {
    static constexpr size_t source_offset = Source_Offset;
    static constexpr size_t byte_count = Byte_Count;
};

template <size_t Source_Offset>
struct Copy_String {
    static constexpr size_t source_offset = Source_Offset;
};

template <typename Field_Type, size_t Offset>
struct Field_Operation;

template <typename Field_Type, size_t Offset>
    requires std::is_integral_v<Field_Type> || std::is_enum_v<Field_Type>
struct Field_Operation<Field_Type, Offset> {
    using op = Memcpy<Offset, sizeof(Field_Type)>;
};

template <size_t Offset>
struct Field_Operation<std::monostate, Offset> {
    using op = std::monostate;
};

template <size_t Offset>
struct Field_Operation<std::string, Offset> {
    using op = Copy_String<Offset>;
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
        using type = Serialisation_Fields_##identifier;                                                                       \
    };

#pragma endregion

#pragma region Input format

template <typename T>
struct Input_Format {
    using fields = Serialisation_Fields<T>::type;
};

#pragma endregion

#pragma region User-defined type

enum class Status {
    Null,
    Value,
};

#define SOMETHING_FIELDS(name, X) \
    X(##name, Status, status)     \
    X(##name, uint64_t, value)    \
    X(##name, int32_t, offset)    \
    X(##name, std::string, string)

DEFINE_STRUCT(Something, SOMETHING_FIELDS)

#pragma endregion

int main() {
    using input_format = Input_Format<Serialisation_Something>;
    using fields_type = input_format::fields;
    static_assert(std::is_same_v<std::tuple_element_t<3, fields_type>, Field<Serialisation_Something, std::string, &Serialisation_Something::string, offsetof(Serialisation_Something, string)>>);
}