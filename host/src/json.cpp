#include "json.hpp"

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <format>
#include <stdexcept>

namespace ist {

Json& Json::operator[](const std::string& key) {
    if (is_null()) v_ = Object{};
    auto& o = std::get<Object>(v_);
    for (auto& kv : o)
        if (kv.first == key) return kv.second;
    o.emplace_back(key, Json());
    return o.back().second;
}

const Json& Json::at(const std::string& key) const {
    if (!is_object()) throw std::out_of_range("not an object: " + key);
    for (auto& kv : std::get<Object>(v_))
        if (kv.first == key) return kv.second;
    throw std::out_of_range("no member " + key);
}

bool Json::contains(const std::string& key) const {
    if (!is_object()) return false;
    for (auto& kv : std::get<Object>(v_))
        if (kv.first == key) return true;
    return false;
}

const Json::Object& Json::items() const {
    if (!is_object()) throw std::runtime_error("JSON: not an object");
    return std::get<Object>(v_);
}

void Json::erase(const std::string& key) {
    if (!is_object()) return;
    auto& o = std::get<Object>(v_);
    for (auto it = o.begin(); it != o.end(); ++it)
        if (it->first == key) {
            o.erase(it);
            return;
        }
}

void Json::push_back(Json v) {
    if (is_null()) v_ = Array{};
    std::get<Array>(v_).push_back(std::move(v));
}

const Json::Array& Json::elements() const {
    if (!is_array()) throw std::runtime_error("JSON: not an array");
    return std::get<Array>(v_);
}

size_t Json::size() const {
    if (is_array()) return std::get<Array>(v_).size();
    if (is_object()) return std::get<Object>(v_).size();
    return 0;
}

const Json& Json::operator[](size_t i) const { return elements().at(i); }

long long Json::as_int() const {
    if (auto p = std::get_if<int64_t>(&v_)) return *p;
    if (auto p = std::get_if<double>(&v_)) return static_cast<long long>(*p);
    if (auto p = std::get_if<bool>(&v_)) return *p ? 1 : 0;
    throw std::runtime_error("JSON: not a number");
}

double Json::as_double() const {
    if (auto p = std::get_if<double>(&v_)) return *p;
    if (auto p = std::get_if<int64_t>(&v_)) return static_cast<double>(*p);
    throw std::runtime_error("JSON: not a number");
}

bool Json::as_bool() const {
    if (auto p = std::get_if<bool>(&v_)) return *p;
    if (auto p = std::get_if<int64_t>(&v_)) return *p != 0;
    throw std::runtime_error("JSON: not a boolean");
}

const std::string& Json::as_string() const {
    if (auto p = std::get_if<std::string>(&v_)) return *p;
    throw std::runtime_error("JSON: not a string");
}

// ---- dump ----

static void dump_string(std::string& out, const std::string& s) {
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20)
                    out += std::format("\\u{:04x}", c);
                else
                    out += static_cast<char>(c);
        }
    }
    out += '"';
}

void Json::dump_to(std::string& out, int indent, int level) const {
    auto newline = [&](int lv) {
        if (indent > 0) {
            out += '\n';
            out.append(static_cast<size_t>(indent * lv), ' ');
        }
    };
    if (is_null()) {
        out += "null";
    } else if (auto b = std::get_if<bool>(&v_)) {
        out += *b ? "true" : "false";
    } else if (auto i = std::get_if<int64_t>(&v_)) {
        out += std::to_string(*i);
    } else if (auto d = std::get_if<double>(&v_)) {
        if (!std::isfinite(*d)) {
            out += "null";
        } else {
            std::string s = std::format("{}", *d);
            if (s.find_first_of(".eE") == std::string::npos) s += ".0";
            out += s;
        }
    } else if (auto s = std::get_if<std::string>(&v_)) {
        dump_string(out, *s);
    } else if (auto a = std::get_if<Array>(&v_)) {
        if (a->empty()) {
            out += "[]";
            return;
        }
        out += '[';
        for (size_t k = 0; k < a->size(); ++k) {
            if (k) out += indent > 0 ? "," : ", ";
            newline(level + 1);
            (*a)[k].dump_to(out, indent, level + 1);
        }
        newline(level);
        out += ']';
    } else {
        auto& o = std::get<Object>(v_);
        if (o.empty()) {
            out += "{}";
            return;
        }
        out += '{';
        for (size_t k = 0; k < o.size(); ++k) {
            if (k) out += indent > 0 ? "," : ", ";
            newline(level + 1);
            dump_string(out, o[k].first);
            out += ": ";
            o[k].second.dump_to(out, indent, level + 1);
        }
        newline(level);
        out += '}';
    }
}

