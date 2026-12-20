// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - small self-contained JSON DOM (parse only), enough for layouts, packs and manifests.
// Supports the full JSON grammar plus // and /* */ comments and trailing commas, to keep
// hand-edited files forgiving.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace teensyfx {

class JsonValue
{
public:
   enum class Type { Null, Bool, Number, String, Array, Object };

   JsonValue() = default;
   static JsonValue MakeBool(bool b) { JsonValue v; v.m_type = Type::Bool; v.m_bool = b; return v; }
   static JsonValue MakeNumber(double d) { JsonValue v; v.m_type = Type::Number; v.m_number = d; return v; }
   static JsonValue MakeString(std::string s) { JsonValue v; v.m_type = Type::String; v.m_string = std::move(s); return v; }
   static JsonValue MakeArray() { JsonValue v; v.m_type = Type::Array; return v; }
   static JsonValue MakeObject() { JsonValue v; v.m_type = Type::Object; return v; }

   [[nodiscard]] Type GetType() const { return m_type; }
   [[nodiscard]] bool IsNull() const { return m_type == Type::Null; }
   [[nodiscard]] bool IsBool() const { return m_type == Type::Bool; }
   [[nodiscard]] bool IsNumber() const { return m_type == Type::Number; }
   [[nodiscard]] bool IsString() const { return m_type == Type::String; }
   [[nodiscard]] bool IsArray() const { return m_type == Type::Array; }
   [[nodiscard]] bool IsObject() const { return m_type == Type::Object; }

   // Typed accessors with defaults (never throw)
   [[nodiscard]] bool AsBool(bool def = false) const { return m_type == Type::Bool ? m_bool : def; }
   [[nodiscard]] double AsNumber(double def = 0.0) const { return m_type == Type::Number ? m_number : def; }
   [[nodiscard]] float AsFloat(float def = 0.f) const { return m_type == Type::Number ? static_cast<float>(m_number) : def; }
   [[nodiscard]] int AsInt(int def = 0) const { return m_type == Type::Number ? static_cast<int>(m_number) : def; }
   [[nodiscard]] const std::string& AsString() const { static const std::string empty; return m_type == Type::String ? m_string : empty; }
   [[nodiscard]] std::string AsString(std::string_view def) const { return m_type == Type::String ? m_string : std::string(def); }

   // Arrays
   [[nodiscard]] size_t Size() const { return m_type == Type::Array ? m_array.size() : m_type == Type::Object ? m_object.size() : 0; }
   [[nodiscard]] const JsonValue& operator[](size_t i) const { return (m_type == Type::Array && i < m_array.size()) ? m_array[i] : Null(); }
   [[nodiscard]] const std::vector<JsonValue>& Items() const { static const std::vector<JsonValue> empty; return m_type == Type::Array ? m_array : empty; }
   void Push(JsonValue v) { m_array.push_back(std::move(v)); }

   // Objects (insertion order preserved)
   [[nodiscard]] bool Has(std::string_view key) const;
   [[nodiscard]] const JsonValue& operator[](std::string_view key) const;
   [[nodiscard]] const std::vector<std::pair<std::string, JsonValue>>& Members() const { static const std::vector<std::pair<std::string, JsonValue>> empty; return m_type == Type::Object ? m_object : empty; }
   void Set(std::string key, JsonValue v);

   static const JsonValue& Null() { static const JsonValue null; return null; }

private:
   Type m_type = Type::Null;
   bool m_bool = false;
   double m_number = 0.0;
   std::string m_string;
   std::vector<JsonValue> m_array;
   std::vector<std::pair<std::string, JsonValue>> m_object;
};

struct JsonError
{
   std::string message;
   int line = 0;
   int column = 0;
   [[nodiscard]] std::string ToString() const;
};

// Returns false and fills error on failure
bool ParseJson(std::string_view text, JsonValue& out, JsonError& error);
bool ParseJsonFile(const std::string& path, JsonValue& out, JsonError& error);

// Writes JSON text: containers nested less than prettyDepth deep get one item per line, deeper ones stay on one line
std::string WriteJson(const JsonValue& v, int prettyDepth = 100);

} // namespace teensyfx
