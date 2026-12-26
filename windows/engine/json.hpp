// Minimal read-only JSON document. Missing keys give a null value.
#pragma once
#include <string>
#include <utility>
#include <vector>

class Json {
public:
    enum Type { Null, Bool, Number, String, Array, Object };
    static bool parse(const std::string& text, Json& out, std::string& err);
    const Json& operator[](const char* key) const;
    const Json& operator[](size_t i) const;
    const Json& operator[](int i) const { return (*this)[size_t(i)]; }
    explicit operator bool() const { return type != Null; }
    bool is(Type t) const { return type == t; }
    size_t size() const { return items.size(); }
    double d() const { return num; }
    float f() const { return float(num); }
    int i() const { return int(num); }
    bool b() const { return num != 0; }
    const std::string& s() const { return str; }
    auto begin() const { return items.begin(); }
    auto end() const { return items.end(); }

private:
    friend struct JsonParser;
    Type type = Null;
    double num = 0;
    std::string str;
    std::vector<Json> items;
    std::vector<std::string> keys;
};
