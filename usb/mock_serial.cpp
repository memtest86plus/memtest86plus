// Single raw-gadget USB serial mock binary with selectable backends.
//
// One process emulates one USB device. The guest payload is written to
// serial.log, mirrored to a PTY for screen/tmux, and MTLOG lines are also
// split into mtlog.log. All control and bulk traffic is logged to usb.log.

#include "mock_backend.hpp"

#include <fcntl.h>
#include <pty.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct Options {
    std::string backend;
    std::string udc = "dummy_udc.0";
    std::string runtime_dir = ".";
    std::string payload_log;
    std::string mtlog_log;
    std::string usb_log;
    std::string console_link;
    bool no_pty = false;
};

void usage(const char* argv0) {
    std::fprintf(stderr,
        "usage: %s --backend NAME [options]\n"
        "  --backend NAME        ch340, cp2102, pl2303, ftdi232, ch9102x\n"
        "  --udc NAME            UDC to bind (default dummy_udc.0)\n"
        "  --runtime-dir DIR     directory for default log and PTY paths\n"
        "  --payload-log PATH    raw guest payload (default DIR/serial.log)\n"
        "  --mtlog-log PATH      extracted MTLOG lines (default DIR/mtlog.log)\n"
        "  --usb-log PATH        USB packet log (default DIR/usb.log)\n"
        "  --console-link PATH   PTY symlink (default DIR/console)\n"
        "  --no-pty              disable the live console PTY\n",
        argv0);
}

bool parse_options(int argc, char** argv, Options& opts) {
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto value = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "%s requires a value\n", name);
                return nullptr;
            }
            return argv[++i];
        };
        if (arg == "--backend") {
            const char* v = value("--backend");
            if (!v) return false;
            opts.backend = v;
        } else if (arg == "--udc") {
            const char* v = value("--udc");
            if (!v) return false;
            opts.udc = v;
        } else if (arg == "--runtime-dir") {
            const char* v = value("--runtime-dir");
            if (!v) return false;
            opts.runtime_dir = v;
        } else if (arg == "--payload-log") {
            const char* v = value("--payload-log");
            if (!v) return false;
            opts.payload_log = v;
        } else if (arg == "--mtlog-log") {
            const char* v = value("--mtlog-log");
            if (!v) return false;
            opts.mtlog_log = v;
        } else if (arg == "--usb-log") {
            const char* v = value("--usb-log");
            if (!v) return false;
            opts.usb_log = v;
        } else if (arg == "--console-link") {
            const char* v = value("--console-link");
            if (!v) return false;
            opts.console_link = v;
        } else if (arg == "--no-pty") {
            opts.no_pty = true;
        } else if (arg == "--help" || arg == "-h") {
            usage(argv[0]);
            std::exit(0);
        } else {
            std::fprintf(stderr, "unknown argument: %s\n", arg.c_str());
            return false;
        }
    }
    if (opts.backend.empty()) {
        std::fprintf(stderr, "--backend is required\n");
        return false;
    }
    if (opts.payload_log.empty()) {
        opts.payload_log = (fs::path(opts.runtime_dir) / "serial.log").string();
    }
    if (opts.mtlog_log.empty()) {
        opts.mtlog_log = (fs::path(opts.runtime_dir) / "mtlog.log").string();
    }
    if (opts.usb_log.empty()) {
        opts.usb_log = (fs::path(opts.runtime_dir) / "usb.log").string();
    }
    if (opts.console_link.empty()) {
        opts.console_link = (fs::path(opts.runtime_dir) / "console").string();
    }
    return true;
}

std::unique_ptr<UsbSerialBackend> make_backend(const std::string& name) {
    if (name == "ch340" || name == "ch341") {
        return make_ch340_backend();
    }
    if (name == "cp2102" || name == "cp210x") {
        return make_cp2102_backend();
    }
    if (name == "pl2303") {
        return make_pl2303_backend();
    }
    if (name == "ftdi232" || name == "ft232") {
        return make_ftdi232_backend();
    }
    if (name == "ch9102x" || name == "ch9102") {
        return make_ch9102x_backend();
    }
    return nullptr;
}

int open_log(const std::string& path) {
    int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        std::fprintf(stderr, "open(%s): %s\n", path.c_str(), std::strerror(errno));
    }
    return fd;
}

