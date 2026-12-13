// fpvDROID for Windows: the shell around native/radio and native/dsp.
//
// One window, custom drawn into a memory bitmap. The left page is the picture
// (or the spectrum, or the log); the right sidebar holds the modes, the channel
// table, the scan's findings and the signal switches.
#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "pilots.h"
#include "radio_host.h"
#include "spectrum.h"
#include "ui.h"
#include "video.h"

namespace {

const char *kAppName = "fpvDROID";
const char *kTitle = "fpvDROID — RTL8812BU FPV 接收机";

struct Settings {
  int channel = 0;          // index into kp::fpv_channels()
  int kind = 0;             // 0 analog, 1 HDZero
  int rate = 1;             // 1 = 40 MS/s, 2 = 20 MS/s
  double gain_db = -1;      // < 0: automatic
  int diversity = 0;        // 0 off, 1 combine, 2 best
  bool offset = false;
  bool osd = true;
  bool comb = false;
  bool smooth = false;
  bool strips = true;
  bool conceal = true;
  bool app_gain = true;
  bool blind_spot = true;
  double span_lo = 5645, span_hi = 5945;
  int spec_system = 0;  // what the Spectrum tab marks: 0 analog, 1-3 DJI (V1/V2, O3, O4), 4 HDZero
  int spec_band = -1;   // analog only, which band's channels the tab marks: -1 all, else index in "RFABEL"
  int page = 0;  // 0 picture, 1 spectrum, 2 log
  double tuned_mhz = 0;  // what is really watched, MHz; 0: whatever the table channel is (a scan, "发现" tune off it)
};

// ---------------------------------------------------------------- digital channel plans
//
// The channels the Spectrum tab can mark instead of the analog bands: DJI's (one of its models) or HDZero's. Same
// frequencies and names as the Android app's Plans.kt, which take them from what the makers publish. A DJI signal is
// recognised on the tab (radio/dsp/digital.cpp: its 2.5 ms TDD frame), named after the channel it sits on and never
// watched: its link is encrypted and carries no analog picture, so there is nothing to tune for. HDZero's are real
// channels, which the scan and the watch do use (kp::kHdzChannels).
struct TickCh {
  std::wstring name;
  double mhz = 0;
  bool wide = false;  // one of DJI's 40 MHz and wider modes, which it numbers apart from the narrow ones
};
struct DjiModel {
  const wchar_t *title;
  std::vector<TickCh> ch;
};

const std::vector<DjiModel> &dji_models() {
  static const std::vector<DjiModel> m = {
      // DJI FPV System (goggles V1/V2, Air Unit, Vista): 20 MHz channels at 25 Mbps; at 50 Mbps a channel takes 40 MHz
      // and CH1-CH3 sit on the 25 Mbps CH2, CH4 and CH6 (Oscar Liang's chart; DJI publishes only the 25 Mbps table).
      {L"DJI V1/V2",
       {{L"CH1", 5660}, {L"CH2", 5695}, {L"CH3", 5735}, {L"CH4", 5770}, {L"CH5", 5805}, {L"CH6", 5878},
        {L"CH7", 5914}, {L"CH8", 5839},
        {L"CH1 50M", 5695, true}, {L"CH2 50M", 5770, true}, {L"CH3 50M", 5878, true}, {L"CH8 50M", 5839, true}}},
      // O3 Air Unit: three channels at 20 or 10 MHz, one at 40 (DJI calls it Channel 1 too).
      {L"DJI O3", {{L"CH1", 5768.5}, {L"CH2", 5804.5}, {L"CH3", 5839.5}, {L"40M", 5794.5, true}}},
      // O4 Air Unit: channels 2 and 3 moved from the O3's; one at 40 or 60 MHz.
      {L"DJI O4", {{L"CH1", 5768.5}, {L"CH2", 5789.5}, {L"CH3", 5814.5}, {L"40/60M", 5794.5, true}}},
  };
  return m;
}

// The channels of the plan on show, in the order the tab marks them.
std::vector<TickCh> tick_channels(const Settings &st) {
  std::vector<TickCh> v;
  if (st.spec_system == 0) {
    /* One band at a time when the row on the sidebar asks for it: the plan is
     * listed band by band, so the letter is just the name's first character. */
    static const char *kBand = "RFABEL";
    for (const auto &c : kp::fpv_channels()) {
      if (st.spec_band >= 0 && (!c.name || c.name[0] != kBand[st.spec_band])) continue;
      v.push_back({ui_w(c.name), c.mhz, false});
    }
  } else if (st.spec_system <= 3) {
    for (const auto &c : dji_models()[size_t(st.spec_system - 1)].ch) v.push_back(c);
  } else {
    for (const auto &c : kp::kHdzChannels) v.push_back({ui_w(c.name), c.hz / 1e6, false});
  }
  return v;
}

const wchar_t *tick_title(const Settings &st) {
  if (st.spec_system == 0) return L"";
  if (st.spec_system <= 3) return dji_models()[size_t(st.spec_system - 1)].title;
  return L"HDZero";
}

// The channel of the plan on show that a signal at mhz, width_mhz wide, sits on (within 5 MHz), or "" for none: DJI
// gives the same frequency another number in another mode, so a signal 30 MHz or wider is on a wide one.
std::wstring channel_on(const Settings &st, double mhz, double width_mhz) {
  const bool wide = width_mhz >= 30.0;
  const TickCh *best = nullptr;
  double bd = 5.0;
  for (const auto &c : tick_channels(st)) {
    if (st.spec_system >= 1 && st.spec_system <= 3 && c.wide != wide) continue;
    const double d = std::fabs(c.mhz - mhz);
    if (d < bd) {
      bd = d;
      best = &c;
    }
  }
  return best ? best->name : std::wstring();
}

// Is anything of the sweep's picture on the air at mhz?
bool signal_at(const js::Value *signals, double mhz) {
  if (!signals) return false;
  for (size_t i = 0; i < signals->size(); i++) {
    const js::Value &s = signals->at(i);
    const double l = s.find("lo_mhz") ? s.find("lo_mhz")->d() : 0;
    const double h = s.find("hi_mhz") ? s.find("hi_mhz")->d() : 0;
    if (mhz >= l - 1.0 && mhz <= h + 1.0) return true;
  }
  return false;
}

struct App {
  HWND hwnd = nullptr;
  host::RadioHost radio;
  Ui ui;
  Theme theme;
  Settings st;

  RECT client{};
  int page = 0;
  int side_scroll = 0;
  int side_content = 0;  // px of sidebar content, measured while painting
  int log_scroll = 0;

  HDC back = nullptr;
  HBITMAP back_bmp = nullptr;
  int back_w = 0, back_h = 0;

  // the picture: a 32-bit top-down DIB the decoder's frames are copied into
  HDC dib_dc = nullptr;
  HBITMAP dib_bmp = nullptr;
  void *dib_bits = nullptr;
  int dib_w = 0, dib_h = 0;
  int vid_w = 0, vid_h = 0;

  int mx_cache = 0, my_cache = 0;
  bool mouse_down = false;

  bool applied = false;  // settings pushed to a freshly opened radio
  bool scanning = false;  // a scan is under way: its end tunes to a pilot of its own
  uint64_t drawn = 0;
  double fps_t0 = 0;
  uint64_t fps_n = 0;
  double fps = 0;
  double last_status_s = 0;
  std::wstring banner;  // transient message
  double banner_s = 0;
  bool swept = false;
  bool autostart = false;   // --open: press "open adapter" once the window is up
  double autowatch = 0.0;   // --watch <MHz>: tune there as soon as the radio is open
  bool autotest = false;    // --test: run the synthetic stream test once the radio is open
  bool autoscan = false;    // --scan: scan once the radio is open and its settings are applied
  std::string exe_dir;

  bool fullscreen = false;  // picture-only mode: no title bar, no toolbar, no sidebar, no status line
  RECT fs_rect{};
  LONG fs_style = 0;

