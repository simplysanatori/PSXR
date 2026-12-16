// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-visuals: the <json.hpp> the shared controller models' converter includes
// (src/vr_shared/core/frame_controller_models.cpp). Azahar VR builds it with nlohmann's JSON;
// PSXR has none, so this is the little of its interface the converter uses: parse a stream
// (nullptr, no exceptions: a discarded value on bad JSON), contains, [] by key or index, items(),
// value(key, default), get<double / bool / std::string>, is_array / is_object / is_string, size,
// a range-for over an array, and json::exception for a value of the wrong kind. Only that
// converter's target sees this folder.

#pragma once

#include <cctype>
#include <cstddef>
#include <cstdlib>
#include <istream>
#include <iterator>
#include <locale>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace nlohmann {

class json {
public:
    enum class Kind { Null, Bool, Number, String, Array, Object, Discarded };
    using Members = std::vector<std::pair<std::string, json>>;

    class exception : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };

    json() = default;

    static json parse(std::istream& in, std::nullptr_t, bool allow_exceptions = true) {
        const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        Parser p{text, 0};
        json out;
        if (!p.Value(out, 0) || (p.Space(), p.pos != text.size())) {
            if (allow_exceptions) {
                throw exception("parse error");
            }
            out = json{};
            out.kind = Kind::Discarded;
        }
        return out;
    }

    bool is_discarded() const { return kind == Kind::Discarded; }
    bool is_null() const { return kind == Kind::Null; }
    bool is_array() const { return kind == Kind::Array; }
    bool is_object() const { return kind == Kind::Object; }
    bool is_string() const { return kind == Kind::String; }
    bool is_number() const { return kind == Kind::Number; }
    bool is_boolean() const { return kind == Kind::Bool; }

    std::size_t size() const {
        return kind == Kind::Array ? array.size() : kind == Kind::Object ? members.size()
                                   : kind == Kind::Null              ? 0
                                                                     : 1;
    }

    bool contains(const std::string& key) const { return Find(key) != nullptr; }

    const json& operator[](const std::string& key) const {
        const json* j = Find(key);
        return j != nullptr ? *j : Null();
    }
    const json& operator[](const char* key) const { return (*this)[std::string(key)]; }
    template <typename I, typename = std::enable_if_t<std::is_integral_v<I>>>
    const json& operator[](I index) const {
        const auto i = static_cast<std::size_t>(index);
        return kind == Kind::Array && i < array.size() ? array[i] : Null();
    }

    /// The object's members as (key, value) pairs, in the file's order.
    const Members& items() const { return kind == Kind::Object ? members : NoMembers(); }

    std::vector<json>::const_iterator begin() const { return Elements().begin(); }
    std::vector<json>::const_iterator end() const { return Elements().end(); }

    template <typename T>
    T get() const {
        if constexpr (std::is_same_v<T, std::string>) {
            if (kind != Kind::String) {
                throw exception("type must be string");
            }
            return text;
        } else if constexpr (std::is_same_v<T, bool>) {
            if (kind != Kind::Bool) {
                throw exception("type must be boolean");
            }
            return boolean;
        } else {
            static_assert(std::is_arithmetic_v<T>, "json::get: a number, a bool or a string");
            if (kind != Kind::Number) {
                throw exception("type must be number");
            }
            return static_cast<T>(number);
        }
    }

    /// The member `key` as a T, or `fallback` where there is none (a wrong kind throws).
    template <typename T>
    T value(const std::string& key, const T& fallback) const {
        const json* j = Find(key);
        return j != nullptr && !j->is_null() ? j->get<T>() : fallback;
    }
    std::string value(const std::string& key, const char* fallback) const {
        return value(key, std::string(fallback));
    }

