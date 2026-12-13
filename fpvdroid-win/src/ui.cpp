#include "ui.h"

#include <cmath>
#include <cstring>

namespace {

struct FontSlot {
  int px;
  bool bold;
  HFONT font;
};

FontSlot g_fonts[24];
int g_font_count = 0;

HFONT make_font(int px, bool bold) {
  LOGFONTW lf{};
  lf.lfHeight = -px;
  lf.lfWeight = bold ? FW_SEMIBOLD : FW_NORMAL;
  lf.lfCharSet = DEFAULT_CHARSET;
  lf.lfQuality = CLEARTYPE_QUALITY;
  const wchar_t *faces[] = {L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI", L"Arial"};
  HFONT f = nullptr;
  for (const wchar_t *face : faces) {
    lstrcpynW(lf.lfFaceName, face, 32);
    f = CreateFontIndirectW(&lf);
    if (f) break;
  }
  return f;
}

}  // namespace

void ui_init(HFONT *) {}

HFONT ui_font(int px, bool bold) {
  for (int i = 0; i < g_font_count; i++)
    if (g_fonts[i].px == px && g_fonts[i].bold == bold) return g_fonts[i].font;
  if (g_font_count == int(sizeof g_fonts / sizeof g_fonts[0])) return g_fonts[0].font;
  g_fonts[g_font_count] = {px, bold, make_font(px, bold)};
  return g_fonts[g_font_count++].font;
}

void ui_fill(HDC dc, const RECT &r, COLORREF c) {
  HBRUSH b = CreateSolidBrush(c);
  FillRect(dc, &r, b);
  DeleteObject(b);
}

void ui_frame(HDC dc, const RECT &r, COLORREF c, int w) {
  HBRUSH b = CreateSolidBrush(c);
  for (int i = 0; i < w; i++) {
    RECT e{r.left + i, r.top + i, r.right - i, r.bottom - i};
    FrameRect(dc, &e, b);
  }
  DeleteObject(b);
}

void ui_round(HDC dc, const RECT &r, int radius, COLORREF fill, COLORREF border) {
  HBRUSH fb = CreateSolidBrush(fill);
  HPEN pb = CreatePen(PS_SOLID, 1, border);
  HGDIOBJ ob = SelectObject(dc, fb), op = SelectObject(dc, pb);
  RoundRect(dc, r.left, r.top, r.right, r.bottom, radius * 2, radius * 2);
  SelectObject(dc, ob);
  SelectObject(dc, op);
  DeleteObject(fb);
  DeleteObject(pb);
}

std::wstring ui_w(const char *utf8) {
  if (!utf8 || !*utf8) return std::wstring();
  int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
  std::wstring out(size_t(n > 0 ? n - 1 : 0), L'\0');
  if (n > 1) MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out.data(), n);
  return out;
}

std::wstring ui_w(const std::string &utf8) { return ui_w(utf8.c_str()); }

void ui_text(HDC dc, int x, int y, const std::wstring &s, int px, COLORREF c, bool bold) {
  if (s.empty()) return;
  HGDIOBJ old = SelectObject(dc, ui_font(px, bold));
  SetTextColor(dc, c);
  SetBkMode(dc, TRANSPARENT);
  TextOutW(dc, x, y, s.c_str(), int(s.size()));
  SelectObject(dc, old);
}

void ui_text_in(HDC dc, const RECT &r, const std::wstring &s, int px, COLORREF c, UINT flags, bool bold) {
  if (s.empty()) return;
  RECT box = r;
  HGDIOBJ old = SelectObject(dc, ui_font(px, bold));
  SetTextColor(dc, c);
  SetBkMode(dc, TRANSPARENT);
  DrawTextW(dc, s.c_str(), int(s.size()), &box, flags | DT_NOPREFIX);
  SelectObject(dc, old);
}

int ui_text_w(HDC dc, const std::wstring &s, int px, bool bold) {
  if (s.empty()) return 0;
  HGDIOBJ old = SelectObject(dc, ui_font(px, bold));
  SIZE sz{};
  GetTextExtentPoint32W(dc, s.c_str(), int(s.size()), &sz);
  SelectObject(dc, old);
  return sz.cx;
}

