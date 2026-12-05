#include "serialisation.hpp"

#include <random>
#include <cassert>

#pragma region User-defined type

enum class Status {
    Zero,
    One,
};

#define SOMETHING_FIELDS(NAME, X) \
    X(NAME, Status, status)       \
    X(NAME, int, number)          \
    X(NAME, uint64_t, value)      \
    X(NAME, int32_t, offset)      \
    X(NAME, std::string, string)

SERIALISABLE_STRUCT(Something, SOMETHING_FIELDS)

#define NAMED_VECTOR_OF_SOMETHINGS_FIELDS(NAME, X) \
    X(NAME, std::string, name)                     \
    X(NAME, std::vector<Serialisable_Something>, somethings)

SERIALISABLE_STRUCT(Named_Vector_Of_Somethings, NAMED_VECTOR_OF_SOMETHINGS_FIELDS)

struct Trivially_Copyable {
    int number;
    char array[5];
};

static_assert(std::is_trivially_copyable_v<Trivially_Copyable>);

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

void test_named_vector_of_somethings() {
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

void test_string_view() {
    std::string_view sv = "Hello, World!";
    std::vector<std::byte> buffer(5'000);
    auto result = serialise(sv, buffer);
    buffer.resize(result.bytes_read());
    auto deserialise_result = deserialise<std::string>(buffer);
    std::string value = deserialise_result.extract_value();
    assert(value == sv);
}

void test_trivially_copyable() {
    Trivially_Copyable t;
    t.array[0] = 'H';
    t.array[1] = 'e';
    t.array[2] = 'l';
    t.array[3] = 'l';
    t.array[4] = 'o';
    t.number = 5;
    std::vector<std::byte> buffer;
    buffer.resize(500);
    auto serialise_result = serialise(t, buffer);
    assert(serialise_result.complete());

    auto deserialise_result = deserialise<Trivially_Copyable>(buffer);
    auto value = deserialise_result.extract_value();
    return;
}

int main() {
    using T = Serialisable_Something;
    static_assert(serialisation::op_count<T> == 2);
    static_assert(std::derived_from<serialisation::op_for<T, 0>, serialisation::Memcpy<0, 20>>);
    static_assert(std::derived_from<serialisation::op_for<T, 1>, serialisation::Copy_String<serialisation::Tag::Copy_String, 24>>);

    test_something();
    test_named_vector_of_somethings();
    test_string_view();
    test_trivially_copyable();
}