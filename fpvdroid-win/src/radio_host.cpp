#include "radio_host.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "diversity.h"
#include "log.h"
#include "radio.h"
// wifi-sdr's USB 2 -> USB 3 switch (register writes only), the same one rtw88
// performs at probe time.
#include "usbmode.h"

#include <libusb-1.0/libusb.h>

// After radio.h: the SDK's NEAR and FAR macros are empty ones, and dsp/hdz has
// constexpr floats by those names.
#include <windows.h>
#include <shellapi.h>

namespace host {

namespace {
RadioHost *g_host = nullptr;
FILE *g_logf = nullptr;
std::mutex g_logm;

void file_log(int level, const char *line) {
  std::lock_guard<std::mutex> lk(g_logm);
  if (!g_logf) return;
  SYSTEMTIME st;
  GetLocalTime(&st);
  std::fprintf(g_logf, "%02d:%02d:%02d.%03d %s %s\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
               level >= 2 ? "E" : (level == 1 ? "W" : "I"), line);
  std::fflush(g_logf);
}

void sink_trampoline(kp::LogLevel level, const char *line) {
  file_log(int(level), line);
  if (g_host) g_host->log_sink(int(level), line);
}
}  // namespace

void FrameBuffer::resize(int width, int height) {
  if (w == width && h == height && px.size() == size_t(width) * height) return;
  w = width;
  h = height;
  px.assign(size_t(width) * height, 0);
  seq = 0;
  fresh = false;
  partial = false;
}

void FrameBuffer::put(const kp::Frame &f, uint64_t n) {
  std::lock_guard<std::mutex> lk(m);
  if (!f.data || f.width <= 0 || f.height <= 0) return;
  resize(f.width, f.height);
  const int y0 = f.y0 < 0 ? 0 : f.y0;
  const int y1 = f.y1 > f.height ? f.height : f.y1;
  for (int y = y0; y < y1; y++) {
    const uint8_t *src = f.data + size_t(y) * f.width * 4;
    uint32_t *dst = px.data() + size_t(y) * f.width;
    for (int x = 0; x < f.width; x++, src += 4)
      dst[x] = (uint32_t(src[0]) << 16) | (uint32_t(src[1]) << 8) | uint32_t(src[2]);
  }
  seq = n;
  this->y0 = y0;
  this->y1 = y1;
  t = f.times.t_last;
  partial = !(y0 == 0 && y1 >= f.height);
  fresh = true;
}

RadioHost::RadioHost() {
  g_host = this;
  if (!_sink_set) {
    _sink_set = true;
    // Next to the exe, not in whatever directory the shell happened to start us
    // in: the log a user is asked to send is then always in one place.
    wchar_t exe[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring logp = L"fpvDROID.log";
    if (n && n < MAX_PATH) {
      std::wstring dir(exe, n);
      const size_t slash = dir.find_last_of(L"\\/");
      if (slash != std::wstring::npos) logp = dir.substr(0, slash + 1) + L"fpvDROID.log";
    }
    g_logf = _wfopen(logp.c_str(), L"a");
    // devourer (the chip driver) logs to stderr, and this is a -mwindows build:
    // with no console, every one of those lines — including the exact reason a
    // CreateRadio/bring-up failed — would be written nowhere. Point stderr at
    // the same log so a user's fpvDROID.log is self-explanatory.
    _wfreopen(logp.c_str(), L"a", stderr);
    kp::set_log_sink(&sink_trampoline);
  }
  _poll = std::thread([this] { poller(); });
}

RadioHost::~RadioHost() {
  _stop = true;
  if (_poll.joinable()) _poll.join();
  if (_worker.joinable()) _worker.join();
  close();
  g_host = nullptr;
}

std::string RadioHost::error() const {
  std::lock_guard<std::mutex> lk(_sm);
  return _error;
}

// Is a Realtek 881x/882x on the bus at all? Separates "no dongle" from
// "dongle present but its driver is not WinUSB", which look the same to a
// failed libusb_open.
std::string probe_rtl() {
  libusb_context *ctx = nullptr;
  if (libusb_init(&ctx) != 0) return std::string();
  libusb_device **list = nullptr;
  const ssize_t n = libusb_get_device_list(ctx, &list);
  int found = 0;
  std::string ids;
  for (ssize_t i = 0; i < n; i++) {
    libusb_device_descriptor d{};
    if (libusb_get_device_descriptor(list[i], &d) != 0) continue;
    const bool realtek = d.idVendor == 0x0bda &&
                         (d.idProduct == 0x8812 || d.idProduct == 0x8811 || d.idProduct == 0x8813 ||
                          d.idProduct == 0x8821 || d.idProduct == 0x8822 || d.idProduct == 0x8814 ||
                          d.idProduct == 0xb812 || d.idProduct == 0xa812 || d.idProduct == 0xc811 ||
                          d.idProduct == 0xc820);
    if (!realtek) continue;
    char buf[32];
    std::snprintf(buf, sizeof buf, "0bda:%04x", d.idProduct);
    if (!ids.empty()) ids += ", ";
    ids += buf;
    found++;
  }
  if (list) libusb_free_device_list(list, 1);
  libusb_exit(ctx);
  if (found)
    return "检测到 Realtek 无线芯片（" + ids +
           "），但它当前没有 WinUSB 接口——Windows 把网卡驱动挂上去了。再点一次「打开适配器」，"
           "程序会自己申请一次管理员权限把 WinUSB 绑回来（UAC 上点「是」，之后全自动）。";
  return "没有检测到 0bda:b812（RTL8812BU）设备。确认适配器已插好、换一个 USB3 口、必要时换短线。";
}

namespace {
struct RtlInfo {
  bool found = false;
  uint16_t pid = 0;
  int bus = 0;
  int speed = 0;
  std::string port;
};

std::string port_path_of(libusb_device *d) {
  uint8_t p[8];
  const int n = libusb_get_port_numbers(d, p, sizeof p);
  std::string s;
  for (int i = 0; i < n; i++) s += (i ? "." : "") + std::to_string(p[i]);
  return s;
}

RtlInfo find_rtl() {
  RtlInfo out;
  libusb_context *ctx = nullptr;
  if (libusb_init(&ctx) != 0) return out;
  libusb_device **list = nullptr;
  const ssize_t n = libusb_get_device_list(ctx, &list);
  for (ssize_t i = 0; i < n; i++) {
    libusb_device_descriptor d{};
    if (libusb_get_device_descriptor(list[i], &d) != 0) continue;
    if (d.idVendor != 0x0bda || d.idProduct != 0xb812) continue;
    out.found = true;
    out.pid = d.idProduct;
    out.bus = libusb_get_bus_number(list[i]);
    out.speed = libusb_get_device_speed(list[i]);
    out.port = port_path_of(list[i]);
    break;
  }
  if (list) libusb_free_device_list(list, 1);
  libusb_exit(ctx);
  return out;
}
}  // namespace

// The 8812BU comes up on USB 2 even when it is plugged into a USB 3 port: the
// chip powers up with USB23_SW_MODE = USB 2 and only Realtek's driver flips it
// (rtw88 does it at probe; the vendor Windows driver does it too). We talk to
// the chip through WinUSB, so nobody performs that switch and a 5 Gbit/s link
// sits at 480 Mbit/s — devourer then caps continuous streaming at 5 MS/s, which
// is too slow for a video link. Flip it here, exactly as the Linux side does.
// Three states, not a bool: "the adapter is not on the bus yet" (it is being
// rebound, or re-enumerating after the switch) must not be confused with "it is
// here and it stayed on USB 2" - see the caller.
enum class UsbSpeed { Unknown, Usb2, Usb3 };

UsbSpeed ensure_superspeed() {
  const RtlInfo a = find_rtl();
  if (!a.found) return UsbSpeed::Unknown;  // mid-rebind: ask again next pass
  if (a.speed >= LIBUSB_SPEED_SUPER) {
    KP_LOGI("usb: adapter already on USB 3 (5 Gbit/s)");
    return UsbSpeed::Usb3;
  }
  KP_LOGI("usb: adapter is on USB 2 (480 Mbit/s, port %s) - switching it to USB 3", a.port.c_str());
  std::string detail;
  const wsdr::Usb3Switch r = wsdr::request_usb3(a.pid, a.bus, a.port, &detail, false);
  KP_LOGI("usb: switch request -> %s %s", wsdr::usb3_switch_name(r), detail.c_str());
  if (r == wsdr::Usb3Switch::AlreadyTried) {
    KP_LOGW("usb: a switch was already attempted since power-up (port or cable without USB 3 lanes?)");
    return UsbSpeed::Usb2;
  }
  if (r != wsdr::Usb3Switch::Requested) return UsbSpeed::Usb2;
  // The device disconnects and re-enumerates as a SuperSpeed device.
  for (int i = 0; i < 30; i++) {
    Sleep(100);
    const RtlInfo b = find_rtl();
    if (b.found && b.speed >= LIBUSB_SPEED_SUPER) {
      KP_LOGI("usb: now on USB 3 (5 Gbit/s) - continuous rate up to 40 MS/s");
      return UsbSpeed::Usb3;
    }
  }
  KP_LOGW("usb: still on USB 2 after the switch - using the USB 2 rate (5 MS/s)");
  return UsbSpeed::Usb2;
}


// Every re-enumeration (the USB 2 -> USB 3 switch, a replug) makes Windows rank
// the drivers again, and the inbox Realtek net driver would take the adapter
// back: it comes up as class Net and libusb can no longer open it
// ("NOT_SUPPORTED"). fpvDROID ships its own WinUSB package with DriverVer 2099,
// so it wins that contest outright and this mostly never fires. The helper
// stays as the fallback for machines where something else outranks us - and
// fix-driver.ps1 installs the bundled package first, so a fresh machine no
// longer needs Zadig. One UAC prompt covers the whole open.
bool transient_open_error(const std::string &m) {
  // While the helper is rebinding, the adapter disappears and comes back: all of
  // these mean "try again in a moment", not "give up".
  for (const char *k : {"NOT_SUPPORTED", "ERROR_IO", "NOT_FOUND", "NO_DEVICE", "ACCESS", "BUSY", "PIPE"})
    if (m.find(k) != std::string::npos) return true;
  return false;
}

// Which service is Windows using for the adapter right now? "WINUSB" means we
// can open it; anything else ("RTWLANU", ...) means the net driver took it and
// rebinding is needed. Read from the enum key: milliseconds, no CIM.
std::wstring driver_service_of_rtl() {
  HKEY base = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                    L"SYSTEM\\CurrentControlSet\\Enum\\USB\\VID_0BDA&PID_B812", 0, KEY_READ,
                    &base) != ERROR_SUCCESS)
    return std::wstring();
  std::wstring svc;
  for (DWORD i = 0; i < 16; i++) {
    wchar_t name[256];
    DWORD n = (DWORD)(sizeof name / sizeof name[0]);
    if (RegEnumKeyExW(base, i, name, &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
    HKEY k = nullptr;
    if (RegOpenKeyExW(base, name, 0, KEY_READ, &k) != ERROR_SUCCESS) continue;
    wchar_t buf[128];
    DWORD cb = (DWORD)sizeof buf;
    DWORD type = 0;
    if (RegQueryValueExW(k, L"Service", nullptr, &type, (LPBYTE)buf, &cb) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && cb >= sizeof(wchar_t)) {
      svc.assign(buf, cb / sizeof(wchar_t) - 1);
      RegCloseKey(k);
      break;
    }
    RegCloseKey(k);
  }
  RegCloseKey(base);
  return svc;
}

bool start_driver_helper(int watch_s) {
  wchar_t exe[MAX_PATH];
  const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (!n || n == MAX_PATH) return false;
  std::wstring dir(exe, n);
  const size_t slash = dir.find_last_of(L"\\/");
  if (slash == std::wstring::npos) return false;
  dir.erase(slash + 1);
  const std::wstring ps1 = dir + L"tools\\fix-driver.ps1";
  if (GetFileAttributesW(ps1.c_str()) == INVALID_FILE_ATTRIBUTES) {
    KP_LOGW("usb: tools\\fix-driver.ps1 not next to the exe - cannot rebind WinUSB automatically");
    return false;
  }
  std::wstring args = L"-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" + ps1 +
                      L"\" -Watch " + std::to_wstring(watch_s);
  SHELLEXECUTEINFOW sei{};
  sei.cbSize = sizeof sei;
  sei.fMask = SEE_MASK_FLAG_NO_UI;
  sei.lpVerb = L"runas";
  sei.lpFile = L"powershell.exe";
  sei.lpParameters = args.c_str();
  sei.nShow = SW_HIDE;
  if (!ShellExecuteExW(&sei)) {
    KP_LOGW("usb: driver helper did not start (win32=%lu) - 兜底：手动运行 修复驱动.bat", GetLastError());
    return false;
  }
  KP_LOGI("usb: driver helper started - it rebinds WinUSB whenever the adapter re-enumerates");
  return true;
}

// The two sidebar buttons: "重装驱动" runs fix-driver.ps1, "删除驱动" runs
// remove-driver.ps1. Same elevation as the helper, but the console stays
// visible so the user can watch pnputil work and read whatever it says.
bool RadioHost::run_tool(const wchar_t *script) {
  wchar_t exe[MAX_PATH];
  const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (!n || n == MAX_PATH) return false;
  std::wstring dir(exe, n);
  const size_t slash = dir.find_last_of(L"\\/");
  if (slash == std::wstring::npos) return false;
  dir.erase(slash + 1);
  const std::wstring ps1 = dir + L"tools\\" + script;
  if (GetFileAttributesW(ps1.c_str()) == INVALID_FILE_ATTRIBUTES) {
    log_sink(2, "没找到 tools 里的驱动脚本：请把 zip 整个解压后再运行 fpvDROID.exe");
    return false;
  }
  std::wstring args = L"-NoProfile -ExecutionPolicy Bypass -File \"" + ps1 + L"\"";
  SHELLEXECUTEINFOW sei{};
  sei.cbSize = sizeof sei;
  sei.fMask = SEE_MASK_FLAG_NO_UI;
  sei.lpVerb = L"runas";
  sei.lpFile = L"powershell.exe";
  sei.lpParameters = args.c_str();
  sei.nShow = SW_SHOWNORMAL;
  if (!ShellExecuteExW(&sei)) {
    log_sink(2, "驱动脚本没有启动：UAC 上点了「否」，或者系统不允许提权");
    return false;
  }
  return true;
}

// libusb's codes are accurate but opaque; say what to do about them.
std::string explain_open_error(const std::string &what) {
  auto has = [&](const char *k) { return what.find(k) != std::string::npos; };
  if (has("NOT_SUPPORTED")) {
    const std::string hint = probe_rtl();
    if (!hint.empty()) return hint;
    return "未找到可用的 RTL8812BU：再点一次「打开适配器」，程序会自动申请管理员权限把 WinUSB 绑回来"
           "（UAC 上点「是」）。";
  }
  if (has("NOT_FOUND") || has("NO_DEVICE") || has("not found"))
    return "没有发现 RTL8812BU：检查 USB 线、换一个 USB3 口、确认适配器供电正常。";
  if (has("ACCESS") || has("BUSY"))
    return "设备被占用或没有权限：关掉其它占用该适配器的程序（Android 端程序、SDR 软件、"
           "虚拟机 USB 直通），重新插拔后再试。";
  if (has("TIMEOUT") || has("timed out") || has("timeout"))
    return "固件上传超时：多为 USB2 口或线材问题，换 USB3 口/短线重试。";
  if (has("PIPE") || has("OVERFLOW"))
    return "USB 传输错误：拔插一次适配器；若反复出现，改用 USB3 口或带供电的 HUB。";
  if (has("CreateRadio"))
    return "适配器已连上，但驱动拒绝为它建立通道：芯片型号不在当前版本的支持里，或适配器被另一个"
           "程序占用。fpvDROID.log 里紧跟着的 devourer 行会写明原因（未编译支持 / 芯片 ID / 占用锁）。";
  return what;
}

void RadioHost::open_async() {
  if (_opening.load() || _open.load()) return;
  if (_worker.joinable()) _worker.join();
  _opening = true;
  {
    std::lock_guard<std::mutex> lk(_sm);
    _error.clear();
  }
  _worker = std::thread([this] {
    bool helper = false;      // the elevated rebinder is running
    bool super = false;       // the adapter is already on USB 3
    bool super_tried = false; // the USB2 -> USB3 switch is attempted once only
    bool helper_tried = false;// admin was already asked for (do not ask twice)
    std::string last;         // why the last attempt failed
    const unsigned long long t_open = GetTickCount64();
    try {
      kp::set_log_debug(false);
      {
        // Windows ranks its Realtek net driver above our WinUSB package, so after
        // any re-enumeration the adapter can come back unopenable. Ask for admin
        // before the first attempt rather than after it fails: one UAC, earlier.
        const std::wstring drv = driver_service_of_rtl();
        if (!drv.empty() && _wcsicmp(drv.c_str(), L"WINUSB") != 0) {
          const std::string s(drv.begin(), drv.end());
          KP_LOGW("usb: adapter is on the \"%s\" driver - requesting admin up front", s.c_str());
          helper_tried = true;
          helper = start_driver_helper(35);
          if (helper) {
            std::lock_guard<std::mutex> lk(_sm);
            _error = "适配器当前挂在网卡驱动上，正在自动重绑 WinUSB（在弹出的 UAC 上点「是」）…";
          }
        }
      }
      for (int attempt = 0; attempt < 200; attempt++) {
        // USB 2 -> USB 3 before anything opens the chip (see ensure_superspeed).
        if (!super && !super_tried) {
          // Only give up on the switch when the adapter was there and stayed on
          // USB 2. While it is being rebound, find_rtl() sees nothing: retry.
          const UsbSpeed sp = ensure_superspeed();
          if (sp == UsbSpeed::Usb3) super = true;
          else if (sp == UsbSpeed::Usb2) super_tried = true;
        }
        try {
          auto radio = std::make_unique<kp::Radio>([this](const kp::Frame &f) {
            static std::atomic<uint64_t> n{0};
            _frames.put(f, ++n);
          });
          radio->open(-1);  // < 0: the first RTL8812BU on the bus
          {
            std::lock_guard<std::mutex> lk(_rm);
            _radio = std::move(radio);
          }
          KP_LOGI("usb: adapter opened in %.2f s", (GetTickCount64() - t_open) / 1000.0);
          _open = true;
          last.clear();
          {
            std::lock_guard<std::mutex> lk(_sm);
            _error.clear();
          }
          break;
        } catch (const std::exception &e) {
          last = e.what();
          if (!transient_open_error(last)) break;  // a real error: retrying will not help
          KP_LOGW("usb: open refused by the driver (%s) - retrying", last.c_str());
          if (!helper && !helper_tried && last.find("NOT_SUPPORTED") != std::string::npos) {
            helper_tried = true;
            // Windows took the adapter back after a re-enumeration. Ask for
            // admin once; the helper keeps rebinding while we retry.
            helper = start_driver_helper(35);
            if (!helper) break;
            {
              std::lock_guard<std::mutex> lk(_sm);
              _error = "正在自动重绑 WinUSB（在弹出的 UAC 上点「是」），随后自动继续…";
            }
          }
          Sleep(200);
        }
      }
      if (!_open && !last.empty()) {
        std::lock_guard<std::mutex> lk(_sm);
        _error = explain_open_error(last);
        KP_LOGE("open failed: %s", last.c_str());
      } else if (!_open) {
        std::lock_guard<std::mutex> lk(_sm);
        _error = "打开适配器失败：未知错误";
      }
    } catch (const std::exception &e) {
      std::lock_guard<std::mutex> lk(_sm);
      _error = explain_open_error(e.what());
      KP_LOGE("open failed: %s", e.what());
    } catch (...) {
      std::lock_guard<std::mutex> lk(_sm);
      _error = "打开适配器失败：未知错误";
    }
    _opening = false;
  });
}

void RadioHost::close() {
  std::unique_ptr<kp::Radio> radio;
  {
    std::lock_guard<std::mutex> lk(_rm);
    radio = std::move(_radio);
  }
  _open = false;
  if (radio) {
    try {
      radio->close();
    } catch (...) {
    }
  }
}

#define HOST_GUARD(call)                       \
  do {                                         \
    std::lock_guard<std::mutex> lk(_rm);       \
    if (!_radio) return;                       \
    try {                                      \
      call;                                    \
    } catch (const std::exception &e) {        \
      std::lock_guard<std::mutex> s(_sm);      \
      _error = e.what();                       \
    }                                          \
  } while (0)

// kp::Radio takes Hz (Radio::watch/scan); the UI speaks MHz - convert here, once.
void RadioHost::scan(double prefer_mhz, kp::Kind kind) { HOST_GUARD(_radio->scan(prefer_mhz * 1e6, kind)); }
void RadioHost::watch(double mhz, kp::Kind kind) { HOST_GUARD(_radio->watch(mhz * 1e6, kind)); }
void RadioHost::idle() { HOST_GUARD(_radio->idle()); }
void RadioHost::sweep(double lo, double hi) { HOST_GUARD(_radio->sweep(lo * 1e6, hi * 1e6)); }
void RadioHost::stream_test(int rate, double seconds) { HOST_GUARD(_radio->stream_test(rate, seconds)); }
void RadioHost::set_rate(int sel) { HOST_GUARD(_radio->set_watch_rate(sel)); }
void RadioHost::set_gain(double db) { HOST_GUARD(_radio->set_gain(db)); }
void RadioHost::set_offset(bool on) { HOST_GUARD(_radio->set_offset_tuning(on)); }
void RadioHost::set_osd(bool on) { HOST_GUARD(_radio->set_osd_shown(on)); }
void RadioHost::set_conceal(bool on) { HOST_GUARD(_radio->set_conceal(on)); }
void RadioHost::set_app_gain(bool on) { HOST_GUARD(_radio->set_app_gain(on)); }
void RadioHost::set_blind_spot(bool on) { HOST_GUARD(_radio->set_blind_spot_repair(on)); }
void RadioHost::set_picture(kp::PictureOpts p) { HOST_GUARD(_radio->set_picture(p)); }
void RadioHost::record(double seconds, const std::string &prefix) { HOST_GUARD(_radio->record(seconds, prefix)); }

void RadioHost::set_diversity(int which) {
  std::lock_guard<std::mutex> lk(_rm);
  if (!_radio) return;
  switch (which) {
    case 1: _radio->set_diversity(kp::Diversity::Combine); break;
    case 2: _radio->set_diversity(kp::Diversity::Best); break;
    default: _radio->set_diversity(kp::Diversity::Off); break;
  }
}

std::string RadioHost::status_json() {
  std::string s;
  {
    std::lock_guard<std::mutex> lk(_rm);
    if (!_radio) return "{\"open\":false}";
    try {
      s = _radio->status_json();
    } catch (const std::exception &e) {
      return std::string("{\"open\":false,\"error\":\"") + e.what() + "\"}";
    }
  }
  return s;
}

js::Value RadioHost::status() {
  std::lock_guard<std::mutex> lk(_sm);
  return _st;
}

js::Value RadioHost::spectrum() {
  std::lock_guard<std::mutex> lk(_sm);
  return _sp;
}

std::string RadioHost::spectrum_json(double lo, double hi) {
  {
    std::lock_guard<std::mutex> lk(_rm);
    if (!_radio) return "{}";
    try {
      return _radio->spectrum_json(lo * 1e6, hi * 1e6);
    } catch (const std::exception &) {
      return "{}";
    }
  }
}

void RadioHost::want_spectrum(bool on, double lo, double hi) {
  _sp_lo = lo;
  _sp_hi = hi;
  _want_sp = on;
}

void RadioHost::poller() {
  using namespace std::chrono;
  auto next = steady_clock::now();
  while (!_stop.load()) {
    next += milliseconds(100);
    if (open()) {
      const std::string s = status_json();
      js::Value v;
      js::parse(s, v);
      std::string sp;
      if (_want_sp.load()) sp = spectrum_json(_sp_lo.load(), _sp_hi.load());
      js::Value sv;
      if (!sp.empty()) js::parse(sp, sv);
      std::lock_guard<std::mutex> lk(_sm);
      _status = s;
      _st = v;
      if (!sp.empty()) {
        _spectrum = sp;
        _sp = sv;
      }
    } else {
      std::lock_guard<std::mutex> lk(_sm);
      _st = js::Value();
    }
    std::this_thread::sleep_until(next);
    if (next < steady_clock::now()) next = steady_clock::now();
  }
}

void RadioHost::log_sink(int level, const char *line) {
  std::lock_guard<std::mutex> lk(_lm);
  _log.push_back({level, line ? line : ""});
  while (_log.size() > 600) _log.pop_front();
}

std::vector<LogLine> RadioHost::log_tail(size_t n) const {
  std::lock_guard<std::mutex> lk(_lm);
  std::vector<LogLine> out;
  const size_t from = _log.size() > n ? _log.size() - n : 0;
  out.reserve(_log.size() - from);
  for (size_t i = from; i < _log.size(); i++) out.push_back(_log[i]);
  return out;
}

bool RadioHost::load_osd_font(const std::string &bmp_path, std::string *why) {
  FILE *f = std::fopen(bmp_path.c_str(), "rb");
  if (!f) {
    if (why) *why = "找不到 OSD 字体文件: " + bmp_path;
    return false;
  }
  std::vector<uint8_t> raw;
  {
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (n <= 54) {
      std::fclose(f);
      if (why) *why = "OSD 字体文件太小";
      return false;
    }
    raw.resize(size_t(n));
    if (std::fread(raw.data(), 1, raw.size(), f) != raw.size()) {
      std::fclose(f);
      if (why) *why = "读 OSD 字体文件失败";
      return false;
    }
  }
  std::fclose(f);
  if (raw[0] != 'B' || raw[1] != 'M') {
    if (why) *why = "OSD 字体不是 BMP";
    return false;
  }
  const uint32_t off = uint32_t(raw[10]) | uint32_t(raw[11]) << 8 | uint32_t(raw[12]) << 16 | uint32_t(raw[13]) << 24;
  const int32_t w = int32_t(uint32_t(raw[18]) | uint32_t(raw[19]) << 8 | uint32_t(raw[20]) << 16 | uint32_t(raw[21]) << 24);
  const int32_t h = int32_t(uint32_t(raw[22]) | uint32_t(raw[23]) << 8 | uint32_t(raw[24]) << 16 | uint32_t(raw[25]) << 24);
  const uint16_t bpp = uint16_t(raw[28]) | uint16_t(raw[29]) << 8;
  if (w <= 0 || h == 0 || (bpp != 24 && bpp != 32) || off >= raw.size()) {
    if (why) *why = "OSD 字体 BMP 格式不支持";
    return false;
  }
  const int aw = w, ah = h < 0 ? -h : h;
  const bool top_down = h < 0;
  const int bytes = bpp / 8;
  const size_t stride = (size_t(aw) * bytes + 3) & ~size_t(3);
  if (off + stride * size_t(ah) > raw.size()) {
    if (why) *why = "OSD 字体 BMP 数据不完整";
    return false;
  }
  std::vector<uint32_t> argb(size_t(aw) * ah);
  for (int y = 0; y < ah; y++) {
    const int src_y = top_down ? y : ah - 1 - y;
    const uint8_t *row = raw.data() + off + stride * size_t(src_y);
    for (int x = 0; x < aw; x++) {
      const uint8_t b = row[x * bytes + 0], g = row[x * bytes + 1], r = row[x * bytes + 2];
      const uint8_t a = bytes == 4 ? row[x * bytes + 3] : 0xff;
      argb[size_t(y) * aw + x] = (uint32_t(a) << 24) | (uint32_t(r) << 16) | (uint32_t(g) << 8) | b;
    }
  }
  std::lock_guard<std::mutex> lk(_rm);
  if (!_radio) {
    if (why) *why = "适配器还没打开";
    return false;
  }
  const bool ok = _radio->set_osd_font(argb.data(), aw, ah);
  if (!ok && why) *why = "OSD 字体尺寸不合适";
  return ok;
}

}  // namespace host
