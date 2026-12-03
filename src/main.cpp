#include <type_traits>
#include <print>
#include <string>
#include <tuple>
#include <vector>

struct Static_Buffer_Tag {};
struct Dynamic_Buffer_Tag {
    static constexpr size_t size = 0;
};

template <size_t Tuple_Index>
struct Static_Buffer : Static_Buffer_Tag {
    static constexpr size_t size = Tuple_Index;
    std::byte buffer[Tuple_Index];
    size_t count = 0;
};

struct Dynamic_Buffer : Dynamic_Buffer_Tag {
    std::vector<std::byte> buffer;
};

template <typename T>
concept Integer_Type = std::is_enum_v<T> || std::is_integral_v<T>;

template <typename T>
using Integer_Value_Type = std::conditional_t<std::is_enum_v<T>, std::underlying_type_t<T>, T>;

template <Integer_Type T>
struct Integer : Static_Buffer<sizeof(Integer_Value_Type<T>)> {};

enum class Status {
    Null,
    Value,
};

struct My_Struct {
    Status status;
    uint64_t value;
    int32_t offset;
    std::string string;
};

struct Empty_Field {
    using type = void;
};

template <typename C, typename T, T C::*POINTER_TO_MEMBER>
struct Field {
    using container = C;
    using type = T;
    static constexpr T C::*pointer_to_member = POINTER_TO_MEMBER;
};

#define DEFINE_FIELD(struct_name, type, identifier) \
    type identifier;

#define DEFINE_MEMBER(struct_name, type, identifier) \
    Field<##struct_name, type, &##struct_name::##identifier>,

template <typename T>
struct Serialiastion_Fields;

#define DEFINE_STRUCT(struct_name, FIELDS)                                                                 \
    using SERIALISATION_FIELDS_##struct_name = std::tuple<FIELDS(struct_name, DEFINE_MEMBER) Empty_Field>; \
                                                                                                           \
    template <>                                                                                            \
    struct Serialiastion_Fields<##struct_name> {                                                           \
        using type = SERIALISATION_FIELDS_##struct_name;                                                   \
    };

#define MY_STRUCT_FIELDS(struct_name, X) \
    X(##struct_name, Status, status)     \
    X(##struct_name, uint64_t, value)    \
    X(##struct_name, int32_t, offset)    \
    X(##struct_name, std::string, string)

DEFINE_STRUCT(My_Struct, MY_STRUCT_FIELDS)

template <typename T>
struct Tuple_Unwrapper;

template <typename T, typename... Ts>
struct Tuple_Unwrapper<std::tuple<T, Ts...>> {
    using type = std::tuple<T, Ts...>;
    using top = T;

    template <typename U>
    using replace_top = std::tuple<U, Ts...>;

    template <typename... Us>
    using push_top = std::tuple<Us..., T, Ts...>;
};

template <typename Converted, typename Field>
consteval auto convert_fields_inner() {
    return Converted{};
}

template <typename Field_Type, typename Last_Converted, typename... Others>
consteval auto handle_integer_type(std::tuple<Last_Converted, Others...>) {
    if constexpr (std::derived_from<Last_Converted, Static_Buffer_Tag>) {
        // Combine with Last_Converted.
        return std::tuple<Static_Buffer<Last_Converted::size + sizeof(Field_Type)>, Others...>{};
    } else {
        // Append.
        return std::tuple<Static_Buffer<sizeof(Field_Type)>, Last_Converted, Others...>{};
    }
}

template <typename Field_Type, typename Last_Converted, typename... Others>
consteval auto handle_string_type(std::tuple<Last_Converted, Others...>) {
    if constexpr (std::derived_from<Last_Converted, Static_Buffer_Tag>) {
        // Combine the size property with Last_Converted, then append the string itself.
        return std::tuple<Dynamic_Buffer_Tag, Static_Buffer<Last_Converted::size + sizeof(size_t)>, Others...>{};
    } else {
        // Append.
        return std::tuple<Dynamic_Buffer_Tag, Static_Buffer<sizeof(size_t)>, Last_Converted, Others...>{};
    }
}

template <typename Converted, typename Field, typename... Fields>
    requires(!std::is_same_v<Field, Empty_Field>)
consteval auto convert_fields_inner() {
    using field_type = Field::type;

    if constexpr (std::same_as<Field, Empty_Field>) {
        return Converted{};
    } else if constexpr (Integer_Type<field_type>) {
        constexpr auto new_converted = handle_integer_type<field_type>(Converted{});
        return convert_fields_inner<decltype(new_converted), Fields...>();
    } else {
        constexpr auto new_converted = handle_string_type<field_type>(Converted{});
        return convert_fields_inner<decltype(new_converted), Fields...>();
    }
}

template <typename Field, typename... Fields>
consteval auto convert_unwrapped_fields(std::tuple<Field, Fields...>) {
    static_assert(!std::same_as<Field, std::monostate>);

    using field_type = Field::type;

    if constexpr (Integer_Type<field_type>) {
        return convert_fields_inner<std::tuple<Static_Buffer<sizeof(field_type)>>, Fields...>();
    } else {
        return convert_fields_inner<std::tuple<Dynamic_Buffer_Tag, Static_Buffer<sizeof(size_t)>>, Fields...>();
    }
}

template <typename T>
consteval auto convert_fields(T) {
    using unwrapper = Tuple_Unwrapper<T>;
    return convert_unwrapped_fields(typename unwrapper::type{});
}

template <typename T>
std::vector<std::byte> serialise(const T &object) {
    using serialisation_fields_type = Serialiastion_Fields<T>::type;
    static constexpr size_t field_count = std::tuple_size<serialisation_fields_type>::value;
    return std::vector<std::byte>(field_count);
}

int main() {
    constexpr auto e = convert_fields(SERIALISATION_FIELDS_My_Struct{});
    using first_type = std::remove_cvref_t<decltype(std::get<1>(e))>;
    using second_type = std::remove_cvref_t<decltype(std::get<0>(e))>;
    static_assert(std::is_same_v<second_type, Dynamic_Buffer_Tag>);
    static_assert(first_type::size == 24);

    My_Struct s;
    s.value = 50;
    s.offset = 30;
    s.string = "Hello";
    s.status = Status::Value;
    std::vector<std::byte> serialised = serialise(s);
    return 0;
}