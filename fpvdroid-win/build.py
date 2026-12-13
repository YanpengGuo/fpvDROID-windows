#!/usr/bin/env python3
"""fpvDROID for Windows - build driver.

Compiles the device programs (MIPS16e2 firmware), libusb (WinUSB backend),
devourer, wifi-sdr, fpvDROID's DSP + radio and this port's Windows shell into
dist/fpvDROID.exe, with the zig toolchain from the `ziglang` pip package and a
MIPS assembler from the Android NDK (only needed when the firmware changes).

    python build.py               # incremental
    python build.py --clean       # from scratch
    python build.py --only dsp    # one group: fw libusb devourer wifi-sdr dsp radio app
"""
import os
import re
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT = os.path.dirname(HERE)
TP = os.path.join(PROJECT, "third_party")
FPD = os.path.join(TP, "fpvDROID", "native")
WSDR = os.path.join(TP, "wifi-sdr")
DEV = os.path.join(WSDR, "external", "devourer")
LIBUSB = os.path.join(TP, "libusb")
NDK = (os.environ.get("ANDROID_NDK_HOME") or os.environ.get("ANDROID_NDK")
       or os.path.join(PROJECT, "tools", "ndk"))
BUILD = os.path.join(HERE, "build")
OBJ = os.path.join(BUILD, "obj")
DIST = os.path.join(HERE, "dist")

WIN = "x86_64-windows-gnu"


def _find_zig():
    """zig compiles everything: a pip install, a PATH install, or $ZIG."""
    p = os.environ.get("ZIG")
    if p and os.path.exists(p):
        return p
    try:
        import ziglang
        p = os.path.join(os.path.dirname(ziglang.__file__), "zig.exe")
        if os.path.exists(p):
            return p
    except ImportError:
        pass
    return shutil.which("zig") or r"F:\Anaconda\lib\site-packages\ziglang\zig.exe"


ZIG = _find_zig()
# The Android NDK is only needed to re-assemble the on-chip programs; this repo
# ships prebuilt/fw so an ordinary Windows box builds without it.
PREBUILT_FW = os.path.join(HERE, "prebuilt", "fw")
# hand-written libusb config.h + libusb-1.0/libusb.h (kept out of build/
# so that --clean cannot delete them)
INC = os.path.join(HERE, "include")

sys.path.insert(0, HERE)
import cmake_lite  # noqa: E402


def run(args, cwd=None):
    r = subprocess.run(args, cwd=cwd, capture_output=True)
    return r.returncode, (r.stdout + r.stderr).decode("utf-8", "replace")


def newest(paths):
    return max((os.path.getmtime(p) for p in paths if os.path.exists(p)), default=0)


def header_deps(src, flags):
    """Every header reachable from a source: its own directory plus each -I directory."""
    dirs = [os.path.dirname(src)]
    for i, f in enumerate(flags):
        if f == "-I" and i + 1 < len(flags):
            dirs.append(flags[i + 1])
        elif f.startswith("-I") and len(f) > 2:
            dirs.append(f[2:])
    seen, out = set(), []
    for d in dirs:
        d = os.path.abspath(d) if not os.path.isabs(d) else d
        if d in seen or not os.path.isdir(d):
            continue
        seen.add(d)
        for n in os.listdir(d):
            if n.endswith((".h", ".hpp", ".hh")):
                out.append(os.path.join(d, n))
    return out


