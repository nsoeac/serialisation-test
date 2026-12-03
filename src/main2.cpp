#include <string>

#pragma region Macros

template <typename Type, typename Field_Type, Field_Type Type::*Pointer, size_t Offset>
struct Field {
    using type = Type;
    using field_type = Field_Type;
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
}