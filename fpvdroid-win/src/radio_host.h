// The radio, off the UI thread: opening, the modes, the frame buffer the
// window reads, and a poller that keeps the last status/spectrum JSON ready.
#pragma once
#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "json_lite.h"
#include "pilots.h"
#include "video.h"

namespace kp {
class Radio;
}

namespace host {

// The picture as the window wants it: 32-bit BI_RGB, one uint32 a pixel with
// R in bits 16-23, G in 8-15, B in 0-7 (the DIB's byte order is B,G,R,X).
struct FrameBuffer {
  std::mutex m;
  std::vector<uint32_t> px;
  int w = 0, h = 0;
  uint64_t seq = 0;
  bool fresh = false;   // a whole new picture since the window last looked
  bool partial = false; // ... or only the lines [y0, y1) of one
  int y0 = 0, y1 = 0;
  double t = 0;
  void resize(int width, int height);
  void put(const kp::Frame &f, uint64_t n);
};

struct LogLine {
  int level;
  std::string text;
};

class RadioHost {
 public:
  RadioHost();
  ~RadioHost();

  // Open the first RTL8812BU on the bus; blocks ~5 s on a worker.
  void open_async();
  void close();
  bool opening() const { return _opening.load(); }
  bool open() const { return _open.load(); }
  std::string error() const;

  void scan(double prefer_mhz, kp::Kind kind);
  void watch(double mhz, kp::Kind kind);
  void idle();
  void sweep(double lo_mhz, double hi_mhz);
  void stream_test(int rate_sel, double seconds);
  void set_rate(int sel);
  void set_gain(double db);
  void set_offset(bool on);
  void set_diversity(int which);  // 0 off, 1 combine, 2 best
  void set_osd(bool on);
  void set_picture(kp::PictureOpts p);
  void set_conceal(bool on);
  void set_app_gain(bool on);
  void set_blind_spot(bool on);
  void record(double seconds, const std::string &prefix);

  // Polled: the radio's own JSON, kept fresh by a thread so a paint never waits.
  std::string status_json();
  js::Value status();
  js::Value spectrum();
  std::string spectrum_json(double lo_mhz, double hi_mhz);
  void want_spectrum(bool on, double lo_mhz, double hi_mhz);

  FrameBuffer &frames() { return _frames; }
  std::vector<LogLine> log_tail(size_t n) const;
  bool load_osd_font(const std::string &bmp_path, std::string *why);
  void log_sink(int level, const char *line);

  // Run tools\<script> elevated, for the sidebar's driver buttons. One UAC
  // prompt each time; false when the script is not next to the exe.
  bool run_tool(const wchar_t *script);

 private:
  void poller();

  std::unique_ptr<kp::Radio> _radio;
  mutable std::mutex _rm;  // _radio itself
  std::atomic<bool> _open{false}, _opening{false};
  std::string _error;
  std::thread _worker;  // open()
  std::thread _poll;
  std::atomic<bool> _stop{false};

  mutable std::mutex _sm;  // the snapshot
  std::string _status, _spectrum;
  js::Value _st, _sp;
  std::atomic<bool> _want_sp{false};
  std::atomic<double> _sp_lo{5320}, _sp_hi{5960};

  FrameBuffer _frames;
  mutable std::mutex _lm;
  std::deque<LogLine> _log;
  bool _sink_set = false;
};

}  // namespace host