def build(name, sources, flags, deps=(), lang=None):
    out = os.path.join(OBJ, name)
    os.makedirs(out, exist_ok=True)
    objs, bad = [], 0
    cpp_std = ["-std=gnu++20", "-ffast-math"]
    c_std = ["-std=gnu11"]
    for src in sources:
        if not os.path.exists(src):
            print("  missing %s" % src)
            bad += 1
            continue
        obj = os.path.join(out, re.sub(r"[^A-Za-z0-9_.-]", "_", src.replace(PROJECT, "").lstrip("\\/")) + ".obj")
        if os.path.exists(obj) and os.path.getmtime(obj) > newest([src] + list(deps) + header_deps(src, flags)):
            objs.append(obj)
            continue
        is_c = src.endswith(".c") if lang is None else lang == "c"
        std = c_std if is_c else cpp_std
        code, log = run([ZIG, "c++", "-target", WIN, "-O2", "-c", src, "-o", obj] + std + flags)
        if code != 0:
            bad += 1
            print("  FAIL %s" % os.path.relpath(src, PROJECT))
            for line in log.splitlines()[:14]:
                print("    " + line)
        objs.append(obj)
    print("%-11s %3d files%s" % (name, len(sources), "" if not bad else "   %d FAILED" % bad))
    return objs, bad


def sources_under(paths):
    out = []
    for p in paths:
        for base, _s, files in os.walk(p):
            for f in sorted(files):
                if f.endswith((".cpp", ".cc", ".cxx", ".c")):
                    out.append(os.path.join(base, f))
    return out


def devourer_config():
    """What devourer's own CMakeLists would compile for a 8822B-only build."""
    opts = {
        "WIN32": "ON", "UNIX": "OFF", "APPLE": "OFF", "ANDROID": "OFF", "MSVC": "OFF",
        "CMAKE_CXX_COMPILER_ID": "Clang", "CMAKE_SYSTEM_NAME": "Windows",
        "DEVOURER_JAGUAR1": "OFF", "DEVOURER_8814": "OFF",
        # CMake derives these umbrellas from the chip variants ("Convenience: the
        # shared ... HAL compiles when either ..."), and an umbrella gates BOTH the
        # shared HAL sources and DEVOURER_HAVE_JAGUAR2 - the define that
        # WiFiDriver::CreateRadio tests. Pass them explicitly: without
        # DEVOURER_JAGUAR2 a real 8822B is identified by chip-id 0x0a and then
        # refused with "Jaguar2 support not compiled in".
        "DEVOURER_JAGUAR2": "ON", "DEVOURER_JAGUAR3": "OFF", "DEVOURER_KESTREL": "OFF",
        "DEVOURER_JAGUAR2_8822B": "ON", "DEVOURER_JAGUAR2_8821C": "OFF",
        "DEVOURER_JAGUAR3_8822C": "OFF", "DEVOURER_JAGUAR3_8822E": "OFF",
        "DEVOURER_8733B": "OFF", "DEVOURER_KESTREL_8852B": "OFF",
        "DEVOURER_KESTREL_8852C": "OFF", "DEVOURER_MT7612U": "OFF",
        "DEVOURER_PCIE": "OFF", "DEVOURER_LOG_MAX_LEVEL": "",
    }
    cfg = cmake_lite.read(os.path.join(DEV, "CMakeLists.txt"), opts)
    seen, srcs = set(), []
    for s in cfg["sources"]:
        p = os.path.join(DEV, s)
        if p not in seen:
            seen.add(p)
            srcs.append(p)
    return srcs, cfg["defines"], cfg["includes"]


E1_LI32 = (
    "        .macro  LI32 reg, val\n"
    "        lui     \\reg, (((\\val) + 0x8000) >> 16) & 0xffff\n"
    "        addiu   \\reg, ((\\val) & 0xffff) - (((\\val) & 0x8000) << 1)\n"
    "        .endm\n"
)
E1_LI32_NEW = (
    "        .macro  LI32 reg, val\n"
    "        li      \\reg, (((\\val) + 0x8000) >> 16) & 0xffff\n"
    "        sll     \\reg, \\reg, 16\n"
    "        addiu   \\reg, ((\\val) & 0xffff) - (((\\val) & 0x8000) << 1)\n"
    "        .endm\n"
)