std::string Json::dump(int indent) const {
    std::string out;
    dump_to(out, indent, 0);
    return out;
}

// ---- parse ----

namespace {

struct Reader {
    const std::string& s;
    size_t i = 0;

    [[noreturn]] void fail(const char* what) const {
        throw std::runtime_error(std::format("JSON: {} at offset {}", what, i));
    }
    void ws() {
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    }
    bool lit(const char* word) {
        size_t n = std::char_traits<char>::length(word);
        if (s.compare(i, n, word) == 0) {
            i += n;
            return true;
        }
        return false;
    }
    std::string str() {
        if (s[i] != '"') fail("expected a string");
        ++i;
        std::string out;
        while (i < s.size() && s[i] != '"') {
            char c = s[i++];
            if (c != '\\') {
                out += c;
                continue;
            }
            if (i >= s.size()) fail("bad escape");
            char e = s[i++];
            switch (e) {
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'u': {
                    if (i + 4 > s.size()) fail("bad \\u escape");
                    unsigned cp = static_cast<unsigned>(std::stoul(s.substr(i, 4), nullptr, 16));
                    i += 4;
                    if (cp < 0x80) {
                        out += static_cast<char>(cp);
                    } else if (cp < 0x800) {
                        out += static_cast<char>(0xC0 | (cp >> 6));
                        out += static_cast<char>(0x80 | (cp & 0x3F));
                    } else {
                        out += static_cast<char>(0xE0 | (cp >> 12));
                        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                        out += static_cast<char>(0x80 | (cp & 0x3F));
                    }
                    break;
                }
                default: out += e;
            }
        }
        if (i >= s.size()) fail("unterminated string");
        ++i;
        return out;
    }
    Json value() {
        ws();
        if (i >= s.size()) fail("unexpected end");
        char c = s[i];
        if (c == '{') {
            ++i;
            Json o = Json::object();
            ws();
            if (i < s.size() && s[i] == '}') {
                ++i;
                return o;
            }
            while (true) {
                ws();
                std::string k = str();
                ws();
                if (i >= s.size() || s[i] != ':') fail("expected ':'");
                ++i;
                o[k] = value();
                ws();
                if (i < s.size() && s[i] == ',') {
                    ++i;
                    continue;
                }
                if (i < s.size() && s[i] == '}') {
                    ++i;
                    return o;
                }
                fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            ++i;
            Json a = Json::array();
            ws();
            if (i < s.size() && s[i] == ']') {
                ++i;
                return a;
            }
            while (true) {
                a.push_back(value());
                ws();
                if (i < s.size() && s[i] == ',') {
                    ++i;
                    continue;
                }
                if (i < s.size() && s[i] == ']') {
                    ++i;
                    return a;
                }
                fail("expected ',' or ']'");
            }
        }
        if (c == '"') return Json(str());
        if (lit("true")) return Json(true);
        if (lit("false")) return Json(false);
        if (lit("null")) return Json();
        if (lit("NaN")) return Json(std::nan(""));
        size_t start = i;
        if (s[i] == '-' || s[i] == '+') ++i;
        bool real = false;
        while (i < s.size() && (std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == '.' ||
                                s[i] == 'e' || s[i] == 'E' || s[i] == '-' || s[i] == '+')) {
            if (s[i] == '.' || s[i] == 'e' || s[i] == 'E') real = true;
            ++i;
        }
        if (i == start) fail("unexpected character");
        std::string num = s.substr(start, i - start);
        if (real) return Json(std::strtod(num.c_str(), nullptr));
        return Json(static_cast<long long>(std::strtoll(num.c_str(), nullptr, 10)));
    }
};

}  // namespace

Json Json::parse(const std::string& text) {
    Reader r{text};
    Json v = r.value();
    r.ws();
    if (r.i != text.size()) r.fail("trailing characters");
    return v;
}

}  // namespace ist
