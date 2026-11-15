// A minimal JSON value: enough for roster.json, calibration.json and
// layout.json. Objects keep their insertion order.
#pragma once

#include <cstdint>
#include <initializer_list>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace ist {

class Json {
public:
    using Array = std::vector<Json>;
    using Object = std::vector<std::pair<std::string, Json>>;

    Json() : v_(nullptr) {}
    Json(std::nullptr_t) : v_(nullptr) {}
    Json(bool b) : v_(b) {}
    Json(int i) : v_(static_cast<int64_t>(i)) {}
    Json(long i) : v_(static_cast<int64_t>(i)) {}
    Json(long long i) : v_(static_cast<int64_t>(i)) {}
    Json(unsigned i) : v_(static_cast<int64_t>(i)) {}
    Json(double d) : v_(d) {}
    Json(const char* s) : v_(std::string(s)) {}
    Json(std::string s) : v_(std::move(s)) {}
    Json(Array a) : v_(std::move(a)) {}
    Json(Object o) : v_(std::move(o)) {}

    static Json object() { return Json(Object{}); }
    static Json array() { return Json(Array{}); }

    bool is_null() const { return std::holds_alternative<std::nullptr_t>(v_); }
    bool is_object() const { return std::holds_alternative<Object>(v_); }
    bool is_array() const { return std::holds_alternative<Array>(v_); }
    bool is_string() const { return std::holds_alternative<std::string>(v_); }
    bool is_number() const {
        return std::holds_alternative<int64_t>(v_) || std::holds_alternative<double>(v_);
    }

    // Object access. operator[] inserts a null member when missing.
    Json& operator[](const std::string& key);
    const Json& at(const std::string& key) const;     // throws std::out_of_range
    bool contains(const std::string& key) const;
    const Object& items() const;
    void erase(const std::string& key);

    // Array access.
    void push_back(Json v);
    const Array& elements() const;
    size_t size() const;
    const Json& operator[](size_t i) const;

    // Values. Throw std::runtime_error on the wrong type.
    long long as_int() const;
    double as_double() const;
    bool as_bool() const;
    const std::string& as_string() const;

    std::string dump(int indent = 2) const;
    static Json parse(const std::string& text);  // throws std::runtime_error

private:
    void dump_to(std::string& out, int indent, int level) const;
    std::variant<std::nullptr_t, bool, int64_t, double, std::string, Array, Object> v_;
};

}  // namespace ist