class PayloadSink {
public:
    PayloadSink(int serial_fd, int mtlog_fd)
        : serial_fd_(serial_fd), mtlog_fd_(mtlog_fd) {}

    void write(const uint8_t* data, size_t len) {
        write_fd(serial_fd_, data, len);
        for (size_t i = 0; i < len; ++i) {
            char c = static_cast<char>(data[i]);
            if (c == '\n') {
                if (line_.rfind("MTLOG ", 0) == 0) {
                    if (!line_.empty() && line_.back() == '\r') {
                        line_.pop_back();
                    }
                    line_.push_back('\n');
                    write_fd(mtlog_fd_, reinterpret_cast<const uint8_t*>(line_.data()),
                             line_.size());
                }
                line_.clear();
            } else if (line_.size() < 4096) {
                line_.push_back(c);
            }
        }
    }

private:
    int serial_fd_ = -1;
    int mtlog_fd_ = -1;
    std::string line_;

    static void write_fd(int fd, const uint8_t* data, size_t len) {
        if (fd < 0) {
            return;
        }
        while (len) {
            ssize_t n = ::write(fd, data, len);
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
};

class ConsolePty {
public:
    ~ConsolePty() {
        if (master_ >= 0) {
            ::close(master_);
        }
        if (slave_ >= 0) {
            ::close(slave_);
        }
    }

    bool open_link(const std::string& link, PacketLog& log, const char* tag) {
        if (::openpty(&master_, &slave_, nullptr, nullptr, nullptr) < 0) {
            log.line(tag, "openpty failed: %s", std::strerror(errno));
            return false;
        }
        struct termios tio{};
        if (tcgetattr(slave_, &tio) == 0) {
            cfmakeraw(&tio);
            cfsetispeed(&tio, B115200);
            cfsetospeed(&tio, B115200);
            tio.c_cflag |= CLOCAL | CREAD;
            tio.c_cflag &= ~CRTSCTS;
            tio.c_cc[VMIN] = 0;
            tio.c_cc[VTIME] = 0;
            tcsetattr(slave_, TCSANOW, &tio);
        }
        struct winsize ws{};
        ws.ws_col = 80;
        ws.ws_row = 25;
        ioctl(slave_, TIOCSWINSZ, &ws);
        int flags = fcntl(master_, F_GETFL, 0);
        if (flags >= 0) {
            fcntl(master_, F_SETFL, flags | O_NONBLOCK);
        }
        const char* slave_path = ttyname(slave_);
        if (!slave_path) {
            log.line(tag, "ttyname failed: %s", std::strerror(errno));
            return false;
        }
        ::unlink(link.c_str());
        if (::symlink(slave_path, link.c_str()) < 0) {
            log.line(tag, "symlink(%s): %s", link.c_str(), std::strerror(errno));
        }
        log.line(tag, "console PTY %s -> %s", slave_path, link.c_str());
        std::fprintf(stderr,
                     "[mock] console: screen %s   (or: tmux new-session -s usb-mock 'screen %s')\n",
                     link.c_str(), link.c_str());
        return true;
    }

    void write(const uint8_t* data, size_t len) {
        if (master_ < 0) {
            return;
        }
        drain_input();
        while (len) {
            ssize_t n = ::write(master_, data, len);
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

private:
    int master_ = -1;
    int slave_ = -1;

    void drain_input() {
        uint8_t tmp[256];
        while (::read(master_, tmp, sizeof(tmp)) > 0) {
        }
    }
};

struct UsbConfig {
    std::vector<uint8_t> bytes;
    uint8_t max_power = 50;
};

UsbConfig read_config(const UsbSerialBackend& backend) {
    UsbConfig out;
    out.bytes = backend.config_descriptor();
    if (out.bytes.size() >= 9) {
        out.max_power = out.bytes[8];
    }
    return out;
}

bool prepare_endpoints(RawGadgetDevice& dev, UsbConfig& config,
                       PacketLog& log, const char* tag) {
    size_t offset = 0;
    while (offset + 2 <= config.bytes.size()) {
        uint8_t length = config.bytes[offset];
        uint8_t type = config.bytes[offset + 1];
        if (length < 2 || offset + length > config.bytes.size()) {
            log.line(tag, "malformed configuration descriptor at offset %zu", offset);
            return false;
        }
        if (type == USB_DT_ENDPOINT && length >= sizeof(struct usb_endpoint_descriptor)) {
            struct usb_endpoint_descriptor desc{};
            std::memcpy(&desc, config.bytes.data() + offset, sizeof(desc));
            uint8_t actual = 0;
            int handle = dev.enable_endpoint(desc, &actual);
            if (handle < 0) {
                log.line(tag, "EP_ENABLE failed addr=0x%02x type=%u",
                         desc.bEndpointAddress,
                         desc.bmAttributes & USB_ENDPOINT_XFERTYPE_MASK);
                return false;
            }
            if (actual != desc.bEndpointAddress) {
                config.bytes[offset + 2] = actual;
                log.line(tag,
                         "EP_ENABLE addr=0x%02x remapped to 0x%02x handle=%d type=%u max=%u",
                         desc.bEndpointAddress, actual, handle,
                         desc.bmAttributes & USB_ENDPOINT_XFERTYPE_MASK,
                         __le16_to_cpu(desc.wMaxPacketSize));
            } else {
                log.line(tag, "EP_ENABLE addr=0x%02x handle=%d type=%u max=%u",
                         desc.bEndpointAddress, handle,
                         desc.bmAttributes & USB_ENDPOINT_XFERTYPE_MASK,
                         __le16_to_cpu(desc.wMaxPacketSize));
            }
        }
        offset += length;
    }
    return true;
}

void send_device_descriptor(MockContext& ctx, const UsbSerialBackend& backend,
                            uint16_t wLength) {
    const auto& desc = backend.device_descriptor();
    ctx.write(&desc, sizeof(desc), wLength);
}

void send_config_descriptor(MockContext& ctx, const UsbConfig& config,
                            uint16_t wLength) {
    ctx.write(config.bytes.data(), static_cast<uint16_t>(config.bytes.size()), wLength);
}

void send_string_descriptor(MockContext& ctx, const UsbSerialBackend& backend,
                            uint8_t index, uint16_t wLength) {
    if (index == 0) {
        const uint8_t lang[] = {4, USB_DT_STRING, 0x09, 0x04};
        ctx.write(lang, sizeof(lang), wLength);
        return;
    }
    const char* text = backend.string_descriptor(index);
    if (!text) {
        ctx.stall("unsupported string descriptor");
        return;
    }
    std::vector<uint8_t> desc;
    write_usb_string_desc(desc, text);
    ctx.write(desc.data(), static_cast<uint16_t>(desc.size()), wLength);
}

struct IoState {
    std::atomic<bool> running{false};
};

void start_io_thread(RawGadgetDevice& dev, UsbSerialBackend& backend,
                     PacketLog& log, PayloadSink& payload, ConsolePty& pty,
                     int ep_out, int ep_in, IoState& io) {
    if (io.running.exchange(true)) {
        return;
    }
    const char* tag = backend.name();
    std::thread([&dev, &backend, &log, &payload, &pty, ep_out, ep_in, &io, tag]() {
        std::vector<uint8_t> rx(512);
        std::vector<uint8_t> tx(1024);
        while (dev.running) {
            int n = dev.ep_read(ep_out, rx.data(), static_cast<uint32_t>(rx.size()));
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                log.line(tag, "bulk-out read stopped: %s", std::strerror(errno));
                break;
            }
            if (n == 0) {
                continue;
            }
            log.bulk(tag, "out", ep_out, rx.data(), static_cast<size_t>(n));
            payload.write(rx.data(), static_cast<size_t>(n));
            pty.write(rx.data(), static_cast<size_t>(n));
            size_t out_len = backend.prepare_in(rx.data(), static_cast<size_t>(n),
                                                tx.data(), tx.size());
            int rc = dev.ep_write(ep_in, tx.data(), static_cast<uint32_t>(out_len));
            if (rc < 0) {
                log.line(tag, "bulk-in write failed: %s", std::strerror(errno));
            } else {
                log.bulk(tag, "in", ep_in, tx.data(), out_len);
            }
        }
        io.running = false;
    }).detach();
}

void handle_standard(RawGadgetDevice& dev, PacketLog& log, UsbSerialBackend& backend,
                     MockContext& ctx, PayloadSink& payload, ConsolePty& pty,
                     UsbConfig& config,
                     bool& endpoints_enabled, bool& configured,
                     int& ep_out, int& ep_in, IoState& io,
                     const struct usb_ctrlrequest& ctrl) {
    uint16_t wValue = __le16_to_cpu(ctrl.wValue);
    uint16_t wLength = __le16_to_cpu(ctrl.wLength);
    bool dir_in = (ctrl.bRequestType & USB_DIR_IN) != 0;
    const char* tag = backend.name();

    switch (ctrl.bRequest) {
        case USB_REQ_GET_DESCRIPTOR: {
            uint8_t desc_type = wValue >> 8;
            uint8_t desc_index = wValue & 0xFF;
            if (desc_type == USB_DT_DEVICE) {
                send_device_descriptor(ctx, backend, wLength);
            } else if (desc_type == USB_DT_CONFIG) {
                send_config_descriptor(ctx, config, wLength);
            } else if (desc_type == USB_DT_STRING) {
                send_string_descriptor(ctx, backend, desc_index, wLength);
            } else {
                ctx.stall("unsupported descriptor");
            }
            return;
        }
        case USB_REQ_SET_CONFIGURATION: {
            uint8_t value = wValue & 0xFF;
            if (value == 0) {
                configured = false;
                ctx.ack(wLength);
                return;
            }
            if (!endpoints_enabled) {
                if (!prepare_endpoints(dev, config, log, tag)) {
                    ctx.stall("endpoint enable failed");
                    return;
                }
                endpoints_enabled = true;
            }
            ep_out = -1;
            ep_in = -1;
            for (const auto& ep : dev.udc_eps) {
                uint8_t type = ep.attrs & USB_ENDPOINT_XFERTYPE_MASK;
                if (type != USB_ENDPOINT_XFER_BULK) {
                    continue;
                }
                if ((ep.addr & USB_DIR_IN) && ep_in < 0) {
                    ep_in = ep.ep_num;
                }
                if (!(ep.addr & USB_DIR_IN) && ep_out < 0) {
                    ep_out = ep.ep_num;
                }
            }
            log.line(tag, "bulk endpoints out=%d in=%d", ep_out, ep_in);
            if (ioctl(dev.fd, USB_RAW_IOCTL_VBUS_DRAW, config.max_power) < 0) {
                log.line(tag, "VBUS_DRAW failed: %s", std::strerror(errno));
            }
            if (ioctl(dev.fd, USB_RAW_IOCTL_CONFIGURE, 0) < 0) {
                ctx.stall("USB_RAW_IOCTL_CONFIGURE failed");
                return;
            }
            configured = true;
            ctx.ack(wLength);
            if (ep_out >= 0 && ep_in >= 0) {
                start_io_thread(dev, backend, log, payload, pty, ep_out, ep_in, io);
            }
            return;
        }
        case USB_REQ_GET_CONFIGURATION: {
            uint8_t value = configured ? 1 : 0;
            ctx.write(&value, 1, wLength);
            return;
        }
        case USB_REQ_GET_INTERFACE: {
            uint8_t value = 0;
            ctx.write(&value, 1, wLength);
            return;
        }
        case USB_REQ_SET_INTERFACE:
        case USB_REQ_SET_ADDRESS:
            ctx.ack(wLength);
            return;
        case USB_REQ_GET_STATUS: {
            uint8_t status[2] = {0, 0};
            ctx.write(status, sizeof(status), wLength);
            return;
        }
        case USB_REQ_SET_FEATURE:
        case USB_REQ_CLEAR_FEATURE:
            ctx.ack(wLength);
            return;
        default:
            ctx.stall("unsupported standard request");
            (void)dir_in;
            return;
    }
}

const char* event_name(uint32_t type) {
    switch (type) {
        case USB_RAW_EVENT_CONNECT: return "connect";
        case USB_RAW_EVENT_CONTROL: return "control";
        case USB_RAW_EVENT_SUSPEND: return "suspend";
        case USB_RAW_EVENT_RESUME: return "resume";
        case USB_RAW_EVENT_RESET: return "reset";
        case USB_RAW_EVENT_DISCONNECT: return "disconnect";
        default: return "unknown";
    }
}

} // namespace

int main(int argc, char** argv) {
    Options opts;
    if (!parse_options(argc, argv, opts)) {
        usage(argv[0]);
        return 1;
    }
    std::error_code ec;
    fs::create_directories(opts.runtime_dir, ec);
    if (ec) {
        std::fprintf(stderr, "create_directories(%s): %s\n",
                     opts.runtime_dir.c_str(), ec.message().c_str());
        return 1;
    }

    auto backend = make_backend(opts.backend);
    if (!backend) {
        std::fprintf(stderr, "unknown backend: %s\n", opts.backend.c_str());
        return 1;
    }

    ::signal(SIGPIPE, SIG_IGN);
    int usb_fd = open_log(opts.usb_log);
    PacketLog log(usb_fd);
    int serial_fd = open_log(opts.payload_log);
    int mtlog_fd = open_log(opts.mtlog_log);
    PayloadSink payload(serial_fd, mtlog_fd);
    ConsolePty pty;

    RawGadgetDevice dev;
    if (!dev.open_and_init(opts.udc)) {
        return 1;
    }

    log.line(backend->name(), "mock started udc=%s backend=%s",
             opts.udc.c_str(), backend->name());
    if (!opts.no_pty && !pty.open_link(opts.console_link, log, backend->name())) {
        log.line(backend->name(), "continuing without live PTY");
    }

    UsbConfig config = read_config(*backend);
    IoState io;
    MockContext ctx{dev, log, backend->name()};

    bool endpoints_enabled = false;
    bool configured = false;
    int ep_out = -1;
    int ep_in = -1;

    std::vector<uint8_t> event_buf(sizeof(struct usb_raw_event) +
                                   sizeof(struct usb_ctrlrequest));
    auto* event = reinterpret_cast<struct usb_raw_event*>(event_buf.data());
    while (dev.running) {
        event->length = sizeof(struct usb_ctrlrequest);
        int rc = ioctl(dev.fd, USB_RAW_IOCTL_EVENT_FETCH, event);
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            log.line(backend->name(), "EVENT_FETCH stopped: %s", std::strerror(errno));
            break;
        }
        log.line(backend->name(), "event %s len=%u",
                 event_name(event->type), event->length);

        switch (event->type) {
            case USB_RAW_EVENT_CONNECT:
                if (!endpoints_enabled) {
                    if (!prepare_endpoints(dev, config, log, backend->name())) {
                        log.line(backend->name(), "endpoint setup failed; stopping");
                        dev.running = false;
                    } else {
                        endpoints_enabled = true;
                    }
                }
                break;
            case USB_RAW_EVENT_CONTROL: {
                if (event->length < sizeof(struct usb_ctrlrequest)) {
                    log.line(backend->name(), "short control event");
                    break;
                }
                struct usb_ctrlrequest ctrl{};
                std::memcpy(&ctrl, event->data, sizeof(ctrl));
                log.setup(backend->name(), ctrl);
                uint8_t req_type = ctrl.bRequestType & USB_TYPE_MASK;
                if (req_type == USB_TYPE_STANDARD) {
                    handle_standard(dev, log, *backend, ctx, payload, pty, config,
                                    endpoints_enabled, configured,
                                    ep_out, ep_in, io, ctrl);
                } else if (req_type == USB_TYPE_VENDOR) {
                    if (!backend->handle_vendor(ctrl, ctx)) {
                        ctx.stall("unhandled vendor request");
                    }
                } else if (req_type == USB_TYPE_CLASS) {
                    if (!backend->handle_class(ctrl, ctx)) {
                        ctx.stall("unhandled class request");
                    }
                } else {
                    ctx.stall("unsupported request type");
                }
                break;
            }
            case USB_RAW_EVENT_RESET:
                backend->reset(ctx);
                configured = false;
                break;
            case USB_RAW_EVENT_DISCONNECT:
                backend->reset(ctx);
                configured = false;
                break;
            case USB_RAW_EVENT_SUSPEND:
            case USB_RAW_EVENT_RESUME:
                break;
            default:
                break;
        }
    }

    dev.running = false;
    // The I/O thread may still be blocked in an ioctl; process teardown is
    // immediate and all logs are written directly to file descriptors.
    std::_Exit(0);
}
