#pragma once

#include <cctype>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace litedock {

class JsonValue {
public:
    using Object = std::map<std::string, JsonValue>;
    using Array = std::vector<JsonValue>;
    using Variant = std::variant<std::nullptr_t, bool, double, std::string, Array, Object>;

    JsonValue() : data_(nullptr) {}
    JsonValue(std::nullptr_t) : data_(nullptr) {}
    JsonValue(bool b) : data_(b) {}
    JsonValue(int v) : data_(static_cast<double>(v)) {}
    JsonValue(double v) : data_(v) {}
    JsonValue(const char* s) : data_(std::string(s)) {}
    JsonValue(std::string s) : data_(std::move(s)) {}
    JsonValue(Array a) : data_(std::move(a)) {}
    JsonValue(Object o) : data_(std::move(o)) {}

    bool IsNull() const { return std::holds_alternative<std::nullptr_t>(data_); }
    bool IsBool() const { return std::holds_alternative<bool>(data_); }
    bool IsNumber() const { return std::holds_alternative<double>(data_); }
    bool IsString() const { return std::holds_alternative<std::string>(data_); }
    bool IsArray() const { return std::holds_alternative<Array>(data_); }
    bool IsObject() const { return std::holds_alternative<Object>(data_); }

    bool AsBool(bool def = false) const { return IsBool() ? std::get<bool>(data_) : def; }
    double AsDouble(double def = 0.0) const { return IsNumber() ? std::get<double>(data_) : def; }
    int AsInt(int def = 0) const { return IsNumber() ? static_cast<int>(std::llround(std::get<double>(data_))) : def; }
    const std::string& AsString() const {
        static const std::string kEmpty;
        return IsString() ? std::get<std::string>(data_) : kEmpty;
    }
    const Array& AsArray() const {
        static const Array kEmpty;
        return IsArray() ? std::get<Array>(data_) : kEmpty;
    }
    const Object& AsObject() const {
        static const Object kEmpty;
        return IsObject() ? std::get<Object>(data_) : kEmpty;
    }

    Array& MutableArray() {
        if (!IsArray()) data_ = Array{};
        return std::get<Array>(data_);
    }
    Object& MutableObject() {
        if (!IsObject()) data_ = Object{};
        return std::get<Object>(data_);
    }

    const JsonValue* Find(const std::string& key) const {
        if (!IsObject()) return nullptr;
        const auto& obj = std::get<Object>(data_);
        auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }

    JsonValue& operator[](const std::string& key) {
        return MutableObject()[key];
    }

    std::string Dump(int indent = 2) const {
        std::ostringstream oss;
        DumpImpl(oss, indent, 0);
        return oss.str();
    }

    static bool Parse(const std::string& input, JsonValue& out) {
        Parser p(input);
        if (!p.ParseValue(out)) return false;
        p.SkipWs();
        return p.pos_ == input.size();
    }

private:
    Variant data_;

