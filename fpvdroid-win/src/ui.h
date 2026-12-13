// Just enough GDI to lay this receiver out: a theme, a font cache, and the
// handful of controls the panels need, drawn straight onto the window's
// double buffer. Immediate mode: every control is a function and is asked for
// its rect each paint, so there is no widget tree to keep in step with state.
#pragma once
#include <windows.h>

#include <string>

struct Theme {
  COLORREF bg = RGB(18, 20, 24);
  COLORREF panel = RGB(26, 29, 34);
  COLORREF panel2 = RGB(33, 37, 43);
  COLORREF line = RGB(52, 57, 66);
  COLORREF text = RGB(228, 232, 238);
  COLORREF dim = RGB(146, 154, 166);
  COLORREF accent = RGB(64, 178, 255);
  COLORREF accent_dim = RGB(32, 78, 110);
  COLORREF ok = RGB(86, 200, 132);
  COLORREF warn = RGB(240, 178, 74);
  COLORREF bad = RGB(238, 92, 92);
  COLORREF video_bg = RGB(8, 9, 11);
};

struct Ui {
  HDC dc = nullptr;
  const Theme *t = nullptr;
  int mx = 0, my = 0;
  bool down = false;
  POINT click{-100000, -100000};
  bool has_click = false;
  int drag_id = 0;
  int hot_id = 0;
  int wheel = 0;
  bool consumed = false;

  bool inside(const RECT &r) const {
    return mx >= r.left && mx < r.right && my >= r.top && my < r.bottom;
  }
  bool hover(const RECT &r) const { return inside(r); }
  // True once for the control under the last left click.
  bool take_click(const RECT &r) {
    if (!has_click) return false;
    POINT p = click;
    if (p.x < r.left || p.x >= r.right || p.y < r.top || p.y >= r.bottom) return false;
    has_click = false;
    consumed = true;
    return true;
  }
};

void ui_init(HFONT *fonts);  // called once, before any paint
HFONT ui_font(int px, bool bold = false);

void ui_fill(HDC dc, const RECT &r, COLORREF c);
void ui_frame(HDC dc, const RECT &r, COLORREF c, int w = 1);
void ui_round(HDC dc, const RECT &r, int radius, COLORREF fill, COLORREF border);

std::wstring ui_w(const char *utf8);
std::wstring ui_w(const std::string &utf8);
void ui_text(HDC dc, int x, int y, const std::wstring &s, int px, COLORREF c, bool bold = false);
void ui_text_in(HDC dc, const RECT &r, const std::wstring &s, int px, COLORREF c, UINT flags, bool bold = false);
int ui_text_w(HDC dc, const std::wstring &s, int px, bool bold = false);

// Controls. Each returns true when it was clicked (toggles then flip `value`).
bool ui_button(Ui &ui, const RECT &r, const std::wstring &label, bool active = false, bool enabled = true,
               int px = 14);
bool ui_chip(Ui &ui, const RECT &r, const std::wstring &label, bool active, bool enabled = true);
bool ui_toggle(Ui &ui, const RECT &r, const std::wstring &label, bool *value);
bool ui_slider(Ui &ui, int id, const RECT &r, double *value, double lo, double hi, const std::wstring &caption,
               const std::wstring &shown);
void ui_bar(Ui &ui, const RECT &r, double frac, COLORREF c);
