#include "core/dialog.h"

#include <cctype>
#include <map>

#include "core/bfile.h"
#include "core/vfs.h"

namespace sarac {
namespace {

// Widget specs after the 5×i16 header (b=u8 h=i16 d=i32 s=name, N=u8 count, L=count×name).
const std::map<char, const char*>& specs() {
  static const std::map<char, const char*> m = {
      {'a', ""},          {'b', "bsbhhhbb"},     {'c', "bsbhhhbb"},     {'d', "NbbbbbbbbbbhbL"},
      {'e', "bbbhhNL"},   {'f', "bhhhhhbbbbbhsss"}, {'g', "bbbbbbbbbbbs"}, {'h', "bbbbbbbbbbbs"},
      {'k', "bbbbbbb"},   {'m', ""},             {'n', "s"},            {'p', "NbbbbbbhbbbhbbbhhhL"},
      {'q', "bbbbb"},     {'r', "bsbbhhbh"},     {'s', "NbbbbbbbbbbhbL"}, {'t', "NbbbbbbbbbbhbL"},
      {'z', "hbhhbbbss"}, {'{', "bbbbbbbbbbbs"}, {'}', "bbbbbbbbbbbs"},
  };
  return m;
}

void readSpec(BReader& r, const char* spec, Widget& w) {
  int count = 0;
  for (const char* c = spec; *c; ++c) {
    switch (*c) {
      case 'b': w.fields.push_back(r.u8()); break;
      case 'h': w.fields.push_back(r.i16()); break;
      case 'd': w.fields.push_back(r.i32()); break;
      case 's': w.texts.push_back(r.name()); break;
      case 'N': count = r.u8(); w.fields.push_back(count); break;
      case 'L':
        for (int i = 0; i < count; ++i) w.texts.push_back(r.name());
        break;
      default: break;
    }
  }
}

void readTextBox(BReader& r, Widget& w) {  // FUN_005632d0
  for (int i = 0; i < 12; ++i) w.fields.push_back(r.u8());
  const int lines = r.i16();
  const int scroll = r.u8();
  w.fields.push_back(lines);
  w.fields.push_back(scroll);
  w.fields.push_back(r.u8());
  w.fields.push_back(r.u8());
  const int n = r.u8();
  w.fields.push_back(n);
  for (int i = 0; i < n; ++i) w.fields.push_back(r.i16());
  for (int i = 0; i < 3; ++i) w.fields.push_back(r.i16());
  if (scroll) {
    Widget sb;
    readSpec(r, specs().at('f'), sb);  // embedded scroller (FUN_0055ef30)
    w.scrollFields = std::move(sb.fields);
    w.scrollImages = std::move(sb.texts);
  }
  for (int i = 0; i < lines; ++i) w.texts.push_back(r.name());
}

void interpret(Widget& w) {
  auto f = [&](size_t i) { return i < w.fields.size() ? w.fields[i] : 0; };
  switch (w.tag) {
    case 'g': case 'h': case '{': case '}':
      w.color = {uint8_t(f(1)), uint8_t(f(2)), uint8_t(f(3))};
      w.fontHeight = f(10);
      break;
    case 'd': case 's': case 't':
      w.color = {uint8_t(f(4)), uint8_t(f(5)), uint8_t(f(6))};
      w.fontHeight = f(10);
      break;
    case 'i':
      w.color = {uint8_t(f(3)), uint8_t(f(4)), uint8_t(f(5))};
      w.fontHeight = f(2);
      break;
    default: break;
  }
}

void header(BReader& r, Widget& w) {
  w.id = r.i16();
  w.x = r.i16();
  w.y = r.i16();
  w.w = r.i16();
  w.h = r.i16();
}

}  // namespace

std::string localizedCompiledName(std::string_view name, Edition edition) {
  std::string s = editionFileName(name, edition);
  const auto dot = s.rfind('.');
  if (dot == std::string::npos || dot + 1 >= s.size()) return s;
  while (s.size() < dot + 4) s += '_';
  s.resize(dot + 4);
  s.back() = '$';
  return s;
}

std::optional<Dialog> parseDialog(const std::vector<uint8_t>& data, std::string* error) {
  Dialog dlg;
  BReader r(data);
  try {
    while (!r.eof()) {
      const char t = char(r.u8());
      if (t == 0) break;
      Widget w;
      w.tag = t;
      switch (t) {
        case 'Z':
          header(r, w);
          dlg.id = w.id; dlg.x = w.x; dlg.y = w.y; dlg.w = w.w; dlg.h = w.h;
          continue;
        case '[':
          dlg.background = r.name();
          dlg.bgFlag1 = r.u8();
          dlg.bgFlag2 = r.u8();
          continue;
        case '\\': w.texts.push_back(r.name()); w.fields.push_back(r.i16()); break;
        case ']': case '_': w.fields.push_back(r.i16()); break;
        case '^': dlg.mask = r.name(); continue;
        case '`': case '|': break;
        case 'o': w.fields.push_back(r.u8()); break;
        case 'l':
          w.texts.push_back(r.name());
          for (int i = 0; i < 4; ++i) w.fields.push_back(r.i16());
          break;
        case 'X': {  // FUN_0056bb60 (provisional)
          w.fields.push_back(r.i16());
          w.fields.push_back(r.i16());
          readSpec(r, "hbssddbbbbbbbbbbs", w);
          break;
        }
        case 'Y': readSpec(r, "bbbbh", w); break;  // provisional
        case 'i': header(r, w); readTextBox(r, w); break;
        case 'j': {  // combo box: hhh, g-body, hh, b-body, h, i-body
          header(r, w);
          readSpec(r, "hhh", w);
          readSpec(r, specs().at('g'), w);
          readSpec(r, "hh", w);
          readSpec(r, specs().at('b'), w);
          w.fields.push_back(r.i16());
          readTextBox(r, w);
          break;
        }
        default: {
          auto it = specs().find(t);
          if (it == specs().end()) {
            if (error) *error = "unknown dialog tag " + std::to_string(int(uint8_t(t))) + " at " + std::to_string(r.pos() - 1);
            return std::nullopt;
          }
          header(r, w);
          readSpec(r, it->second, w);
        }
      }
      interpret(w);
      dlg.widgets.push_back(std::move(w));
    }
  } catch (const std::exception& e) {
    if (error) *error = e.what();
    return std::nullopt;
  }
  return dlg;
}

std::optional<Dialog> loadDialog(const Vfs& vfs, std::string_view dlgName, std::string* error) {
  auto d = vfs.read(localizedCompiledName(dlgName, vfs.edition()));
  if (!d && vfs.edition() != Edition::English) d = vfs.read(localizedCompiledName(dlgName, Edition::English));
  if (!d) {
    if (error) *error = "dialog not found: " + localizedCompiledName(dlgName, vfs.edition());
    return std::nullopt;
  }
  return parseDialog(*d, error);
}

}  // namespace sarac