private:
    Kind kind = Kind::Null;
    bool boolean = false;
    double number = 0.0;
    std::string text;
    std::vector<json> array;
    Members members;

    static const json& Null() {
        static const json n;
        return n;
    }
    static const Members& NoMembers() {
        static const Members m;
        return m;
    }
    const std::vector<json>& Elements() const {
        static const std::vector<json> none;
        return kind == Kind::Array ? array : none;
    }
    const json* Find(const std::string& key) const {
        if (kind != Kind::Object) {
            return nullptr;
        }
        for (const auto& [k, v] : members) {
            if (k == key) {
                return &v;
            }
        }
        return nullptr;
    }

    struct Parser {
        const std::string& s;
        std::size_t pos;

        void Space() {
            while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\n' || s[pos] == '\r')) {
                pos++;
            }
        }
        bool Literal(const char* word) {
            std::size_t n = 0;
            while (word[n] != '\0') {
                if (pos + n >= s.size() || s[pos + n] != word[n]) {
                    return false;
                }
                n++;
            }
            pos += n;
            return true;
        }
        static void Utf8(std::string& out, unsigned cp) {
            if (cp < 0x80) {
                out += static_cast<char>(cp);
            } else if (cp < 0x800) {
                out += static_cast<char>(0xC0 | (cp >> 6));
                out += static_cast<char>(0x80 | (cp & 0x3F));
            } else if (cp < 0x10000) {
                out += static_cast<char>(0xE0 | (cp >> 12));
                out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (cp & 0x3F));
            } else {
                out += static_cast<char>(0xF0 | (cp >> 18));
                out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
                out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (cp & 0x3F));
            }
        }
        bool Hex4(unsigned& cp) {
            if (pos + 4 > s.size()) {
                return false;
            }
            cp = 0;
            for (int i = 0; i < 4; i++) {
                const char c = s[pos++];
                cp <<= 4;
                if (c >= '0' && c <= '9') cp |= static_cast<unsigned>(c - '0');
                else if (c >= 'a' && c <= 'f') cp |= static_cast<unsigned>(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') cp |= static_cast<unsigned>(c - 'A' + 10);
                else return false;
            }
            return true;
        }
        bool String(std::string& out) {
            if (pos >= s.size() || s[pos] != '"') {
                return false;
            }
            pos++;
            while (pos < s.size()) {
                const char c = s[pos++];
                if (c == '"') {
                    return true;
                }
                if (static_cast<unsigned char>(c) < 0x20) {
                    return false;
                }
                if (c != '\\') {
                    out += c;
                    continue;
                }
                if (pos >= s.size()) {
                    return false;
                }
                const char e = s[pos++];
                switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned cp = 0;
                    if (!Hex4(cp)) {
                        return false;
                    }
                    if (cp >= 0xD800 && cp < 0xDC00 && pos + 6 <= s.size() && s[pos] == '\\' &&
                        s[pos + 1] == 'u') {
                        pos += 2;
                        unsigned lo = 0;
                        if (!Hex4(lo) || lo < 0xDC00 || lo >= 0xE000) {
                            return false;
                        }
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    Utf8(out, cp);
                    break;
                }
                default: return false;
                }
            }
            return false;
        }
        bool Value(json& out, int depth) {
            if (depth > 256) {
                return false;
            }
            Space();
            if (pos >= s.size()) {
                return false;
            }
            const char c = s[pos];
            if (c == '{') {
                pos++;
                out.kind = Kind::Object;
                Space();
                if (pos < s.size() && s[pos] == '}') {
                    pos++;
                    return true;
                }
                while (true) {
                    Space();
                    std::string key;
                    if (!String(key)) {
                        return false;
                    }
                    Space();
                    if (pos >= s.size() || s[pos] != ':') {
                        return false;
                    }
                    pos++;
                    json v;
                    if (!Value(v, depth + 1)) {
                        return false;
                    }
                    // A key given twice: the last one (as nlohmann's parser keeps it).
                    bool replaced = false;
                    for (auto& [k, old] : out.members) {
                        if (k == key) {
                            old = std::move(v);
                            replaced = true;
                            break;
                        }
                    }
                    if (!replaced) {
                        out.members.emplace_back(std::move(key), std::move(v));
                    }
                    Space();
                    if (pos < s.size() && s[pos] == ',') {
                        pos++;
                        continue;
                    }
                    if (pos < s.size() && s[pos] == '}') {
                        pos++;
                        return true;
                    }
                    return false;
                }
            }
            if (c == '[') {
                pos++;
                out.kind = Kind::Array;
                Space();
                if (pos < s.size() && s[pos] == ']') {
                    pos++;
                    return true;
                }
                while (true) {
                    json v;
                    if (!Value(v, depth + 1)) {
                        return false;
                    }
                    out.array.push_back(std::move(v));
                    Space();
                    if (pos < s.size() && s[pos] == ',') {
                        pos++;
                        continue;
                    }
                    if (pos < s.size() && s[pos] == ']') {
                        pos++;
                        return true;
                    }
                    return false;
                }
            }
            if (c == '"') {
                out.kind = Kind::String;
                return String(out.text);
            }
            if (Literal("true")) {
                out.kind = Kind::Bool;
                out.boolean = true;
                return true;
            }
            if (Literal("false")) {
                out.kind = Kind::Bool;
                return true;
            }
            if (Literal("null")) {
                out.kind = Kind::Null;
                return true;
            }
            if (c == '-' || (c >= '0' && c <= '9')) {
                // The number's own characters, read in the "C" locale (a decimal point always).
                std::size_t end = pos;
                while (end < s.size() && (std::isdigit(static_cast<unsigned char>(s[end])) ||
                                          s[end] == '-' || s[end] == '+' || s[end] == '.' ||
                                          s[end] == 'e' || s[end] == 'E')) {
                    end++;
                }
                std::istringstream in(s.substr(pos, end - pos));
                in.imbue(std::locale::classic());
                if (!(in >> out.number)) {
                    return false;
                }
                out.kind = Kind::Number;
                pos = end;
                return true;
            }
            return false;
        }
    };
};

} // namespace nlohmann
