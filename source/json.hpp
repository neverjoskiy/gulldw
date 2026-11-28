// GullDW - PS4 Multi-Thread Downloader
// json.hpp - minimal JSON parser / writer (RFC 8259 subset, C++17, no deps)
#pragma once
#include <time.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace mini {

class Json {
public:
    enum class Type { Null, Bool, Num, Str, Arr, Obj };

    Type type = Type::Null;
    bool b = false;
    double num = 0.0;
    std::string str;
    std::vector<Json> arr;
    std::map<std::string, Json> obj;

    Json() = default;

    static Json parse(const std::string& text, bool* ok = nullptr);
    static Json str_val(const std::string& v);
    static Json num_val(double v);
    static Json bool_val(bool v);

    std::string dump() const;

    // Convenience accessors (never throw).
    bool has(const char* key) const;
    const Json& at(const char* key) const;
    std::string get_str(const char* key, const std::string& def = "") const;
    double get_num(const char* key, double def = 0.0) const;
    bool get_bool(const char* key, bool def = false) const;
};

} // namespace mini