    static void EscapeString(std::ostringstream& oss, const std::string& s) {
        oss << '"';
        for (unsigned char c : s) {
            switch (c) {
                case '"': oss << "\\\""; break;
                case '\\': oss << "\\\\"; break;
                case '\b': oss << "\\b"; break;
                case '\f': oss << "\\f"; break;
                case '\n': oss << "\\n"; break;
                case '\r': oss << "\\r"; break;
                case '\t': oss << "\\t"; break;
                default:
                    if (c < 0x20) {
                        oss << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c) << std::dec;
                    } else {
                        oss << static_cast<char>(c);
                    }
            }
        }
        oss << '"';
    }

    void DumpImpl(std::ostringstream& oss, int indent, int depth) const {
        if (IsNull()) {
            oss << "null";
        } else if (IsBool()) {
            oss << (std::get<bool>(data_) ? "true" : "false");
        } else if (IsNumber()) {
            double v = std::get<double>(data_);
            if (std::floor(v) == v && std::abs(v) < 1e15) {
                oss << static_cast<long long>(v);
            } else {
                oss << v;
            }
        } else if (IsString()) {
            EscapeString(oss, std::get<std::string>(data_));
        } else if (IsArray()) {
            const auto& arr = std::get<Array>(data_);
            if (arr.empty()) {
                oss << "[]";
                return;
            }
            oss << "[\n";
            for (size_t i = 0; i < arr.size(); ++i) {
                oss << std::string((depth + 1) * indent, ' ');
                arr[i].DumpImpl(oss, indent, depth + 1);
                if (i + 1 < arr.size()) oss << ',';
                oss << '\n';
            }
            oss << std::string(depth * indent, ' ') << ']';
        } else if (IsObject()) {
            const auto& obj = std::get<Object>(data_);
            if (obj.empty()) {
                oss << "{}";
                return;
            }
            oss << "{\n";
            size_t i = 0;
            for (const auto& [k, v] : obj) {
                oss << std::string((depth + 1) * indent, ' ');
                EscapeString(oss, k);
                oss << ": ";
                v.DumpImpl(oss, indent, depth + 1);
                if (++i < obj.size()) oss << ',';
                oss << '\n';
            }
            oss << std::string(depth * indent, ' ') << '}';
        }
    }

    struct Parser {
        const std::string& s_;
        size_t pos_ = 0;

        explicit Parser(const std::string& s) : s_(s) {
            if (s_.size() >= 3 &&
                static_cast<unsigned char>(s_[0]) == 0xEF &&
                static_cast<unsigned char>(s_[1]) == 0xBB &&
                static_cast<unsigned char>(s_[2]) == 0xBF) {
                pos_ = 3;
            }
        }

        void SkipWs() {
            while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_]))) {
                ++pos_;
            }
        }

        bool ParseValue(JsonValue& out) {
            SkipWs();
            if (pos_ >= s_.size()) return false;
            char c = s_[pos_];
            if (c == '{') return ParseObject(out);
            if (c == '[') return ParseArray(out);
            if (c == '"') {
                std::string str;
                if (!ParseString(str)) return false;
                out = JsonValue(std::move(str));
                return true;
            }
            if (c == 't' && s_.compare(pos_, 4, "true") == 0) {
                pos_ += 4;
                out = JsonValue(true);
                return true;
            }
            if (c == 'f' && s_.compare(pos_, 5, "false") == 0) {
                pos_ += 5;
                out = JsonValue(false);
                return true;
            }
            if (c == 'n' && s_.compare(pos_, 4, "null") == 0) {
                pos_ += 4;
                out = JsonValue(nullptr);
                return true;
            }
            if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
                return ParseNumber(out);
            }
            return false;
        }

        bool ParseObject(JsonValue& out) {
            ++pos_;
            Object obj;
            SkipWs();
            if (pos_ < s_.size() && s_[pos_] == '}') {
                ++pos_;
                out = JsonValue(std::move(obj));
                return true;
            }
            while (pos_ < s_.size()) {
                SkipWs();
                std::string key;
                if (!ParseString(key)) return false;
                SkipWs();
                if (pos_ >= s_.size() || s_[pos_] != ':') return false;
                ++pos_;
                JsonValue val;
                if (!ParseValue(val)) return false;
                obj[std::move(key)] = std::move(val);
                SkipWs();
                if (pos_ >= s_.size()) return false;
                if (s_[pos_] == '}') {
                    ++pos_;
                    out = JsonValue(std::move(obj));
                    return true;
                }
                if (s_[pos_] != ',') return false;
                ++pos_;
            }
            return false;
        }

        bool ParseArray(JsonValue& out) {
            ++pos_;
            Array arr;
            SkipWs();
            if (pos_ < s_.size() && s_[pos_] == ']') {
                ++pos_;
                out = JsonValue(std::move(arr));
                return true;
            }
            while (pos_ < s_.size()) {
                JsonValue val;
                if (!ParseValue(val)) return false;
                arr.push_back(std::move(val));
                SkipWs();
                if (pos_ >= s_.size()) return false;
                if (s_[pos_] == ']') {
                    ++pos_;
                    out = JsonValue(std::move(arr));
                    return true;
                }
                if (s_[pos_] != ',') return false;
                ++pos_;
            }
            return false;
        }

        static void AppendUtf8(std::string& out, uint32_t cp) {
            if (cp <= 0x7F) {
                out.push_back(static_cast<char>(cp));
            } else if (cp <= 0x7FF) {
                out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            } else if (cp <= 0xFFFF) {
                out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            } else {
                out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
        }

        bool ParseHex4(uint32_t& code) {
            if (pos_ + 4 > s_.size()) return false;
            code = 0;
            for (int i = 0; i < 4; ++i) {
                char ch = s_[pos_++];
                code <<= 4;
                if (ch >= '0' && ch <= '9') code |= static_cast<uint32_t>(ch - '0');
                else if (ch >= 'a' && ch <= 'f') code |= static_cast<uint32_t>(10 + ch - 'a');
                else if (ch >= 'A' && ch <= 'F') code |= static_cast<uint32_t>(10 + ch - 'A');
                else return false;
            }
            return true;
        }

        bool ParseString(std::string& out) {
            if (pos_ >= s_.size() || s_[pos_] != '"') return false;
            ++pos_;
            out.clear();
            while (pos_ < s_.size()) {
                char c = s_[pos_++];
                if (c == '"') return true;
                if (c == '\\') {
                    if (pos_ >= s_.size()) return false;
                    char e = s_[pos_++];
                    switch (e) {
                        case '"': out.push_back('"'); break;
                        case '\\': out.push_back('\\'); break;
                        case '/': out.push_back('/'); break;
                        case 'b': out.push_back('\b'); break;
                        case 'f': out.push_back('\f'); break;
                        case 'n': out.push_back('\n'); break;
                        case 'r': out.push_back('\r'); break;
                        case 't': out.push_back('\t'); break;
                        case 'u': {
                            uint32_t cp = 0;
                            if (!ParseHex4(cp)) return false;
                            AppendUtf8(out, cp);
                            break;
                        }
                        default: return false;
                    }
                } else {
                    out.push_back(c);
                }
            }
            return false;
        }

        bool ParseNumber(JsonValue& out) {
            size_t start = pos_;
            if (s_[pos_] == '-') ++pos_;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
            if (pos_ < s_.size() && s_[pos_] == '.') {
                ++pos_;
                while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
            }
            if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
                ++pos_;
                if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
                while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
            }
            try {
                double val = std::stod(s_.substr(start, pos_ - start));
                out = JsonValue(val);
                return true;
            } catch (...) {
                return false;
            }
        }
    };
};

} // namespace litedock
