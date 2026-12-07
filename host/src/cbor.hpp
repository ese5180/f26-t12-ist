// A small CBOR (RFC 8949) value with an encoder and a decoder: enough for
// the SMP (MCUmgr) protocol, whose bodies are CBOR maps of text keys to
// integers, byte strings, text, booleans, arrays and nested maps.
#pragma once

#include <cstdint>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace ist {

struct CborError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class Cbor {
public:
    struct Bytes {
        std::string data;
    };
    using Array = std::vector<Cbor>;
    using Map = std::vector<std::pair<Cbor, Cbor>>;

    Cbor() : v_(nullptr) {}
    Cbor(std::nullptr_t) : v_(nullptr) {}
    Cbor(bool b) : v_(b) {}
    Cbor(int i) : v_(static_cast<int64_t>(i)) {}
    Cbor(long i) : v_(static_cast<int64_t>(i)) {}
    Cbor(long long i) : v_(static_cast<int64_t>(i)) {}
    Cbor(unsigned i) : v_(static_cast<int64_t>(i)) {}
    Cbor(unsigned long i) : v_(static_cast<int64_t>(i)) {}
    Cbor(unsigned long long i) : v_(static_cast<int64_t>(i)) {}
    Cbor(double d) : v_(d) {}
    Cbor(const char* s) : v_(std::string(s)) {}
    Cbor(std::string s) : v_(std::move(s)) {}
    Cbor(Bytes b) : v_(std::move(b)) {}
    Cbor(Array a) : v_(std::move(a)) {}
    Cbor(Map m) : v_(std::move(m)) {}

    static Cbor bytes(std::string data) { return Cbor(Bytes{std::move(data)}); }
    static Cbor map(std::initializer_list<std::pair<const char*, Cbor>> items = {});

    bool is_null() const { return std::holds_alternative<std::nullptr_t>(v_); }
    bool is_int() const { return std::holds_alternative<int64_t>(v_); }
    bool is_bool() const { return std::holds_alternative<bool>(v_); }
    bool is_text() const { return std::holds_alternative<std::string>(v_); }
    bool is_bytes() const { return std::holds_alternative<Bytes>(v_); }
    bool is_array() const { return std::holds_alternative<Array>(v_); }
    bool is_map() const { return std::holds_alternative<Map>(v_); }

    // Throw CborError on the wrong type.
    int64_t as_int() const;
    bool as_bool() const;
    const std::string& as_text() const;
    const std::string& as_bytes() const;
    const Array& as_array() const;
    const Map& as_map() const;

    // Map members by text key: nullptr when missing (or not a map).
    const Cbor* get(const std::string& key) const;
    void set(const std::string& key, Cbor value);  // makes this a map if null
    int64_t int_or(const std::string& key, int64_t dflt) const;
    bool bool_or(const std::string& key, bool dflt) const;
    std::string text_or(const std::string& key, const std::string& dflt = "") const;

    std::string encode() const;
    // One complete item; throws CborError if malformed or followed by more.
    static Cbor decode(const std::string& data);

private:
    void encode_to(std::string& out) const;
    static Cbor decode_at(const std::string& d, size_t& pos, int depth);
    std::variant<std::nullptr_t, bool, int64_t, double, std::string, Bytes, Array, Map> v_;
};

}  // namespace ist
