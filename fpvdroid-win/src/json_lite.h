// A small JSON reader, enough for kp::Radio's status_json() and spectrum_json().
#pragma once
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace js {

struct Value;
using Arr = std::vector<Value>;
// Kept as a vector of pairs: the objects here have a dozen keys at most, and the order is the radio's.
using Obj = std::vector<std::pair<std::string, Value>>;

struct Value {
  enum Type { Null, Bool, Num, Str, Array, Object };
  Type type = Null;
  bool b = false;
  double num = 0;
  std::string str;
  std::shared_ptr<Arr> arr;
  std::shared_ptr<Obj> obj;

  bool has(const char *k) const { return find(k) != nullptr; }
  const Value *find(const char *k) const {
    if (type != Object || !obj) return nullptr;
    for (const auto &kv : *obj)
      if (kv.first == k) return &kv.second;
    return nullptr;
  }
  double d(double fallback = 0) const { return type == Num ? num : fallback; }
  bool flag(bool fallback = false) const { return type == Bool ? b : fallback; }
  std::string s(const char *fallback = "") const { return type == Str ? str : fallback; }
  size_t size() const {
    if (type == Array && arr) return arr->size();
    if (type == Object && obj) return obj->size();
    return 0;
  }
  const Value &at(size_t i) const {
    static const Value none;
    if (type == Array && arr && i < arr->size()) return (*arr)[i];
    return none;
  }
};

namespace detail {

struct Parser {
  const char *p, *end;
  bool ok = true;

  void ws() {
    while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++;
  }
  bool eat(char c) {
    ws();
    if (p < end && *p == c) {
      p++;
      return true;
    }
    return false;
  }
  static void utf8(std::string &out, unsigned cp) {
    if (cp < 0x80) {
      out += char(cp);
    } else if (cp < 0x800) {
      out += char(0xc0 | (cp >> 6));
      out += char(0x80 | (cp & 0x3f));
    } else if (cp < 0x10000) {
      out += char(0xe0 | (cp >> 12));
      out += char(0x80 | ((cp >> 6) & 0x3f));
      out += char(0x80 | (cp & 0x3f));
    } else {
      out += char(0xf0 | (cp >> 18));
      out += char(0x80 | ((cp >> 12) & 0x3f));
      out += char(0x80 | ((cp >> 6) & 0x3f));
      out += char(0x80 | (cp & 0x3f));
    }
  }
  std::string string() {
    std::string out;
    ws();
    if (p >= end || *p != '"') {
      ok = false;
      return out;
    }
    p++;
    while (p < end && *p != '"') {
      char c = *p++;
      if (c != '\\') {
        out += c;
        continue;
      }
      if (p >= end) break;
      char e = *p++;
      switch (e) {
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': out += '\r'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'u': {
          unsigned cp = 0;
          for (int i = 0; i < 4 && p < end; i++) {
            char h = *p++;
            cp = cp * 16 + unsigned(h <= '9' ? h - '0' : (h | 32) - 'a' + 10);
          }
          if (cp >= 0xd800 && cp <= 0xdbff && p + 5 < end && p[0] == '\\' && p[1] == 'u') {
            p += 2;
            unsigned lo = 0;
            for (int i = 0; i < 4 && p < end; i++) {
              char h = *p++;
              lo = lo * 16 + unsigned(h <= '9' ? h - '0' : (h | 32) - 'a' + 10);
            }
            cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
          }
          utf8(out, cp);
          break;
        }
        default: out += e;
      }
    }
    if (p < end) p++;
    return out;
  }
  Value value(int depth) {
    Value v;
    if (depth > 64) {
      ok = false;
      return v;
    }
    ws();
    if (p >= end) {
      ok = false;
      return v;
    }
    char c = *p;
    if (c == '{') {
      p++;
      v.type = Value::Object;
      v.obj = std::make_shared<Obj>();
      ws();
      if (eat('}')) return v;
      while (p < end) {
        std::string k = string();
        if (!eat(':')) {
          ok = false;
          return v;
        }
        v.obj->emplace_back(std::move(k), value(depth + 1));
        if (eat(',')) continue;
        eat('}');
        break;
      }
      return v;
    }
    if (c == '[') {
      p++;
      v.type = Value::Array;
      v.arr = std::make_shared<Arr>();
      ws();
      if (eat(']')) return v;
      while (p < end) {
        v.arr->push_back(value(depth + 1));
        if (eat(',')) continue;
        eat(']');
        break;
      }
      return v;
    }
    if (c == '"') {
      v.type = Value::Str;
      v.str = string();
      return v;
    }
    if (c == 't' && end - p >= 4) {
      p += 4;
      v.type = Value::Bool;
      v.b = true;
      return v;
    }
    if (c == 'f' && end - p >= 5) {
      p += 5;
      v.type = Value::Bool;
      return v;
    }
    if (c == 'n' && end - p >= 4) {
      p += 4;
      return v;
    }
    // number
    char *stop = nullptr;
    const std::string text(p, size_t(end - p));
    v.num = std::strtod(text.c_str(), &stop);
    if (stop == text.c_str()) {
      ok = false;
      return v;
    }
    p += (stop - text.c_str());
    v.type = Value::Num;
    return v;
  }
};

}  // namespace detail

inline bool parse(const std::string &text, Value &out) {
  detail::Parser ps{text.data(), text.data() + text.size()};
  out = ps.value(0);
  return ps.ok;
}

}  // namespace js