  js::Value status;
  std::string cur_freq_text;
};

double now_s() {
  static LARGE_INTEGER f{};
  static LARGE_INTEGER t0{};
  if (!f.QuadPart) {
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
  }
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  return double(t.QuadPart - t0.QuadPart) / double(f.QuadPart);
}

std::string exe_dir() {
  char buf[MAX_PATH];
  GetModuleFileNameA(nullptr, buf, MAX_PATH);
  std::string p(buf);
  const size_t slash = p.find_last_of("\\/");
  return slash == std::string::npos ? std::string(".") : p.substr(0, slash);
}

// ---------------------------------------------------------------- settings

void load_settings(Settings &s, const std::string &dir) {
  FILE *f = std::fopen((dir + "\\fpvDROID.ini").c_str(), "rb");
  if (!f) return;
  char line[256];
  while (std::fgets(line, sizeof line, f)) {
    char key[64] = {0};
    double v = 0;
    if (std::sscanf(line, "%63[^=]=%lf", key, &v) != 2) continue;
    const std::string k(key);
    if (k == "channel") s.channel = int(v);
    else if (k == "kind") s.kind = int(v);
    else if (k == "rate") s.rate = int(v);
    else if (k == "gain") s.gain_db = v;
    else if (k == "diversity") s.diversity = int(v);
    else if (k == "offset") s.offset = v != 0;
    else if (k == "osd") s.osd = v != 0;
    else if (k == "comb") s.comb = v != 0;
    else if (k == "smooth") s.smooth = v != 0;
    else if (k == "strips") s.strips = v != 0;
    else if (k == "conceal") s.conceal = v != 0;
    else if (k == "app_gain") s.app_gain = v != 0;
    else if (k == "blind_spot") s.blind_spot = v != 0;
    else if (k == "span_lo") s.span_lo = v;
    else if (k == "span_hi") s.span_hi = v;
    else if (k == "spec_system") s.spec_system = int(v);
    else if (k == "spec_band") s.spec_band = int(v);
    else if (k == "page") s.page = int(v);
  }
  std::fclose(f);
  const int n = int(kp::fpv_channels().size());
  if (s.channel < 0 || s.channel >= n) s.channel = 0;
}

void save_settings(const Settings &s, const std::string &dir) {
  FILE *f = std::fopen((dir + "\\fpvDROID.ini").c_str(), "wb");
  if (!f) return;
  std::fprintf(f, "channel=%d\nkind=%d\nrate=%d\n", s.channel, s.kind, s.rate);
  std::fprintf(f, "gain=%.2f\ndiversity=%d\n", s.gain_db, s.diversity);
  std::fprintf(f, "offset=%d\nosd=%d\ncomb=%d\nsmooth=%d\nstrips=%d\nconceal=%d\n", int(s.offset), int(s.osd),
               int(s.comb), int(s.smooth), int(s.strips), int(s.conceal));
  std::fprintf(f, "app_gain=%d\nblind_spot=%d\n", int(s.app_gain), int(s.blind_spot));
  std::fprintf(f, "span_lo=%.0f\nspan_hi=%.0f\nspec_system=%d\nspec_band=%d\npage=%d\n", s.span_lo,
               s.span_hi, s.spec_system, s.spec_band, s.page);
  std::fclose(f);
}

// ---------------------------------------------------------------- radio glue

kp::PictureOpts picture_of(const Settings &s) {
  kp::PictureOpts p;
  p.comb = s.comb;
  p.smooth_lines = s.smooth;
  p.strips = s.strips;
  return p;
}

void apply_settings(App &a) {
  a.radio.set_picture(picture_of(a.st));
  a.radio.set_gain(a.st.gain_db);
  a.radio.set_offset(a.st.offset);
  a.radio.set_diversity(a.st.diversity);
  a.radio.set_osd(a.st.osd);
  a.radio.set_conceal(a.st.conceal);
  a.radio.set_app_gain(a.st.app_gain);
  a.radio.set_blind_spot(a.st.blind_spot);
  a.radio.set_rate(a.st.rate);
}

double channel_mhz(const Settings &s) {
  const auto &ch = kp::fpv_channels();
  return ch[size_t(s.channel) % ch.size()].mhz;
}

std::wstring channel_name(const Settings &s) {
  const auto &ch = kp::fpv_channels();
  return ui_w(ch[size_t(s.channel) % ch.size()].name);
}

kp::Kind kind_of(const Settings &s) { return s.kind == 1 ? kp::Kind::Hdz : kp::Kind::Analog; }

// Defined below with the rest of the tuning helpers: 守频 and 扫描 start from the table's frequency, whatever the
// readout may be holding from a scan that measured one.
double table_mhz(const Settings &s);

void say(App &a, const std::wstring &text) {
  a.banner = text;
  a.banner_s = now_s();
}

void watch_now(App &a) {
  if (!a.radio.open()) {
    say(a, L"适配器未打开");
    return;
  }
  a.st.tuned_mhz = 0;  // the table's frequency again
  a.radio.watch(table_mhz(a.st), kind_of(a.st));
  a.page = 0;
  say(a, std::wstring(L"守频 ") + channel_name(a.st));
}

void scan_now(App &a) {
  if (!a.radio.open()) {
    say(a, L"适配器未打开");
    return;
  }
  a.radio.scan(table_mhz(a.st), kind_of(a.st));
  a.scanning = false;
  say(a, L"扫描中…");
}

// ---------------------------------------------------------------- drawing

void ensure_back(App &a, int w, int h) {
  if (a.back && a.back_w == w && a.back_h == h) return;
  if (a.back_bmp) {
    DeleteObject(a.back_bmp);
    a.back_bmp = nullptr;
  }
  if (a.back) {
    DeleteDC(a.back);
    a.back = nullptr;
  }
  HDC screen = GetDC(a.hwnd);
  a.back = CreateCompatibleDC(screen);
  a.back_bmp = CreateCompatibleBitmap(screen, w, h);
  SelectObject(a.back, a.back_bmp);
  ReleaseDC(a.hwnd, screen);
  a.back_w = w;
  a.back_h = h;
}

void pill(App &a, HDC dc, int x, int y, const std::wstring &text, COLORREF fg, COLORREF bg) {
  const int w = ui_text_w(dc, text, 12) + 16;
  RECT r{x, y, x + w, y + 20};
  ui_round(dc, r, 3, bg, bg);
  ui_text_in(dc, r, text, 12, fg, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

std::wstring fmt(const wchar_t *f, ...) {
  wchar_t buf[512];
  va_list ap;
  va_start(ap, f);
  _vsnwprintf_s(buf, 512, _TRUNCATE, f, ap);
  va_end(ap);
  return std::wstring(buf);
}

// ---------------------------------------------------------------- what is watched
//
// The panel, the HUD and the status bar say what is being watched, and that is not always the channel the last click
// chose: a scan ends by watching the pilot it found (radio/pilots.cpp: watch_after_scan), and a row of "发现" tunes to
// the frequency the scan measured — 5658.29 for Raceband R1, say. tuned_mhz keeps the frequency actually watched (0:
// the table channel's), so the readout and the radio agree.

double table_mhz(const Settings &s) {
  const auto &ch = kp::fpv_channels();
  return ch[size_t(s.channel) % ch.size()].mhz;
}

double tuned_mhz(const Settings &s) { return s.tuned_mhz > 0 ? s.tuned_mhz : table_mhz(s); }

// The nearest table channel to mhz, or -1 when none is within 1 MHz: the chip to light up.
int nearest_channel(double mhz) {
  const auto &ch = kp::fpv_channels();
  int best = -1;
  double bd = 1.0;
  for (size_t i = 0; i < ch.size(); i++) {
    const double d = std::fabs(ch[i].mhz - mhz);
    if (d < bd) {
      bd = d;
      best = int(i);
    }
  }
  return best;
}

// HDZero's name for mhz, or "HDZ" when it sits on none of its channels.
std::wstring hdz_name(double mhz) {
  for (const auto &c : kp::kHdzChannels)
    if (std::fabs(c.hz / 1e6 - mhz) < 1.0) return ui_w(c.name);
  return L"HDZ";
}

std::wstring tuned_name(const Settings &s) { return s.kind == 1 ? hdz_name(tuned_mhz(s)) : channel_name(s); }

// Show mhz as what is watched: the chips light the nearest table channel (none of them for an HDZero watch).
void set_tuned(App &a, double mhz, int kind) {
  a.st.tuned_mhz = mhz;
  a.st.kind = kind;
  if (kind == 0) {
    const int i = nearest_channel(mhz);
    if (i >= 0) a.st.channel = i;
  }
}

// Follow the radio. Without this a scan that locks onto a pilot leaves the readout naming the channel it started
// from — the picture is there, so it looks as if nothing switched. Every frame that is cheap: status() is a snapshot.
void follow_radio(App &a) {
  if (!a.radio.open()) return;
  const js::Value st = a.radio.status();
  const std::string mode = st.find("mode") ? st.find("mode")->s() : "idle";
  if (mode == "scan") {
    a.scanning = true;
    return;
  }
  if (mode != "watch") return;
  const double mhz = st.find("watch_hz") ? st.find("watch_hz")->d() / 1e6 : 0;
  if (mhz <= 0) return;
  const int kind = (st.find("kind") && st.find("kind")->s() == "hdzero") ? 1 : 0;
  if (std::fabs(mhz - tuned_mhz(a.st)) < 0.05 && kind == a.st.kind) {
    a.scanning = false;
    return;
  }
  set_tuned(a, mhz, kind);
  if (a.scanning) {  // the scan's own pick: say what it found, and go back to the picture
    a.scanning = false;
    a.page = 0;
    say(a, fmt(L"扫描到 %s %.1f MHz，已守频", tuned_name(a.st).c_str(), mhz));
  }
  InvalidateRect(a.hwnd, nullptr, FALSE);
}

void ensure_dib(App &a, int w, int h) {
  if (a.dib_dc && a.dib_w == w && a.dib_h == h && a.dib_bits) return;
  if (a.dib_bmp) {
    DeleteObject(a.dib_bmp);
    a.dib_bmp = nullptr;
    a.dib_bits = nullptr;
  }
  if (a.dib_dc) {
    DeleteDC(a.dib_dc);
    a.dib_dc = nullptr;
  }
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof bi.bmiHeader;
  bi.bmiHeader.biWidth = w;
  bi.bmiHeader.biHeight = -h;  // top-down: the decoder's line 0 is the top
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  HDC screen = GetDC(a.hwnd);
  a.dib_dc = CreateCompatibleDC(screen);
  a.dib_bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &a.dib_bits, nullptr, 0);
  SelectObject(a.dib_dc, a.dib_bmp);
  ReleaseDC(a.hwnd, screen);
  a.dib_w = w;
  a.dib_h = h;
}

// Colour bars behind the picture: something to look at, and a check that the
// DIB, the scaling and the window all work before any adapter is opened.
void paint_bars(App &a, HDC dc, const RECT &area) {
  static const COLORREF bars[7] = {RGB(196, 196, 196), RGB(196, 196, 40), RGB(40, 196, 196), RGB(40, 196, 40),
                                   RGB(196, 40, 196), RGB(196, 40, 40), RGB(40, 40, 196)};
  const int w = area.right - area.left, h = area.bottom - area.top;
  if (w <= 0 || h <= 0) return;
  const int bh = h * 2 / 3;
  for (int i = 0; i < 7; i++) {
    RECT r{area.left + w * i / 7, area.top, area.left + w * (i + 1) / 7, area.top + bh};
    ui_fill(dc, r, bars[i]);
  }
  RECT low{area.left, area.top + bh, area.right, area.bottom};
  ui_fill(dc, low, RGB(18, 18, 20));
  for (int i = 0; i < 7; i++) {
    RECT r{area.left + w * i / 7, area.top + bh, area.left + w * (i + 1) / 7, area.top + bh + (h - bh) / 3};
    ui_fill(dc, r, bars[6 - i]);
  }
}

// The picture page: the decoded frames, or the bars until one arrives.
void paint_picture(App &a, HDC dc, const RECT &area) {
  ui_fill(dc, area, a.theme.video_bg);

  host::FrameBuffer &fb = a.radio.frames();
  {
    std::lock_guard<std::mutex> lk(fb.m);
    if (fb.seq != a.drawn && fb.w > 0 && fb.h > 0 && !fb.px.empty()) {
      ensure_dib(a, fb.w, fb.h);
      if (a.dib_bits) std::memcpy(a.dib_bits, fb.px.data(), size_t(fb.w) * fb.h * 4);
      a.vid_w = fb.w;
      a.vid_h = fb.h;
      a.drawn = fb.seq;
      a.fps_n++;
    }
  }

  RECT target = area;
  if (a.vid_w > 0 && a.vid_h > 0 && a.dib_dc) {
    const double scale = std::min(double(area.right - area.left) / a.vid_w,
                                  double(area.bottom - area.top) / a.vid_h);
    const int w = std::max(1, int(a.vid_w * scale)), h = std::max(1, int(a.vid_h * scale));
    const int x = area.left + ((area.right - area.left) - w) / 2;
    const int y = area.top + ((area.bottom - area.top) - h) / 2;
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    StretchBlt(dc, x, y, w, h, a.dib_dc, 0, 0, a.vid_w, a.vid_h, SRCCOPY);
    target = RECT{x, y, x + w, y + h};
  } else {
    paint_bars(a, dc, area);
    ui_text_in(dc, area, L"无信号 — 打开适配器后按「扫描」或「守频」", 18, RGB(240, 240, 240),
               DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  }

  // HUD
  const js::Value st = a.radio.status();
  const js::Value *video = st.find("video");
  const std::string mode = st.find("mode") ? st.find("mode")->s() : "idle";
  std::wstring hud = fmt(L"%s  %.1f MHz  %s", tuned_name(a.st).c_str(), tuned_mhz(a.st),
                         kind_of(a.st) == kp::Kind::Hdz ? L"HDZero" : L"模拟");
  std::wstring line2 = ui_w(mode);
  if (st.find("chip")) line2 += L"  " + ui_w(st.find("chip")->s());
  if (st.find("snr_db") && st.find("snr_db")->d(-1) >= 0) line2 += fmt(L"  SNR %.1f dB", st.find("snr_db")->d());
  std::wstring line3;
  bool locked = false;
  if (video) {
    locked = video->find("locked") && video->find("locked")->flag();
    line3 = fmt(L"视频 %s  %s  %.1f fps", locked ? L"锁定" : L"未锁定",
                ui_w(video->find("std") ? video->find("std")->s() : "").c_str(),
                video->find("fps") ? video->find("fps")->d() : 0.0);
    if (video->find("colour") && video->find("colour")->flag()) line3 += L"  彩色";
  }
  int box_w = ui_text_w(dc, hud, 15, true);
  box_w = std::max(box_w, ui_text_w(dc, line2, 12));
  if (!line3.empty()) box_w = std::max(box_w, ui_text_w(dc, line3, 12));
  RECT plate{target.left + 4, target.top + 4, target.left + 12 + box_w + 10,
             target.top + 4 + (line3.empty() ? 48 : 68)};
  ui_fill(dc, plate, RGB(12, 14, 18));
  ui_text(dc, target.left + 12, target.top + 6, hud, 15, RGB(240, 244, 250), true);
  ui_text(dc, target.left + 12, target.top + 30, line2, 12, RGB(200, 210, 222));
  if (!line3.empty())
    ui_text(dc, target.left + 12, target.top + 48, line3, 12,
            locked ? RGB(150, 226, 176) : RGB(214, 160, 150));
  if (a.vid_w > 0) {
    const std::wstring res = fmt(L"%d x %d", a.vid_w, a.vid_h);
    ui_text(dc, target.right - ui_text_w(dc, res, 12) - 10, target.bottom - 24, res, 12, RGB(150, 160, 172));
  }
}

void paint_spectrum(App &a, HDC dc, const RECT &area) {
  ui_fill(dc, area, RGB(12, 14, 18));
  RECT plot{area.left + 44, area.top + 34, area.right - 12, area.bottom - 48};
  if (plot.right <= plot.left + 20 || plot.bottom <= plot.top + 20) return;

  const js::Value sp = a.radio.spectrum();
  const double lo = a.st.span_lo, hi = a.st.span_hi;
  const js::Value *db = sp.find("db");
  const double first = sp.find("first_mhz") ? sp.find("first_mhz")->d() : lo;
  const double bin = sp.find("bin_mhz") ? sp.find("bin_mhz")->d() : 0;
  const int n = db ? int(db->size()) : 0;

  // frame and dB grid
  for (int g = 0; g <= 4; g++) {
    const int y = plot.bottom - (plot.bottom - plot.top) * g / 4;
    RECT line{plot.left, y, plot.right, y + 1};
    ui_fill(dc, line, RGB(30, 34, 40));
    const std::wstring lab = fmt(L"%d", g * 10);
    ui_text(dc, plot.left - 8 - ui_text_w(dc, lab, 11), y - 7, lab, 11, a.theme.dim);
  }
  {
    // header row, right aligned: "dB（噪声底以上）   <n> 遍"
    const std::wstring cap = L"dB（噪声底以上）";
    const int sweeps = sp.find("sweeps") ? int(sp.find("sweeps")->d()) : 0;
    const std::wstring cnt = fmt(L"%d 遍", sweeps);
    const int cw = ui_text_w(dc, cap, 11), nw = ui_text_w(dc, cnt, 11);
    ui_text(dc, plot.right - nw, area.top + 6, cnt, 11, a.theme.dim);
    ui_text(dc, plot.right - nw - 16 - cw, area.top + 6, cap, 11, a.theme.dim);
  }

  // spectrum area
  if (n > 0 && bin > 0) {
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(90, 200, 255));
    HGDIOBJ old = SelectObject(dc, pen);
    POINT prev{};
    bool have = false;
    const double span = hi - lo;
    for (int i = 0; i < n; i++) {
      const js::Value &v = db->at(size_t(i));
      const double f = first + bin * i;
      if (f < lo || f > hi) {
        have = false;
        continue;
      }
      const int x = plot.left + int((f - lo) / span * (plot.right - plot.left));
      const double d = v.type == js::Value::Num ? v.d() : 0.0;
      const double frac = d / 40.0;
      const int y = plot.bottom - int((frac < 0 ? 0 : (frac > 1 ? 1 : frac)) * (plot.bottom - plot.top));
      if (have) {
        MoveToEx(dc, prev.x, prev.y, nullptr);
        LineTo(dc, x, y);
      }
      prev = POINT{x, y};
      have = true;
    }
    SelectObject(dc, old);
    DeleteObject(pen);
  }

  // channel ticks: the analog bands', or a digital system's channels when one is picked on the sidebar
  const js::Value *signals = sp.find("signals");
  std::vector<TickCh> ticks = tick_channels(a.st);
  /* fpv_channels() lists a band at a time (all of A, then B, E, F, R, L), not by
   * frequency, so a left-to-right "keep this much clear" test compared each
   * label against a neighbour that could be 200 MHz away -- and dropped most of
   * the plan as already covered. Sort first, then the ticks really do walk the
   * axis in one direction. */
  std::sort(ticks.begin(), ticks.end(),
            [](const TickCh &a, const TickCh &b) { return a.mhz < b.mhz; });
  /* Horizontal labels, always: they read left to right in one pass, and this is
   * a frequency ruler, not a table.
   *
   * The analog plan puts 48 channels on a ~830 px axis (17 px each) while a
   * two-character label needs ~17 px, and it packs four of them into the 15 MHz
   * around 5730 as well, so one row cannot hold the plan. Two rows can, if the
   * labels fill the top row left to right and only drop to the second row where
   * the top one is already taken -- which is also what keeps the sparse parts of
   * any plan (HDZero's L1-L8, DJI's three O3 channels) on a single tidy line
   * instead of zig-zagging between rows for no reason. A label is skipped only
   * when both rows are full, and by then the axis really is out of room. */
  /* Three rows under the axis, in 8 px type: a label that goes above the plot reads
   * as detached from its tick, and on the analog plan only one or two ever would,
   * so every label stays under the ruler. */
  /* 8 px type only where the whole analog plan is on show; a band or a digital
   * system has room for the 9 px the rest of the app uses. */
  const int fsz = (a.st.spec_system == 0 && a.st.spec_band < 0) ? 8 : 9;
  /* 8 px letters at 1 px of air still read apart; 9 px ones need three, or a
   * wide marker such as DJI's 40M runs into the channel number beside it. */
  const int gap = fsz <= 8 ? 1 : 3;
  int last_x[3] = {-4096, -4096, -4096};
  int rows_used = 0;
  for (const auto &t : ticks) {
    if (t.mhz < lo || t.mhz > hi) continue;
    const int x = plot.left + int((t.mhz - lo) / (hi - lo) * (plot.right - plot.left));
    const bool lit = signal_at(signals, t.mhz);
    RECT tick{x, plot.top, x + 1, plot.bottom};
    ui_fill(dc, tick, lit ? RGB(92, 116, 132) : RGB(50, 58, 68));
    const COLORREF tc = lit ? RGB(160, 215, 245) : RGB(132, 143, 156);
    const int tw = ui_text_w(dc, t.name, fsz);
    int lx = x - tw / 2;
    if (lx < plot.left) lx = plot.left;
    if (lx + tw > plot.right) lx = plot.right - tw;
    /* Two pixels of air between labels is enough to read them apart, and every
     * pixel of slack here is another channel that fits. A label that collides on
     * the top row moves down to the free one instead of being dropped: DJI's
     * wide "40M" marker sits right where the next channel number would go, and
     * losing CH2 there looks like the plan itself is missing a channel. */
    /* A label that collides on its row tries to slide a few pixels instead of
     * giving up: on the analog plan two channels 2 MHz apart ask for the same
     * spot, and four pixels of sideways give is the difference between showing
     * both and dropping one. The tick still marks the exact frequency. */
    static const int kShift[5] = {0, -3, 3, -6, 6};
    int row = -1;
    for (int r = 0; r < 3 && row < 0; r++)
      for (int k = 0; k < 5; k++) {
        int c = lx + kShift[k];
        if (c < plot.left) c = plot.left;
        if (c + tw > plot.right) c = plot.right - tw;
        if (c - last_x[r] >= gap) {
          row = r;
          lx = c;
          break;
        }
      }
    if (row >= 0) {
      ui_text(dc, lx, plot.bottom + 2 + row * 10, t.name, fsz, tc);
      last_x[row] = lx + tw;
      if (row > rows_used) rows_used = row;
    }
  }
  if (const wchar_t *ti = tick_title(a.st); ti && *ti)
    ui_text(dc, plot.left, area.top + 6, std::wstring(L"刻度 ") + ti, 11, a.theme.dim);

  // signals heard
  if (signals) {
    for (size_t i = 0; i < signals->size(); i++) {
      const js::Value &s = signals->at(i);
      const double slo = s.find("lo_mhz") ? s.find("lo_mhz")->d() : 0;
      const double shi = s.find("hi_mhz") ? s.find("hi_mhz")->d() : 0;
      if (shi < lo || slo > hi) continue;
      const int x0 = plot.left + int((std::max(slo, lo) - lo) / (hi - lo) * (plot.right - plot.left));
      const int x1 = plot.left + int((std::min(shi, hi) - lo) / (hi - lo) * (plot.right - plot.left));
      const std::string kind = s.find("kind") ? s.find("kind")->s() : "";
      COLORREF c = RGB(120, 130, 150);
      if (kind == "dji") c = RGB(240, 140, 90);
      else if (kind == "hdzero" || kind == "hdzero_narrow") c = RGB(120, 220, 255);
      else if (kind == "digital") c = RGB(180, 160, 250);
      else if (kind == "wifi") c = RGB(120, 200, 140);
      RECT band{x0, plot.top, std::max(x1, x0 + 2), plot.top + 4};
      ui_fill(dc, band, c);
      std::wstring lab = ui_w(s.find("label") ? s.find("label")->s() : "");
      if (const std::wstring ch = channel_on(a.st, (slo + shi) / 2, shi - slo); !ch.empty()) lab += L" " + ch;
      if (x1 - x0 > 24) ui_text(dc, x0 + 2, plot.top + 6, lab, 10, c);
    }
  }

  // the step being taken
  if (sp.find("at_mhz") && sp.find("at_mhz")->d() > 0) {
    const double at = sp.find("at_mhz")->d();
    if (at >= lo && at <= hi) {
      const int x = plot.left + int((at - lo) / (hi - lo) * (plot.right - plot.left));
      RECT mark{x, plot.top, x + 1, plot.bottom};
      ui_fill(dc, mark, a.theme.warn);
    }
  }

  // axis labels
  const int axis_y = plot.bottom + 14 + rows_used * 10;
  ui_text(dc, plot.left - 6, axis_y, fmt(L"%.0f", lo), 11, a.theme.dim);
  const std::wstring right = fmt(L"%.0f MHz", hi);
  ui_text(dc, plot.right - ui_text_w(dc, right, 11), axis_y, right, 11, a.theme.dim);
  if (!a.radio.open())
    ui_text_in(dc, area, L"适配器未打开", 16, a.theme.dim, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void paint_log(App &a, HDC dc, const RECT &area) {
  ui_fill(dc, area, RGB(12, 14, 18));
  auto lines = a.radio.log_tail(400);
  const int lh = 18;
  const int rows = (area.bottom - area.top) / lh;
  const int from = std::max(0, int(lines.size()) - rows - a.log_scroll);
  int y = area.top + 4;
  for (int i = from; i < int(lines.size()) && y < area.bottom - lh; i++, y += lh) {
    const auto &l = lines[size_t(i)];
    COLORREF c = l.level >= 2 ? a.theme.bad : (l.level == 1 ? a.theme.warn : RGB(178, 186, 198));
    ui_text(dc, area.left + 8, y, ui_w(l.text), 12, c);
  }
  if (lines.empty())
    ui_text_in(dc, area, L"还没有日志。打开适配器后这里会显示射频与解码的进展。", 14, a.theme.dim,
               DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

// ---------------------------------------------------------------- sidebar

int section(HDC dc, const Theme &t, int x, int y, int w, const wchar_t *title) {
  ui_text(dc, x, y, title, 13, t.dim, true);
  RECT line{x, y + 20, x + w, y + 21};
  ui_fill(dc, line, t.line);
  return y + 28;
}

void paint_sidebar(App &a, HDC dc, const RECT &side) {
  Ui &ui = a.ui;
  ui_fill(dc, side, a.theme.panel);
  RECT edge{side.left, side.top, side.left + 1, side.bottom};
  ui_fill(dc, edge, a.theme.line);

  // the wheel scrolls this panel by starting the layout higher up; everything below -- drawing and the hit tests
  // alike -- then works in one set of screen coordinates, so a scrolled control is clickable where it is seen
  const int view_h = (side.bottom - side.top) - 12;
  a.side_scroll = std::clamp(a.side_scroll, 0, std::max(0, a.side_content - view_h + 8));

  const int saved_dc = SaveDC(dc);
  IntersectClipRect(dc, side.left + 1, side.top, side.right, side.bottom);

  const int x = side.left + 14;
  const int w = (side.right - side.left) - 28;
  int y = side.top + 12 - a.side_scroll;

  // adapter
  y = section(dc, a.theme, x, y, w, L"适配器");
  {
    const bool open = a.radio.open();
    const bool busy = a.radio.opening();
    RECT b{x, y, x + w / 2 - 4, y + 30};
    std::wstring label = open ? L"关闭适配器" : (busy ? L"正在打开…" : L"打开适配器");
    if (ui_button(ui, b, label, open, !busy)) {
      if (open) {
        a.radio.close();
        a.applied = false;
        say(a, L"适配器已关闭");
      } else {
        a.radio.open_async();
        say(a, L"正在打开适配器…");
      }
    }
    RECT b2{b.right + 8, y, x + w, y + 30};
    if (ui_button(ui, b2, L"OSD 字体", false, open)) {
      std::string why;
      if (a.radio.load_osd_font(a.exe_dir + "\\assets\\osd\\BTFL_000.bmp", &why))
        say(a, L"HDZero OSD 字体已载入");
      else
        say(a, ui_w(why));
    }
    y += 36;
    std::wstring state = open ? L"已连接" : (busy ? L"打开中" : L"未连接");
    const js::Value st = a.radio.status();
    if (open) {
      state += L" · ";
      // The die reports 8822B (SYS_CFG2 chip-id 0x0a) and devourer passes that through, but Realtek sells this
      // package as RTL8812BU: Windows' own driver lists it as "Realtek 8812BU Wireless LAN 802.11ac USB NIC" for the
      // same 0bda:b812. Show the name on the box; the die's stays in the log.
      std::string chip = st.find("chip") ? st.find("chip")->s() : "RTL8812BU";
      if (chip == "RTL8822B") chip = "RTL8812BU";
      state += ui_w(chip);
      if (st.find("usb3") && st.find("usb3")->flag()) state += L" · USB3";
      else state += L" · USB2";
      if (st.find("dead") && st.find("dead")->flag()) state += L" · 已断流";
    }
    ui_text(dc, x, y, state, 12, open ? a.theme.ok : a.theme.dim);
    y += 20;
    const std::string err = a.radio.error();
    if (!err.empty()) {
      ui_text_in(dc, RECT{x, y, x + w, y + 34}, ui_w(err), 11, a.theme.bad, DT_LEFT | DT_WORDBREAK);
      y += 36;
    }
    // Driver plumbing on demand, one UAC each: "重装驱动" installs or rebinds the
    // bundled WinUSB package (DriverVer 2099) so a fresh machine never needs
    // Zadig; "删除驱动" uninstalls it and hands the adapter back to the Realtek
    // net driver.
    y += 2;
    RECT b3{x, y, x + w / 2 - 4, y + 28};
    if (ui_button(ui, b3, L"重装驱动", false, true, 12)) {
      if (a.radio.run_tool(L"fix-driver.ps1"))
        say(a, L"已申请管理员权限：脚本会装上内置的 WinUSB 驱动并重绑，完成后点「打开适配器」");
      else
        say(a, L"驱动脚本没能启动：确认 zip 整个解压，并在 UAC 上点「是」");
    }
    RECT b4{b3.right + 8, y, x + w, y + 28};
    if (ui_button(ui, b4, L"删除驱动", false, true, 12)) {
      if (a.radio.open()) {
        a.radio.close();
        a.applied = false;
      }
      if (a.radio.run_tool(L"remove-driver.ps1"))
        say(a, L"已申请管理员权限删除驱动：删完适配器回到网卡模式，重新插拔一次即可");
      else
        say(a, L"驱动脚本没能启动：确认 zip 整个解压，并在 UAC 上点「是」");
    }
    y += 34;
  }

  // what the Spectrum tab marks: its ticks are the analog bands' or a digital system's channels
  y = section(dc, a.theme, x, y, w, L"频谱刻度");
  {
    const wchar_t *names[5] = {L"模拟", L"V1V2", L"O3", L"O4", L"HDZ"};
    const int half = (w - 8) / 2;
    for (int i = 0; i < 5; i++) {
      const int col = i % 2, row = i / 2;
      RECT r{x + col * (half + 8), y + row * 26, x + col * (half + 8) + half, y + row * 26 + 22};
      if (ui_chip(ui, r, names[i], a.st.spec_system == i)) {
        a.st.spec_system = i;
        say(a, std::wstring(L"频谱刻度：") + names[i]);
      }
    }
    y += 3 * 26;
    /* Analog's bands, as the Android app's row over the plot: pick one and the
     * tab marks just its eight channels on an unchanged, full-span axis. */
    if (a.st.spec_system == 0) {
      const wchar_t *bn[7] = {L"全部", L"R", L"F", L"A", L"B", L"E", L"L"};
      const int cw = (w - 6 * 4) / 7;
      for (int i = 0; i < 7; i++) {
        RECT r{x + i * (cw + 4), y, x + i * (cw + 4) + cw, y + 22};
        if (ui_chip(ui, r, bn[i], a.st.spec_band == i - 1)) {
          a.st.spec_band = i - 1;
          say(a, i == 0 ? L"刻度：全部波段" : std::wstring(L"刻度：") + bn[i] + L" 波段");
        }
      }
      y += 26;
    }
    ui_text(dc, x, y, L"只改频谱页刻度", 10, a.theme.dim);
    y += 16;
    ui_text(dc, x, y, L"HDZ = HDZero", 10, a.theme.dim);
    y += 16;
  }

  // modes
  y = section(dc, a.theme, x, y, w, L"模式");
  {
    const int bw = (w - 8) / 3;
    RECT r1{x, y, x + bw, y + 28}, r2{x + bw + 4, y, x + 2 * bw + 4, y + 28},
        r3{x + 2 * bw + 8, y, x + w, y + 28};
    if (ui_button(ui, r1, L"扫描")) scan_now(a);
    if (ui_button(ui, r2, L"守频")) watch_now(a);
    if (ui_button(ui, r3, L"空闲")) {
      a.radio.idle();
      say(a, L"已空闲");
    }
    y += 34;
    RECT r4{x, y, x + bw, y + 26}, r5{x + bw + 4, y, x + 2 * bw + 4, y + 26},
        r6{x + 2 * bw + 8, y, x + w, y + 26};
    if (ui_button(ui, r4, L"频谱扫描", a.page == 1)) {
      a.page = 1;
      a.radio.sweep(a.st.span_lo, a.st.span_hi);
      a.radio.want_spectrum(true, a.st.span_lo, a.st.span_hi);
      say(a, L"正在扫描频谱");
    }
    if (ui_button(ui, r5, L"停止扫描")) {
      a.radio.idle();
      a.radio.want_spectrum(false, a.st.span_lo, a.st.span_hi);
      say(a, L"已停止");
    }
    RECT r6b = r6;
    if (ui_button(ui, r6b, L"测试流")) {
      a.radio.stream_test(a.st.rate, 5.0);
      say(a, L"测试 5 秒数据流");
    }
    y += 32;
  }

  // findings
  const js::Value st = a.radio.status();
  const js::Value *pilots = st.find("pilots");
  y = section(dc, a.theme, x, y, w, L"发现");
  {
    if (!pilots || pilots->size() == 0) {
      ui_text(dc, x, y, st.find("mode") && std::string(st.find("mode")->s()) == "scan" ? L"扫描中…" : L"暂无（先扫描）",
              12, a.theme.dim);
      y += 20;
    } else {
      const size_t n = std::min<size_t>(pilots->size(), 5);
      for (size_t i = 0; i < n; i++) {
        const js::Value &p = pilots->at(i);
        RECT row{x, y, x + w, y + 22};
        const bool hot = ui.hover(row);
        if (hot) ui_fill(dc, row, a.theme.panel2);
        const std::string kind = p.find("kind") ? p.find("kind")->s() : "analog";
        const std::wstring text =
            fmt(L"%s  %.0f MHz  %s  %.0f dB", ui_w(p.find("name") ? p.find("name")->s() : "").c_str(),
                p.find("mhz") ? p.find("mhz")->d() : 0.0, kind == "hdzero" ? L"HDZero" : L"模拟",
                p.find("snr") ? p.find("snr")->d() : 0.0);
        ui_text(dc, x + 2, y + 3, text, 12, hot ? a.theme.accent : a.theme.text);
        if (ui.take_click(row) && a.radio.open()) {
          const double mhz = p.find("mhz") ? p.find("mhz")->d() : 0;
          set_tuned(a, mhz, kind == "hdzero" ? 1 : 0);
          a.radio.watch(mhz, kind_of(a.st));
          a.page = 0;
          say(a, fmt(L"守频 %s %.1f MHz", tuned_name(a.st).c_str(), mhz));
        }
        y += 22;
      }
    }
  }

  // channels
  y = section(dc, a.theme, x, y, w, L"频道");
  {
    const auto &chs = kp::fpv_channels();
    const int per = 8;
    const int cw = (w - 22) / per;
    int i = 0;
    char band = 0;
    for (const auto &c : chs) {
      const int col = i % per;
      const int row = i / per;
      if (col == 0) band = c.name[0];
      const int cx = x + 18 + col * (cw + 2);
      const int cy = y + row * 24;
      if (col == 0) ui_text(dc, x, cy + 3, std::wstring(1, wchar_t(band)), 12, a.theme.dim, true);
      RECT r{cx, cy, cx + cw - 2, cy + 20};
      const bool active = int(&c - chs.data()) == a.st.channel;
      if (ui_chip(ui, r, ui_w(c.name), active)) {
        a.st.channel = int(&c - chs.data());
        a.st.tuned_mhz = 0;  // the chip's own frequency, not a scan's measurement
        if (a.radio.open() && (st.find("mode") && std::string(st.find("mode")->s()) == "watch")) watch_now(a);
      }
      i++;
    }
    y += ((int(chs.size()) + per - 1) / per) * 24 + 4;
  }

  // picture
  y = section(dc, a.theme, x, y, w, L"画面");
  {
    const int half = (w - 10) / 2;
    RECT r1{x, y, x + half, y + 22}, r2{x + half + 10, y, x + w, y + 22};
    bool a1 = a.st.comb, a2 = a.st.smooth, a3 = a.st.strips, a4 = a.st.conceal;
    if (ui_toggle(ui, r1, L"梳状滤波", &a1)) {
      a.st.comb = a1;
      a.radio.set_picture(picture_of(a.st));
    }
    if (ui_toggle(ui, r2, L"平滑行", &a2)) {
      a.st.smooth = a2;
      a.radio.set_picture(picture_of(a.st));
    }
    RECT r3{x, y + 26, x + half, y + 48}, r4b{x + half + 10, y + 26, x + w, y + 48};
    if (ui_toggle(ui, r3, L"分条推送", &a3)) {
      a.st.strips = a3;
      a.radio.set_picture(picture_of(a.st));
    }
    if (ui_toggle(ui, r4b, L"隐藏撕裂", &a4)) {
      a.st.conceal = a4;
      a.radio.set_conceal(a4);
    }
    y += 54;
  }

  // signal
  y = section(dc, a.theme, x, y, w, L"信号");
  {
    double gain = a.st.gain_db;
    std::wstring shown = gain < 0 ? L"自动" : fmt(L"%.0f dB", gain);
    if (ui_slider(ui, 11, RECT{x, y, x + w, y + 34}, &gain, -1, 60, L"增益", shown)) {
    }
    if (std::fabs(gain - a.st.gain_db) > 0.05) {
      a.st.gain_db = gain < 0.5 ? -1 : gain;
      a.radio.set_gain(a.st.gain_db);
    }
    y += 40;

    const int half = (w - 10) / 2;
    RECT r1{x, y, x + half, y + 22}, r2{x + half + 10, y, x + w, y + 22};
    bool off = a.st.offset, osd = a.st.osd;
    if (ui_toggle(ui, r1, L"偏调", &off)) {
      a.st.offset = off;
      a.radio.set_offset(off);
    }
    if (ui_toggle(ui, r2, L"HDZero OSD", &osd)) {
      a.st.osd = osd;
      a.radio.set_osd(osd);
    }
    y += 26;
    bool bs = a.st.blind_spot, ag = a.st.app_gain;
    RECT r3{x, y, x + half, y + 22}, r4b{x + half + 10, y, x + w, y + 22};
    if (ui_toggle(ui, r3, L"盲点修复", &bs)) {
      a.st.blind_spot = bs;
      a.radio.set_blind_spot(bs);
    }
    if (ui_toggle(ui, r4b, L"应用增益", &ag)) {
      a.st.app_gain = ag;
      a.radio.set_app_gain(ag);
    }
    y += 28;

    ui_text(dc, x, y, L"速率", 12, a.theme.dim);
    const int bw = 62;
    RECT b40{x + 40, y - 2, x + 40 + bw, y + 20}, b20{x + 44 + bw, y - 2, x + 44 + 2 * bw, y + 20};
    if (ui_chip(ui, b40, L"40 MS/s", a.st.rate == 1)) {
      a.st.rate = 1;
      a.radio.set_rate(1);
    }
    if (ui_chip(ui, b20, L"20 MS/s", a.st.rate == 2)) {
      a.st.rate = 2;
      a.radio.set_rate(2);
    }
    y += 26;

    ui_text(dc, x, y, L"双天线", 12, a.theme.dim);
    const wchar_t *names[3] = {L"关", L"合并", L"择优"};
    for (int i = 0; i < 3; i++) {
      RECT r{x + 56 + i * 62, y - 2, x + 56 + i * 62 + 56, y + 20};
      if (ui_chip(ui, r, names[i], a.st.diversity == i)) {
        a.st.diversity = i;
        a.radio.set_diversity(i);
      }
    }
    y += 26;

    RECT kinds{x, y, x + half, y + 24}, rec{x + half + 10, y, x + w, y + 24};
    if (ui_chip(ui, kinds, a.st.kind == 0 ? L"模拟接收" : L"HDZero 接收", true)) {
      a.st.kind = a.st.kind == 0 ? 1 : 0;
      if (a.radio.open() && st.find("mode") && std::string(st.find("mode")->s()) == "watch") watch_now(a);
    }
    if (ui_button(ui, rec, L"录制 IQ 10s", false, a.radio.open())) {
      a.radio.record(10.0, a.exe_dir + "\\rec\\iq");
      say(a, L"正在录制 10 秒 IQ → rec\\iq.cs16");
    }
    y += 30;
  }

  y = section(dc, a.theme, x, y, w, L"频谱范围");
  {
    struct Span {
      const wchar_t *label;
      double lo, hi;
    } spans[] = {{L"5.8G", 5645, 5945}, {L"全段", 5360, 5960}, {L"低段", 5320, 5640}};
    const int bw = (w - 8) / 3;
    for (int i = 0; i < 3; i++) {
      RECT r{x + i * (bw + 4), y, x + i * (bw + 4) + bw, y + 24};
      const bool active = std::fabs(a.st.span_lo - spans[i].lo) < 1 && std::fabs(a.st.span_hi - spans[i].hi) < 1;
      if (ui_chip(ui, r, spans[i].label, active)) {
        a.st.span_lo = spans[i].lo;
        a.st.span_hi = spans[i].hi;
        a.radio.want_spectrum(true, a.st.span_lo, a.st.span_hi);
        if (a.page == 1) a.radio.sweep(a.st.span_lo, a.st.span_hi);
      }
    }
    y += 30;
  }
  a.side_content = y + a.side_scroll - side.top + 12;
  RestoreDC(dc, saved_dc);
}

// ---------------------------------------------------------------- frame

// Full screen for the picture. The window keeps its restored geometry and style so coming back is exact.
void toggle_fullscreen(App &a) {
  if (!a.hwnd) return;
  if (!a.fullscreen) {
    GetWindowRect(a.hwnd, &a.fs_rect);
    a.fs_style = GetWindowLongW(a.hwnd, GWL_STYLE);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    const HMONITOR mon = MonitorFromWindow(a.hwnd, MONITOR_DEFAULTTONEAREST);
    if (!GetMonitorInfoW(mon, &mi)) return;
    SetWindowLongW(a.hwnd, GWL_STYLE, (a.fs_style & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
    SetWindowPos(a.hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                 mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                 SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    a.fullscreen = true;
  } else {
    SetWindowLongW(a.hwnd, GWL_STYLE, a.fs_style);
    SetWindowPos(a.hwnd, nullptr, a.fs_rect.left, a.fs_rect.top, a.fs_rect.right - a.fs_rect.left,
                 a.fs_rect.bottom - a.fs_rect.top, SWP_FRAMECHANGED | SWP_NOZORDER | SWP_SHOWWINDOW);
    a.fullscreen = false;
  }
  GetClientRect(a.hwnd, &a.client);
  InvalidateRect(a.hwnd, nullptr, FALSE);
}

void paint(App &a) {
  RECT c = a.client;
  const int w = c.right - c.left, h = c.bottom - c.top;
  if (w <= 0 || h <= 0) return;
  ensure_back(a, w, h);
  HDC dc = a.back;
  Ui &ui = a.ui;
  ui.dc = dc;
  ui.t = &a.theme;
  ui.mx = a.mx_cache;
  ui.my = a.my_cache;
  ui.down = a.mouse_down;

  ui_fill(dc, c, a.theme.bg);

  if (a.fullscreen) {
    RECT full{0, 0, w, h};
    paint_picture(a, dc, full);
    const std::wstring hint = L"Esc 退出全屏   F11 切回窗口";
    const int hint_w = ui_text_w(dc, hint, 12);
    ui_text(dc, full.right - hint_w - 18, full.bottom - 26, hint, 12, RGB(92, 100, 110));
    ui.has_click = false;
    HDC win = GetDC(a.hwnd);
    BitBlt(win, 0, 0, w, h, dc, 0, 0, SRCCOPY);
    ReleaseDC(a.hwnd, win);
    return;
  }

  // toolbar
  RECT tb{0, 0, w, 44};
  ui_fill(dc, tb, a.theme.panel);
  RECT tbline{0, 43, w, 44};
  ui_fill(dc, tbline, a.theme.line);
  {
    int x = 12;
    const wchar_t *tabs[3] = {L"画面", L"频谱", L"日志"};
    for (int i = 0; i < 3; i++) {
      const int tw = 72;
      RECT r{x, 7, x + tw, 37};
      if (ui_button(ui, r, tabs[i], a.page == i, true, 14)) a.page = i;
      x += tw + 6;
    }
    x += 12;
    RECT sep{x - 12, 10, x - 11, 34};
    ui_fill(dc, sep, a.theme.line);
    if (ui_button(ui, RECT{x, 9, x + 96, 35}, L"扫描", false, a.radio.open())) scan_now(a);
    x += 102;
    if (ui_button(ui, RECT{x, 9, x + 96, 35}, L"守频", false, a.radio.open())) watch_now(a);
    x += 108;
    if (ui_button(ui, RECT{x, 9, x + 96, 35}, L"全屏", false, a.page == 0))
      PostMessageW(a.hwnd, WM_APP + 7, 0, 0);  // not from inside the paint: the resize would be dropped
    x += 102;

    const js::Value st = a.radio.status();
    std::wstring right = tuned_name(a.st) + fmt(L"  %.1f MHz", tuned_mhz(a.st));
    if (a.radio.open() && st.find("mode")) {
      right += L"   ";
      right += ui_w(st.find("mode")->s());
    }
    const int tw = ui_text_w(dc, right, 13);
    ui_text(dc, w - tw - 16, 15, right, 13, a.theme.text);
  }

  // content
  RECT content{0, 44, w, h - 28};
  RECT status{0, h - 28, w, h};
  const int sidebar_w = std::clamp(w / 4, 348, 384);
  RECT side{content.right - sidebar_w, content.top, content.right, content.bottom};
  RECT page{content.left, content.top, side.left, content.bottom};

  if (a.page == 0) paint_picture(a, dc, page);
  else if (a.page == 1) paint_spectrum(a, dc, page);
  else paint_log(a, dc, page);
  paint_sidebar(a, dc, side);

  // status bar
  ui_fill(dc, status, a.theme.panel);
  RECT sline{0, status.top, w, status.top + 1};
  ui_fill(dc, sline, a.theme.line);
  const js::Value st = a.radio.status();
  std::wstring left = a.banner;
  if (now_s() - a.banner_s > 6) left.clear();
  if (left.empty()) {
    if (!a.radio.error().empty()) {
      left = ui_w(a.radio.error());
    } else if (a.radio.opening()) {
      left = L"正在打开适配器…";
    } else if (!a.radio.open()) {
      left = L"未连接：插上 RTL8812BU，点「打开适配器」（驱动不对会自动重绑）";
    } else {
      left = L"就绪";
    }
  }
  ui_text(dc, 12, status.top + 7, left, 12, a.radio.error().empty() ? a.theme.dim : a.theme.bad);

  {
    std::wstring right;
    if (a.radio.open()) {
      const int dropped = st.find("dropped") ? int(st.find("dropped")->d()) : 0;
      const int decode_dropped = st.find("decode_dropped") ? int(st.find("decode_dropped")->d()) : 0;
      right = fmt(L"帧率 %.1f fps   丢块 %d   解码丢 %d", a.fps, dropped, decode_dropped);
    }
    const int tw = ui_text_w(dc, right, 12);
    ui_text(dc, w - tw - 12, status.top + 7, right, 12, a.theme.dim);
  }

  ui.has_click = false;
  HDC win = GetDC(a.hwnd);
  BitBlt(win, 0, 0, w, h, dc, 0, 0, SRCCOPY);
  ReleaseDC(a.hwnd, win);
}

// ---------------------------------------------------------------- window

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  App *a = reinterpret_cast<App *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (msg) {
    case WM_CREATE: {
      CREATESTRUCTW *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
      return 0;
    }
    case WM_GETMINMAXINFO: {
      MINMAXINFO *mm = reinterpret_cast<MINMAXINFO *>(lp);
      mm->ptMinTrackSize.x = 1040;
      mm->ptMinTrackSize.y = 700;
      return 0;
    }
    case WM_SIZE: {
      if (a) GetClientRect(hwnd, &a->client);
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      BeginPaint(hwnd, &ps);
      if (a) {
        GetClientRect(hwnd, &a->client);
        paint(*a);
      }
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_MOUSEMOVE:
      if (a) {
        a->mx_cache = GET_X_LPARAM(lp);
        a->my_cache = GET_Y_LPARAM(lp);
        if (a->mouse_down) InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    case WM_LBUTTONDBLCLK: {
      if (!a) return 0;
      const int sb = std::clamp(int(a->client.right - a->client.left) / 4, 348, 384);
      if (a->fullscreen || (a->page == 0 && GET_X_LPARAM(lp) < a->client.right - sb))
        toggle_fullscreen(*a);
      return 0;
    }
    case WM_LBUTTONDOWN:
      if (a) {
        a->mouse_down = true;
        a->mx_cache = GET_X_LPARAM(lp);
        a->my_cache = GET_Y_LPARAM(lp);
        SetCapture(hwnd);
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    case WM_LBUTTONUP:
      if (a) {
        a->mouse_down = false;
        ReleaseCapture();
        a->mx_cache = GET_X_LPARAM(lp);
        a->my_cache = GET_Y_LPARAM(lp);
        a->ui.has_click = true;
        a->ui.click = POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    case WM_MOUSEWHEEL: {
      if (!a) return 0;
      const int delta = GET_WHEEL_DELTA_WPARAM(wp);
      POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      ScreenToClient(hwnd, &pt);
      const int sw = std::clamp(int(a->client.right - a->client.left) / 4, 348, 384);
      if (pt.x >= a->client.right - sw) {
        const int view = (a->client.bottom - 28) - 44;
        const int maxs = std::max(0, a->side_content - view + 8);
        a->side_scroll -= delta > 0 ? 56 : -56;
        a->side_scroll = std::clamp(a->side_scroll, 0, maxs);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
      }
      if (a->page == 2) {
        a->log_scroll += delta > 0 ? -3 : 3;
        if (a->log_scroll < 0) a->log_scroll = 0;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    }
    case WM_TIMER: {
      if (!a) return 0;
      if (a->autostart) {
        a->autostart = false;
        if (!a->radio.open() && !a->radio.opening()) {
          a->radio.open_async();
          say(*a, L"正在打开适配器…");
        }
      }
      if (a->autowatch > 0.0 && a->radio.open()) {
        const double mhz = a->autowatch;
        a->autowatch = 0.0;
        a->radio.watch(mhz, kind_of(a->st));
        a->page = 0;
        say(*a, L"守频 " + std::to_wstring(int(mhz + 0.5)) + L" MHz");
      }
      if (a->autotest && a->radio.open()) {
        a->autotest = false;
        a->radio.stream_test(1, 30.0);
        a->page = 0;
        say(*a, L"测试流：合成图传，验证解码链路（30 秒）");
      }
      // frames
      {
        host::FrameBuffer &fb = a->radio.frames();
        std::lock_guard<std::mutex> lk(fb.m);
        if (fb.seq != a->drawn) InvalidateRect(hwnd, nullptr, FALSE);
      }
      // settings once the radio is up
      if (a->radio.open() && !a->applied) {
        apply_settings(*a);
        a->applied = true;
        say(*a, L"适配器就绪");
      }
      if (!a->radio.open() && a->applied) a->applied = false;
      if (a->autoscan && a->radio.open() && a->applied) {
        a->autoscan = false;
        scan_now(*a);
      }
      if (!a->radio.open() && a->page == 1) a->radio.want_spectrum(false, a->st.span_lo, a->st.span_hi);
      if (a->page == 1 && a->radio.open()) a->radio.want_spectrum(true, a->st.span_lo, a->st.span_hi);
      follow_radio(*a);
      // fps
      const double t = now_s();
      if (t - a->fps_t0 >= 1.0) {
        a->fps = a->fps_n / (t - a->fps_t0);
        a->fps_n = 0;
        a->fps_t0 = t;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    }
    case WM_APP + 7:
      if (a) toggle_fullscreen(*a);
      return 0;
    case WM_KEYDOWN: {
      if (!a) return 0;
      switch (wp) {
        case VK_SPACE: scan_now(*a); break;
        case VK_RETURN: watch_now(*a); break;
        case VK_LEFT: a->st.channel = (a->st.channel + int(kp::fpv_channels().size()) - 1) % int(kp::fpv_channels().size()); if (a->radio.open()) watch_now(*a); break;
        case VK_RIGHT: a->st.channel = (a->st.channel + 1) % int(kp::fpv_channels().size()); if (a->radio.open()) watch_now(*a); break;
        case 'I': a->radio.idle(); say(*a, L"已空闲"); break;
        case '1': a->page = 0; break;
        case '2': a->page = 1; a->radio.want_spectrum(true, a->st.span_lo, a->st.span_hi); break;
        case '3': a->page = 2; break;
        case VK_F11:
          toggle_fullscreen(*a);
          return 0;
        case VK_ESCAPE:
          if (a->fullscreen) {
            toggle_fullscreen(*a);
            return 0;
          }
          break;
        default: break;
      }
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_CLOSE:
      if (a) {
        a->radio.close();
        save_settings(a->st, a->exe_dir);
      }
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int APIENTRY wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int) {
  // --open starts the adapter as soon as the window is up (shortcuts, scripts).
  const std::wstring cmdline = GetCommandLineW();
  const bool want_open = cmdline.find(L"--open") != std::wstring::npos;
  double want_watch = 0.0;  // --watch <MHz>
  const bool want_test = cmdline.find(L"--test") != std::wstring::npos;
  const bool want_scan = cmdline.find(L"--scan") != std::wstring::npos;
  if (const size_t at = cmdline.find(L"--watch"); at != std::wstring::npos) {
    const wchar_t *p = cmdline.c_str() + at + 7;
    wchar_t *end = nullptr;
    const double v = std::wcstod(p, &end);
    if (end != p && v > 100.0 && v < 7000.0) want_watch = v;
  }
  // Per-monitor v2 so the layout is in device pixels on scaled displays;
  // older Windows falls back to the system-DPI call.
  if (auto setctx = reinterpret_cast<BOOL(WINAPI *)(HANDLE)>(GetProcAddress(
          GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext")))
    setctx(reinterpret_cast<HANDLE>(-4));
  else
    SetProcessDPIAware();
  App app;
  app.exe_dir = exe_dir();
  CreateDirectoryW(ui_w(app.exe_dir + "\\rec").c_str(), nullptr);  // IQ recordings land here
  load_settings(app.st, app.exe_dir);
  app.page = app.st.page;
  app.autostart = want_open;
  app.autowatch = want_watch;
  app.autotest = want_test;
  app.autoscan = want_scan;

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof wc;
  wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
  wc.lpfnWndProc = wnd_proc;
  wc.hInstance = inst;
  wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW
  wc.hbrBackground = nullptr;
  wc.lpszClassName = L"fpvDROIDWindow";
  wc.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));  // IDI_APPLICATION
  RegisterClassExW(&wc);

  RECT work{};
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  const int avail_w = work.right - work.left, avail_h = work.bottom - work.top;
  RECT wr{0, 0, std::min(1240, avail_w - 40), std::min(920, avail_h - 40)};
  AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
  const int win_w = wr.right - wr.left, win_h = wr.bottom - wr.top;
  HWND hwnd = CreateWindowExW(0, L"fpvDROIDWindow", ui_w(kTitle).c_str(), WS_OVERLAPPEDWINDOW,
                              work.left + std::max(0, (avail_w - win_w) / 2),
                              work.top + std::max(0, (avail_h - win_h) / 2), win_w, win_h, nullptr,
                              nullptr, inst, &app);
  if (!hwnd) return 1;
  app.hwnd = hwnd;
  {
    const std::wstring ico = ui_w(app.exe_dir + "\\assets\\fpvDROID.ico");
    if (HICON h = reinterpret_cast<HICON>(
            LoadImageW(nullptr, ico.c_str(), IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE))) {
      SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(h));
      SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(h));
    }
  }
  GetClientRect(hwnd, &app.client);
  ShowWindow(hwnd, SW_SHOW);
  UpdateWindow(hwnd);
  SetTimer(hwnd, 1, 16, nullptr);

  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  return int(msg.wParam);
}