bool ui_button(Ui &ui, const RECT &r, const std::wstring &label, bool active, bool enabled, int px) {
  const bool hot = enabled && ui.hover(r);
  const bool hit = enabled && ui.take_click(r);
  COLORREF bg = active ? ui.t->accent_dim : ui.t->panel2;
  if (!enabled) bg = ui.t->panel;
  if (hot) bg = active ? RGB(42, 100, 140) : RGB(44, 50, 58);
  ui_round(ui.dc, r, 4, bg, active ? ui.t->accent : ui.t->line);
  ui_text_in(ui.dc, r, label, px, enabled ? (active ? RGB(235, 246, 255) : ui.t->text) : ui.t->dim,
             DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  return hit;
}

bool ui_chip(Ui &ui, const RECT &r, const std::wstring &label, bool active, bool enabled) {
  const bool hot = enabled && ui.hover(r);
  const bool hit = enabled && ui.take_click(r);
  COLORREF bg = active ? ui.t->accent : (hot ? RGB(44, 50, 58) : ui.t->panel2);
  ui_round(ui.dc, r, 3, bg, active ? ui.t->accent : ui.t->line);
  ui_text_in(ui.dc, r, label, 12, active ? RGB(10, 20, 28) : ui.t->text,
             DT_CENTER | DT_VCENTER | DT_SINGLELINE, active);
  return hit;
}

bool ui_toggle(Ui &ui, const RECT &r, const std::wstring &label, bool *value) {
  RECT box{r.left, r.top + (r.bottom - r.top - 16) / 2, r.left + 28, r.top + (r.bottom - r.top - 16) / 2 + 16};
  const bool hot = ui.hover(r);
  const bool hit = ui.take_click(r);
  if (hit) *value = !*value;
  ui_round(ui.dc, box, 8, *value ? ui.t->accent : RGB(60, 66, 76), *value ? ui.t->accent : ui.t->line);
  const int knob = box.left + (*value ? 13 : 1);
  RECT dot{knob, box.top + 2, knob + 11, box.bottom - 2};
  ui_round(ui.dc, dot, 5, *value ? RGB(12, 22, 30) : RGB(190, 196, 204), *value ? ui.t->accent : ui.t->line);
  RECT text_r{box.right + 8, r.top, r.right, r.bottom};
  ui_text_in(ui.dc, text_r, label, 13, hot ? ui.t->text : (ui.t->text), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
  return hit;
}

bool ui_slider(Ui &ui, int id, const RECT &r, double *value, double lo, double hi, const std::wstring &caption,
               const std::wstring &shown) {
  const bool hot = ui.hover(r);
  if (hot && ui.down && ui.drag_id == 0) ui.drag_id = id;

  const int track_y = r.top + 30;
  RECT track{r.left, track_y - 2, r.right, track_y + 2};

  // apply while held, and once more on the frame the button came up, so the value lands where the pointer did
  if (ui.drag_id == id && r.right > r.left + 4) {
    double frac = double(ui.mx - r.left) / double(r.right - r.left);
    frac = frac < 0 ? 0 : (frac > 1 ? 1 : frac);
    *value = lo + frac * (hi - lo);
  }
  if (!ui.down && ui.drag_id == id) ui.drag_id = 0;
  const double frac = hi > lo ? (*value - lo) / (hi - lo) : 0;
  ui_text(ui.dc, r.left, r.top + 2, caption, 12, ui.t->dim);
  const int w = ui_text_w(ui.dc, shown, 12);
  ui_text(ui.dc, r.right - w, r.top + 2, shown, 12, hot ? ui.t->text : ui.t->dim);

  ui_fill(ui.dc, track, RGB(58, 64, 74));
  RECT filled{track.left, track.top, track.left + int((track.right - track.left) * frac), track.bottom};
  ui_fill(ui.dc, filled, ui.t->accent);
  const int knob_x = track.left + int((track.right - track.left) * frac);
  RECT knob{knob_x - 5, track_y - 6, knob_x + 5, track_y + 6};
  ui_round(ui.dc, knob, 4, RGB(232, 238, 245), ui.t->accent);
  return false;
}

void ui_bar(Ui &ui, const RECT &r, double frac, COLORREF c) {
  if (frac < 0) frac = 0;
  if (frac > 1) frac = 1;
  ui_fill(ui.dc, r, RGB(44, 48, 56));
  RECT f{r.left, r.top, r.left + int((r.right - r.left) * frac), r.bottom};
  ui_fill(ui.dc, f, c);
}
