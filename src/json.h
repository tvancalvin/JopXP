// JopXP - minimal JSON value (parse / dump) used for Joplin info.json.
#pragma once
#include <string>
#include <vector>
#include <utility>

struct JsonValue {
    enum Type { Null, Bool, Number, String, Array, Object };
    Type type = Null;
    bool b = false;
    double num = 0;
    std::string str;
    std::vector<JsonValue> arr;
    std::vector<std::pair<std::string, JsonValue>> obj;

    static JsonValue null() { return JsonValue(); }
    static JsonValue boolean(bool v) { JsonValue j; j.type = Bool; j.b = v; return j; }
    static JsonValue number(double v) { JsonValue j; j.type = Number; j.num = v; return j; }
    static JsonValue string(const std::string& v) { JsonValue j; j.type = String; j.str = v; return j; }
    static JsonValue array() { JsonValue j; j.type = Array; return j; }
    static JsonValue object() { JsonValue j; j.type = Object; return j; }

    static JsonValue parse(const std::string& text, std::string* err = nullptr);
    std::string dump() const;

    bool isObject() const { return type == Object; }
    bool isArray() const { return type == Array; }
    bool isString() const { return type == String; }
    bool isNumber() const { return type == Number; }
    bool isBool() const { return type == Bool; }
    bool isNull() const { return type == Null; }

    JsonValue* find(const std::string& key);
    const JsonValue* find(const std::string& key) const;
    // Sets a key on an object (replaces an existing key, else appends).
    void set(const std::string& key, const JsonValue& value);
    void push(const JsonValue& value) { arr.push_back(value); }

    std::string getString(const std::string& key, const std::string& def = "") const;
    double getNumber(const std::string& key, double def = 0) const;
    bool getBool(const std::string& key, bool def = false) const;
    int intVal() const { return (int)num; }
    long long i64Val() const { return (long long)num; }
};
