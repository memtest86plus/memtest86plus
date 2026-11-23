#pragma once

#include "raw_gadget_usb_serial.hpp"

#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class PacketLog {
public:
    explicit PacketLog(int fd = -1) : fd_(fd), start_(std::chrono::steady_clock::now()) {}

    void set_fd(int fd) { fd_ = fd; }

    void line(const char* tag, const char* fmt, ...) {
        va_list args;
        va_start(args, fmt);
        vline(tag, fmt, args);
        va_end(args);
    }

    void setup(const char* tag, const struct usb_ctrlrequest& ctrl) {
        line(tag, "ctrl type=0x%02x req=0x%02x value=0x%04x index=0x%04x len=%u",
             ctrl.bRequestType, ctrl.bRequest,
             __le16_to_cpu(ctrl.wValue), __le16_to_cpu(ctrl.wIndex),
             __le16_to_cpu(ctrl.wLength));
    }

    void data(const char* tag, const char* direction, const void* data, size_t len) {
        line(tag, "%s %zu bytes%s", direction, len, len ? ":" : "");
        if (len && data) {
            hexdump(tag, direction, static_cast<const uint8_t*>(data), len);
        }
    }

    void bulk(const char* tag, const char* direction, int endpoint,
              const void* data, size_t len) {
        line(tag, "bulk-%s ep=%d len=%zu", direction, endpoint & 0x0f, len);
        if (len) {
            hexdump(tag, direction, static_cast<const uint8_t*>(data), len);
        }
    }

private:
    int fd_ = -1;
    std::mutex mutex_;
    std::chrono::steady_clock::time_point start_;

    void write_all(const char* data, size_t len) {
        while (len) {
            ssize_t n = ::write(fd_ >= 0 ? fd_ : STDERR_FILENO, data, len);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return;
            }
            data += n;
            len -= static_cast<size_t>(n);
        }
    }

    void vline(const char* tag, const char* fmt, va_list args) {
        char body[1024];
        std::vsnprintf(body, sizeof(body), fmt, args);
        auto elapsed = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - start_).count();
        char out[1200];
        int n = std::snprintf(out, sizeof(out), "[%10.6f] [%s] %s\n",
                              elapsed, tag ? tag : "mock", body);
        if (n < 0) {
            return;
        }
        size_t len = static_cast<size_t>(n);
        if (len >= sizeof(out)) {
            len = sizeof(out) - 1;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        write_all(out, len);
    }

    void hexdump(const char* tag, const char* direction,
                 const uint8_t* data, size_t len) {
        const size_t limit = 256;
        size_t shown = len < limit ? len : limit;
        std::string text;
        text.reserve(shown * 4 + 64);
        char prefix[128];
        std::snprintf(prefix, sizeof(prefix), "[%s] %s", tag ? tag : "mock",
                      direction ? direction : "data");
        for (size_t offset = 0; offset < shown; offset += 16) {
            char row[128];
            int n = std::snprintf(row, sizeof(row), "\n  %04zx:", offset);
            text.append(row, static_cast<size_t>(n));
            size_t end = offset + 16 < shown ? offset + 16 : shown;
            for (size_t i = offset; i < end; ++i) {
                std::snprintf(row, sizeof(row), " %02x", data[i]);
                text.append(row);
            }
            for (size_t i = end; i < offset + 16; ++i) {
                text.append("   ");
            }
            text.append("  |");
            for (size_t i = offset; i < end; ++i) {
                uint8_t c = data[i];
                text.push_back(c >= 0x20 && c < 0x7f ? static_cast<char>(c) : '.');
            }
            text.push_back('|');
        }
        if (shown < len) {
            char tail[96];
            std::snprintf(tail, sizeof(tail), "\n  ... %zu more bytes", len - shown);
            text.append(tail);
        }
        text.push_back('\n');
        std::lock_guard<std::mutex> lock(mutex_);
        write_all(text.data(), text.size());
    }
};

struct MockContext {
    RawGadgetDevice& dev;
    PacketLog& log;
    const char* tag;

    int write(const void* data, uint16_t len, uint16_t wLength) {
        int rc = dev.ep0_write(data, len, wLength);
        size_t actual = len < wLength ? len : wLength;
        log.data(tag, "ep0-in", data, actual);
        return rc;
    }

    int read(void* data, uint16_t length) {
        int rc = dev.ep0_read(data, length);
        if (rc > 0 && data) {
            log.data(tag, "ep0-out", data, static_cast<size_t>(rc));
        } else if (length == 0) {
            log.line(tag, "ep0-status/ack");
        }
        return rc;
    }

    void ack(uint16_t length = 0) {
        read(nullptr, length);
    }

    void stall(const char* why = nullptr) {
        if (why) {
            log.line(tag, "stall: %s", why);
        } else {
            log.line(tag, "stall");
        }
        dev.ep0_stall();
    }
};

class UsbSerialBackend {
public:
    virtual ~UsbSerialBackend() = default;

    virtual const char* name() const = 0;
    virtual const struct usb_device_descriptor& device_descriptor() const = 0;
    virtual std::vector<uint8_t> config_descriptor() const = 0;
    virtual const char* string_descriptor(uint8_t index) const = 0;

    virtual bool handle_vendor(const struct usb_ctrlrequest& ctrl,
                               MockContext& ctx) = 0;
    virtual bool handle_class(const struct usb_ctrlrequest& ctrl,
                              MockContext& ctx) {
        (void)ctrl;
        (void)ctx;
        return false;
    }

    virtual size_t prepare_in(const uint8_t* src, size_t len,
                              uint8_t* dst, size_t capacity) {
        if (len > capacity) {
            len = capacity;
        }
        if (len) {
            std::memcpy(dst, src, len);
        }
        return len;
    }

    virtual void reset(MockContext& ctx) {
        ctx.log.line(name(), "reset");
    }
};

template <typename T>
std::vector<uint8_t> bytes_of(const T& value) {
    const auto* begin = reinterpret_cast<const uint8_t*>(&value);
    return std::vector<uint8_t>(begin, begin + sizeof(T));
}

std::unique_ptr<UsbSerialBackend> make_ch340_backend();
std::unique_ptr<UsbSerialBackend> make_cp2102_backend();
std::unique_ptr<UsbSerialBackend> make_pl2303_backend();
std::unique_ptr<UsbSerialBackend> make_ftdi232_backend();
std::unique_ptr<UsbSerialBackend> make_ch9102x_backend();
