The `src/serialisation.hpp` file exposes the macro `SERIALISABLE_STRUCT` which takes a name and an X macro.

The `src/main.cpp` file uses this macro to generate structs which are serialised and deserialised using the functions shown.

TMP is used to generate code that ought to be faster because reads and writes of consecutive fields with no padding between them traverse those fields in one go.

Structs are not restricted to trivially copyable types. This is to allow for `std::string`. Strings can't be larger than `UINT16_MAX` in size.

Trailing `std::vector` members are supported if their value type is supported. When serialised, no count is written for these so the signal to stop has to come out-of-band.

Serialisation tolerates limited output buffers and can resume if the previous result is passed to `serialise`.

Likewise, deserialisation tolerates incomplete input buffers and resumes if the previous result is passed to `deserialise`.

Future work might include:
- Deserialising string sizes directly into the `std::string` member of the output to allow for fewer reads and some flexibility WRT the 'schema'.
- Testing whether it supports recursive nesting beyond strings as members of objects as value types of `std::vector`.