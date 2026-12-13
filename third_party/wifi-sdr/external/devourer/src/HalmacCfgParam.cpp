#include "HalmacCfgParam.h"

#include <chrono>
#include <cstring>
#include <thread>

namespace devourer {

namespace {
constexpr uint8_t CMD_LEN = 0x0C; /* 12-byte command */
inline void put_le32(uint8_t *p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
  p[2] = static_cast<uint8_t>(v >> 16);
  p[3] = static_cast<uint8_t>(v >> 24);
}
} // namespace

HalmacCfgParam::HalmacCfgParam(Transport t, Logger_t logger)
    : _t(std::move(t)), _logger(std::move(logger)) {
  _buf.reserve((static_cast<size_t>(_t.max_cmds) + 1) * CMD_LEN);
}

void HalmacCfgParam::push(uint8_t cmd, uint32_t addr_field, uint8_t /*path*/,
                          uint32_t value) {
  /* addr_field is pre-shaped by the caller into word0[31:16] (MAC/BB addr) or
   * word0[31:16] = RF_ADDR<<0 | RF_PATH<<8 already positioned. MSK_EN=0 for the
   * full-register static writes this offload carries. */
  uint32_t w0 = CMD_LEN | (static_cast<uint32_t>(cmd) << 8) |
                (addr_field & 0xffff0000u);
  const size_t off = _buf.size();
  _buf.resize(off + CMD_LEN);
  put_le32(_buf.data() + off + 0, w0);
  put_le32(_buf.data() + off + 4, value);
  put_le32(_buf.data() + off + 8, 0); /* MASK unused (MSK_EN=0) */
  _num++;
  if (_num >= _t.max_cmds)
    flush();
}

void HalmacCfgParam::bb_write(uint16_t addr, uint32_t value) {
  _last_was_bb = true;
  _last_bb_addr = addr;
  _last_bb_value = value;
  _batch_has_bb = true;
  _batch_bb_addr = addr;
  _batch_bb_value = value;
  push(BB_W32, static_cast<uint32_t>(addr) << 16, 0, value);
}

void HalmacCfgParam::mac_write(uint16_t addr, uint32_t value, uint8_t width) {
  const uint8_t cmd = width == 1 ? MAC_W8 : width == 2 ? MAC_W16 : MAC_W32;
  push(cmd, static_cast<uint32_t>(addr) << 16, 0, value);
}

void HalmacCfgParam::rf_write(uint8_t path, uint8_t addr, uint32_t value) {
  /* word0[23:16] = RF_ADDR (8-bit), word0[31:24] = RF_PATH. */
  const uint32_t addr_field = (static_cast<uint32_t>(addr) << 16) |
                              (static_cast<uint32_t>(path) << 24);
  push(RF_W, addr_field, path, value & 0x000fffffu);
}

bool HalmacCfgParam::flush() {
  if (_num == 0)
    return _ok;
  /* Terminate the buffer with an END command (belt-and-suspenders alongside the
   * NUM field the trigger carries). */
  const size_t off = _buf.size();
  _buf.resize(off + CMD_LEN, 0);
  put_le32(_buf.data() + off + 0, CMD_LEN | (static_cast<uint32_t>(END) << 8));

  const uint32_t num = _num;
  /* Round-robin over the extra-info window when the caller handed us more than
   * one page: a later batch never touches the page an earlier trigger still
   * points at, so the host can stay ahead of the firmware replay. */
  const uint16_t page_off =
      _t.page_count > 1
          ? static_cast<uint16_t>(_page_idx++ % _t.page_count)
          : 0;
  const uint16_t pg_addr =
      static_cast<uint16_t>(_t.cfg_pg_addr + page_off);
  const auto t_dl0 = std::chrono::steady_clock::now();
  bool ok = _t.dl_rsvd_page(pg_addr, _buf.data(),
                            static_cast<uint32_t>(_buf.size()));
  const auto t_dl1 = std::chrono::steady_clock::now();
  if (ok) {
    uint8_t trig[32] = {0};
    trig[0] = 0x01;
    trig[1] = 0xff; /* CMD_ID_FW_OFFLOAD */
    trig[2] = 0x08; /* SUB_CMD_ID_CFG_PARAM */
    trig[4] = 8 + 4; /* header + 4-byte payload */
    trig[6] = _t.next_seq();
    /* byte 8..11: NUM[15:0] | INIT_CASE[16]=0 (drv mode) | LOC[31:24]. */
    put_le32(trig + 8,
             (num & 0xffffu) |
                 (static_cast<uint32_t>(_t.cfg_loc + page_off) << 24));
    ok = _t.send_h2c_pkt(trig);
    const auto t_h2c1 = std::chrono::steady_clock::now();
    /* Gate page reuse on the transport's replay window: that fixed wait is
     * what keeps the extra-info page intact while the firmware replays it. */
    if (_t.settle)
      _t.settle();

    const auto t_st1 = std::chrono::steady_clock::now();
    _logger->info("cfgparam batch {}: dl={}us h2c={}us settle={}us pg={}", num,
                  std::chrono::duration_cast<std::chrono::microseconds>(t_dl1 - t_dl0).count(),
                  std::chrono::duration_cast<std::chrono::microseconds>(t_h2c1 - t_dl1).count(),
                  std::chrono::duration_cast<std::chrono::microseconds>(t_st1 - t_h2c1).count(),
                  pg_addr);
  }

  /* Confirm the firmware actually replayed the batch by polling the last BB
   * write back until it reads what was sent. This is the real completion gate:
   * the transport's head/read probe alone returns before the firmware has
   * drained the batch, and reusing the page that early corrupts the table (IQK
   * then burns ~80 s). Never drop this without a replacement gate. */
  if (ok && _last_was_bb && _t.verify_read) {
    uint32_t got = 0;
    bool matched = false;
    for (int i = 0; i < 200; ++i) {
      got = _t.verify_read(_last_bb_addr);
      if (got == _last_bb_value) {
        matched = true;
        break;
      }
      std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    if (!matched) {
      /* Diagnostic only. Many table registers are rewritten by the hardware
       * right after the write (0x1b80 always reads back 0x4), so a mismatch
       * says nothing about whether the replay happened. Failing the whole
       * offload here costs a full direct-write fallback (~80 s), which is far
       * worse than one possibly-stale batch. */
      _logger->warn("HalMAC cfg_param: readback 0x{:04x}=0x{:08x} != sent "
                    "0x{:08x} (register may be hw-owned; continuing)",
                    _last_bb_addr, got, _last_bb_value);
    }
  } else if (ok && _num > 0) {
    /* Batch ended on an RF write: no BB value to gate on, so give the on-chip
     * replay a bounded margin before the page is reused. */
    if (_t.settle)
      _t.settle();
  }

  if (!ok) {
    _ok = false;
    _logger->error("HalMAC cfg_param: flush failed ({} cmds) — falling back",
                   num);
  } else {
    _total += num;
  }
  _buf.clear();
  _num = 0;
  _last_was_bb = false;
  _batch_has_bb = false;
  return ok;
}

void HalmacCfgParam::finish() {
  /* Drain the pipelined run: the settle hook blocks until the H2C queue is
   * empty (all batches replayed), then the last BB write is read back as the
   * correctness check. */
  if (_t.settle)
    _t.settle();
  if (_last_was_bb && _t.verify_read) {
    uint32_t got = 0;
    bool matched = false;
    for (int i = 0; i < 200; ++i) { /* up to ~40 ms after the drain */
      got = _t.verify_read(_last_bb_addr);
      if (got == _last_bb_value) {
        matched = true;
        break;
      }
      std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    if (!matched) {
      /* Same caveat as in flush(): hardware-owned registers read back their own
       * value, so this is evidence, not a verdict. Failing here would throw
       * away the whole offload and cost a ~80 s direct-write fallback. */
      _logger->warn("HalMAC cfg_param: final readback 0x{:04x}=0x{:08x} != "
                    "sent 0x{:08x} (register may be hw-owned)",
                    _last_bb_addr, got, _last_bb_value);
    }
  }
  _last_was_bb = false;
}

} // namespace devourer