def e1_downgrade(text):
    """Rewrite the MIPS16e2-only idioms so binutils 2.25 can assemble them.

    MIPS16e2 adds `lui rX, imm` for every register and 32-bit `li`; plain
    MIPS16 keeps the upper half of a constant only in $16/$17, which both
    streamers need for MMIO and DMEM bases. So a 32-bit constant is built as
    li + sll 16 + addiu, entirely inside the destination register.
    """
    if E1_LI32 not in text:
        return text
    text = text.replace(E1_LI32, E1_LI32_NEW)

    def split_lui(m):
        ind, reg, imm, comment = m.group(1), m.group(2), m.group(3).strip(), m.group(4) or ""
        return ("%sli      %s, %s%s\n%ssll     %s, %s, 16%s"
                % (ind, reg, imm, comment, ind, reg, reg, comment))

    return re.sub(r"(?m)^([ \t]*)lui[ \t]+(\$\w+),[ \t]*([^#\n]+?)[ \t]*((?:#.*)?)$",
                  split_lui, text)


def radio_sources():
    """radio/*.cpp, with thread_placement.cpp's POSIX includes dropped on Windows.

    Its Linux code is already under #if defined(__linux__); only the four
    unconditional POSIX includes at the top keep it from compiling here.
    """
    out = []
    for src in sources_under([os.path.join(FPD, "radio")]):
        if os.path.basename(src) != "thread_placement.cpp":
            out.append(src)
            continue
        dst_dir = os.path.join(BUILD, "patched", "radio")
        os.makedirs(dst_dir, exist_ok=True)
        dst = os.path.join(dst_dir, "thread_placement.cpp")
        text = open(src, encoding="utf-8", errors="replace").read()
        for inc in ("pthread.h", "sched.h", "sys/resource.h", "unistd.h"):
            text = re.sub(r"(?m)^#include <%s>\n" % re.escape(inc), "", text)
        # boost_thread itself is unconditional Linux: gettid() + setpriority(PRIO_PROCESS).
        text = text.replace('#include "log.h"\n',
                            '#include "log.h"\n\n#if defined(_WIN32)\n'
                            '#define WIN32_LEAN_AND_MEAN\n#define NOMINMAX\n'
                            '#include <windows.h>\n#endif\n', 1)
        text = re.sub(r"void boost_thread\(const char \*what\) \{.*?\n\}\n",
                      "void boost_thread(const char *what) {\n"
                      "#if defined(_WIN32)\n"
                      "  // The USB stream thread must not miss the chip's deadlines, and the DSP and\n"
                      "  // decode threads must keep up; TIME_CRITICAL is this system's closest to nice -10.\n"
                      "  const BOOL ok = SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);\n"
                      "  KP_LOGI(\"radio: %s thread time critical: %s\", what, ok ? \"ok\" : \"refused\");\n"
                      "#else\n"
                      "  const int tid = static_cast<int>(gettid());\n"
                      "  const int rc = setpriority(PRIO_PROCESS, tid, -10);\n"
                      "  char name[16];\n"
                      "  std::snprintf(name, sizeof name, \"%s\", what);\n"
                      "  pthread_setname_np(pthread_self(), name);\n"
                      "  KP_LOGI(\"radio: %s thread %d nice -10: %s\", what, tid, rc == 0 ? \"ok\" : \"refused\");\n"
                      "#endif\n"
                      "}\n", text, count=1, flags=re.S)
        with open(dst, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        out.append(dst)
    return out


def firmware():
    """Assemble the on-chip programs the streamer needs into fw/*.h."""
    hdrs = os.path.join(BUILD, "fw")
    os.makedirs(hdrs, exist_ok=True)
    asm = os.path.join(NDK, "bin", "mipsel-linux-android-as.exe")
    ld = os.path.join(NDK, "bin", "mipsel-linux-android-ld.exe")
    oc = os.path.join(NDK, "bin", "mipsel-linux-android-objcopy.exe")
    if not os.path.exists(asm):
        # No NDK: fall back to the headers this repo ships, which build.py
        # generated with a 2.28+ assembler (see README "firmware").
        n = 0
        if os.path.isdir(PREBUILT_FW):
            for f in sorted(os.listdir(PREBUILT_FW)):
                if f.endswith(".h"):
                    shutil.copy2(os.path.join(PREBUILT_FW, f), os.path.join(hdrs, f))
                    n += 1
        if n:
            print("fw          %d prebuilt header(s) from prebuilt/fw (NDK not found)" % n)
            return 0
        print("fw          no MIPS assembler at %s and no prebuilt/fw headers" % asm)
        return 1
    # only the programs the library itself uploads: stream88xx.cpp includes
    # stream8822b.h, stream_cu.cpp includes stream8822c.h. The marker/latime/tx
    # benches belong to wifi-sdr's command line tools, which this port drops.
    programs = [("stream8822b", 0x80000230), ("stream8822c", 0x8003003c)]
    src_dir = os.path.join(BUILD, "fw", "src")
    os.makedirs(src_dir, exist_ok=True)
    bad = 0
    # binutils before 2.28 has no -mmips16e2; the programs then assemble as plain MIPS16
    e2 = []
    code, log = run([asm, "-EL", "-march=mips32r2", "-mips16", "-mmips16e2", "--version"])
    if "unrecognized option" not in log:
        e2 = ["-mmips16e2"]
    for name, addr in programs:
        src = os.path.join(WSDR, "src", "fw", name + ".S")
        obj = os.path.join(hdrs, name + ".o")
        elf = os.path.join(hdrs, name + ".elf")
        binf = os.path.join(hdrs, name + ".bin")
        hdr = os.path.join(hdrs, name + ".h")
        if os.path.exists(hdr) and os.path.getmtime(hdr) > os.path.getmtime(src):
            continue
        text = open(src, encoding="utf-8", errors="replace").read()
        if not e2:
            text = e1_downgrade(text)
        psrc = os.path.join(src_dir, name + ".S")
        with open(psrc, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        for step in ([asm, "-EL", "-march=mips32r2", "-mips16"] + e2 + [psrc, "-o", obj],
                     [ld, "-EL", "-Ttext=0x%x" % addr, "-e", "_start", "-o", elf, obj],
                     [oc, "-O", "binary", "-j", ".text", elf, binf]):
            code, log = run(step)
            if code != 0:
                bad += 1
                print("  fw FAIL %s: %s" % (name, log.strip().splitlines()[-1] if log.strip() else step[0]))
                break
        else:
            data = open(binf, "rb").read()
            with open(hdr, "w", encoding="utf-8") as f:
                f.write("// %s, program for the adapter's CPU, linked at 0x%x\n" % (name, addr))
                f.write("static const unsigned char %s_bin[] = {\n" % name)
                for i in range(0, len(data), 12):
                    f.write("  " + ",".join("0x%02x" % b for b in data[i:i + 12]) + ",\n")
                f.write("};\nstatic const unsigned int %s_bin_len = %d;\n" % (name, len(data)))
    print("fw          %s" % ("ok" if not bad else "%d FAILED" % bad))
    return bad


def main():
    t0 = time.time()
    only = None
    if "--only" in sys.argv:
        only = sys.argv[sys.argv.index("--only") + 1]
    if "--clean" in sys.argv and os.path.isdir(BUILD):
        shutil.rmtree(BUILD)
    os.makedirs(OBJ, exist_ok=True)
    os.makedirs(DIST, exist_ok=True)
    if not os.path.exists(ZIG):
        sys.exit("zig not found: %s" % ZIG)

    want = (lambda n: only is None or only == n)
    objs, bad = [], 0

    if want("fw"):
        bad += firmware()

    if want("libusb"):
        # include/ first: it holds the hand-written config.h that libusbi.h
        # includes, ahead of libusb/msvc/config.h (an MSVC-only guard).
        inc = ["-I", INC,
               "-I", LIBUSB, "-I", os.path.join(LIBUSB, "libusb"),
               "-I", os.path.join(LIBUSB, "libusb", "os"), "-I", os.path.join(LIBUSB, "msvc")]
        src = [os.path.join(LIBUSB, "libusb", f) for f in
               ("core.c", "descriptor.c", "hotplug.c", "io.c", "strerror.c", "sync.c")]
        src += [os.path.join(LIBUSB, "libusb", "os", f) for f in
                ("windows_common.c", "windows_winusb.c", "threads_windows.c", "events_windows.c",
                 "windows_usbdk.c")]
        o, b = build("libusb", src, inc, [os.path.join(INC, "config.h")], "c")
        objs += o
        bad += b

    dev_src, dev_def, dev_inc = devourer_config()
    dev_flags = ["-D" + d for d in dev_def if "DEVOURER_LOG_MAX_LEVEL" not in d]
    for d in dev_inc:
        dev_flags += ["-I", os.path.join(DEV, d)]
    dev_flags += ["-I", DEV, "-I", os.path.join(WSDR, "src"),
                  "-I", os.path.join(DEV, "examples", "common"),
                  "-I", os.path.join(LIBUSB, "libusb"),
                  "-I", INC,
                  "-I", os.path.join(LIBUSB, "libusb", "os"),
                  "-I", os.path.join(LIBUSB, "msvc")]

    if want("devourer"):
        o, b = build("devourer", dev_src, dev_flags)
        objs += o
        bad += b

    if want("wifi-sdr"):
        names = ("rtlreg.cpp", "session.cpp", "la88xx.cpp", "cpu88xx.cpp", "c2h88xx.cpp",
                 "stream88xx.cpp", "cpu8822c.cpp", "stream_cu.cpp", "receiver.cpp",
                 "usbmode.cpp", "iqdsp.cpp")
        src = [os.path.join(WSDR, "src", n) for n in names]
        # 8822C NIC firmware blob that cpu8822c.cpp uploads to the chip's IMEM
        src.append(os.path.join(DEV, "hal", "hal8822c_fw.c"))
        flags = dev_flags + ["-I", os.path.join(WSDR, "src"), "-I", os.path.join(BUILD, "fw")]
        o, b = build("wifi-sdr", src, flags)
        objs += o
        bad += b

    dsp_inc = ["-I", os.path.join(FPD, "dsp"), "-I", os.path.join(FPD, "dsp", "hdz"), "-I", FPD,
               "-I", os.path.join(BUILD, "fw")]
    if want("dsp"):
        o, b = build("dsp", sources_under([os.path.join(FPD, "dsp")]), dsp_inc)
        objs += o
        bad += b

    if want("radio"):
        radio_inc = dsp_inc + dev_flags + ["-I", os.path.join(FPD, "radio")]
        o, b = build("radio", radio_sources(), radio_inc)
        objs += o
        bad += b

    # WSDR/src for usbmode.h: the shell performs the 8822B USB 2 -> USB 3 switch
    # itself at open time (nothing else on Windows does it under WinUSB).
    app_inc = dsp_inc + dev_flags + ["-I", os.path.join(FPD, "radio"), "-I", os.path.join(HERE, "src"),
                                     "-I", os.path.join(WSDR, "src")]
    if want("app"):
        o, b = build("app", sources_under([os.path.join(HERE, "src")]), app_inc)
        objs += o
        bad += b

    if only:
        print("\n%d failed (single group build)" % bad)
        return 1 if bad else 0
    if bad:
        print("\n%d part(s) failed - not linking." % bad)
        return 1

    libs = ["-mwindows", "-municode", "-lsetupapi", "-lwinusb", "-lole32", "-luser32", "-lgdi32", "-lshlwapi", "-lshell32",
            "-lshcore", "-ldwmapi", "-lavrt", "-lws2_32", "-lhid", "-static"]
    exe = os.path.join(DIST, "fpvDROID.exe")
    code, log = run([ZIG, "c++", "-target", WIN, "-O2", "-o", exe] + objs + libs)
    if code != 0:
        print("link failed")
        for line in log.splitlines()[:40]:
            print("  " + line)
        return 1
    # keep dist\ to what a user needs: the linker drops a .pdb next to the exe
    pdb = os.path.join(DIST, "fpvDROID.pdb")
    if os.path.exists(pdb):
        shutil.move(pdb, os.path.join(BUILD, "fpvDROID.pdb"))
    print("\nbuilt %s  (%.1fs)" % (exe, time.time() - t0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
