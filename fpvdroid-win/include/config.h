/* Hand-written config.h for libusb 1.0.28 built with clang/mingw on Windows.
 *
 * Upstream generates this with autotools or CMake; the code itself picks its
 * Windows WinUSB/USBDK backends from _WIN32, so this only has to say which C
 * library headers exist and that logging is on. It must be found before
 * libusb/msvc/config.h, which exists only to reject non-MSVC builds.
 */
#ifndef LIBUSB_CONFIG_H
#define LIBUSB_CONFIG_H

#define PLATFORM_WINDOWS 1

#define ENABLE_LOGGING 1

#define DEFAULT_VISIBILITY __attribute__((visibility("default")))
#define PRINTF_FORMAT(a, b) __attribute__((__format__(__printf__, a, b)))

#define HAVE_CTYPE_H 1
#define HAVE_ERRNO_H 1
#define HAVE_FCNTL_H 1
#define HAVE_INTTYPES_H 1
#define HAVE_LIMITS_H 1
#define HAVE_SIGNAL_H 1
#define HAVE_STDARG_H 1
#define HAVE_STDDEF_H 1
#define HAVE_STDINT_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_STRINGS_H 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_TIME_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_TIME_H 1
#define HAVE_UNISTD_H 1

#define PACKAGE "libusb-1.0"
#define PACKAGE_VERSION "1.0.28"

#endif /* LIBUSB_CONFIG_H */
