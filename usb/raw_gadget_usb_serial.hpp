#pragma once

#include <linux/usb/ch9.h>
#include <linux/usb/raw_gadget.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <string>
#include <atomic>

// Shared Linux raw-gadget helper layer for the USB serial mocks.
// Requires: modprobe dummy_hcd && modprobe raw_gadget

struct UdcEndpoint {
    int ep_num = -1;
    uint8_t addr = 0;
    uint8_t attrs = 0;
    uint16_t max_packet = 64;
};

struct RawGadgetDevice {
    int fd = -1;
    std::atomic<bool> running{true};
    std::vector<UdcEndpoint> udc_eps;

    bool open_and_init(const std::string& device, const char* driver = "dummy_udc") {
        fd = ::open("/dev/raw-gadget", O_RDWR | O_CLOEXEC);
        if (fd < 0) {
            perror("open(/dev/raw-gadget)");
            return false;
        }
        struct usb_raw_init init{};
        std::strncpy(reinterpret_cast<char*>(init.driver_name), driver,
                     sizeof(init.driver_name) - 1);
        std::strncpy(reinterpret_cast<char*>(init.device_name), device.c_str(),
                     sizeof(init.device_name) - 1);
        init.speed = USB_SPEED_FULL;
        if (ioctl(fd, USB_RAW_IOCTL_INIT, &init) < 0) {
            perror("USB_RAW_IOCTL_INIT");
            close(fd);
            fd = -1;
            return false;
        }
        if (ioctl(fd, USB_RAW_IOCTL_RUN, 0) < 0) {
            perror("USB_RAW_IOCTL_RUN");
            close(fd);
            fd = -1;
            return false;
        }
        return true;
    }

    ~RawGadgetDevice() {
        running = false;
        if (fd >= 0) {
            ::close(fd);
            fd = -1;
        }
    }

    int get_eps_info(struct usb_raw_eps_info& info) {
        std::memset(&info, 0, sizeof(info));
        return ioctl(fd, USB_RAW_IOCTL_EPS_INFO, &info);
    }

    int ep0_write(const void* data, uint16_t len, uint16_t wLength) {
        uint16_t to_send = (len < wLength) ? len : wLength;
        std::vector<uint8_t> buf(sizeof(struct usb_raw_ep_io) + to_send);
        auto* io = reinterpret_cast<struct usb_raw_ep_io*>(buf.data());
        io->ep = 0;
        io->flags = 0;
        io->length = to_send;
        if (to_send > 0 && data) {
            std::memcpy(io->data, data, to_send);
        }
        return ioctl(fd, USB_RAW_IOCTL_EP0_WRITE, io);
    }

    int ep0_read(void* data, uint16_t wLength) {
        std::vector<uint8_t> buf(sizeof(struct usb_raw_ep_io) + wLength);
        auto* io = reinterpret_cast<struct usb_raw_ep_io*>(buf.data());
        io->ep = 0;
        io->flags = 0;
        io->length = wLength;
        int rc = ioctl(fd, USB_RAW_IOCTL_EP0_READ, io);
        if (rc > 0 && data) {
            std::memcpy(data, io->data, static_cast<size_t>(rc));
        }
        return rc;
    }

    void ep0_stall() {
        ioctl(fd, USB_RAW_IOCTL_EP0_STALL, 0);
    }

    bool endpoint_address_used(uint8_t address) const {
        for (const auto& ep : udc_eps) {
            if (ep.addr == address) {
                return true;
            }
        }
        return false;
    }

    // Enable a non-control endpoint. The advertised address is preserved
    // whenever a configurable (ANY) endpoint is available; a differently
    // numbered fixed endpoint is only used as a fallback and the descriptor
    // address is then patched to match it.
    int enable_endpoint(const struct usb_endpoint_descriptor& desc,
                        uint8_t* actual_addr = nullptr) {
        struct usb_raw_eps_info info{};
        int count = get_eps_info(info);
        if (count < 0) {
            return -1;
        }

        bool want_in = (desc.bEndpointAddress & USB_DIR_IN) != 0;
        uint8_t want_num = desc.bEndpointAddress & 0x0f;
        uint8_t want_type = desc.bmAttributes & USB_ENDPOINT_XFERTYPE_MASK;
        uint16_t want_max = __le16_to_cpu(desc.wMaxPacketSize);

        for (int pass = 0; pass < 3; ++pass) {
            for (int i = 0; i < count; ++i) {
                const auto& ep = info.eps[i];
                if (want_in && !ep.caps.dir_in) {
                    continue;
                }
                if (!want_in && !ep.caps.dir_out) {
                    continue;
                }
                if (want_type == USB_ENDPOINT_XFER_BULK && !ep.caps.type_bulk) {
                    continue;
                }
                if (want_type == USB_ENDPOINT_XFER_INT && !ep.caps.type_int) {
                    continue;
                }
                if (want_type == USB_ENDPOINT_XFER_ISOC && !ep.caps.type_iso) {
                    continue;
                }
                if (want_type == USB_ENDPOINT_XFER_CONTROL && !ep.caps.type_control) {
                    continue;
                }
                if (ep.limits.maxpacket_limit &&
                    ep.limits.maxpacket_limit < want_max) {
                    continue;
                }

                bool configurable = (ep.addr == USB_RAW_EP_ADDR_ANY);
                if (pass == 0 && (configurable || ep.addr != want_num)) {
                    continue;
                }
                if (pass == 1 && !configurable) {
                    continue;
                }
                if (pass == 2 && (configurable || ep.addr == want_num)) {
                    continue;
                }

                struct usb_endpoint_descriptor patched = desc;
                if (configurable) {
                    patched.bEndpointAddress =
                        (want_in ? USB_DIR_IN : USB_DIR_OUT) | want_num;
                } else {
                    patched.bEndpointAddress =
                        (want_in ? USB_DIR_IN : USB_DIR_OUT) | (ep.addr & 0x0f);
                }

                if (endpoint_address_used(patched.bEndpointAddress)) {
                    continue;
                }

                int ep_handle = ioctl(fd, USB_RAW_IOCTL_EP_ENABLE, &patched);
                if (ep_handle >= 0) {
                    udc_eps.push_back({
                        ep_handle,
                        patched.bEndpointAddress,
                        patched.bmAttributes,
                        __le16_to_cpu(patched.wMaxPacketSize),
                    });
                    if (actual_addr) {
                        *actual_addr = patched.bEndpointAddress;
                    }
                    return ep_handle;
                }
            }
        }
        return -1;
    }

    int ep_write(int ep_handle, const void* data, uint32_t len) {
        std::vector<uint8_t> buf(sizeof(struct usb_raw_ep_io) + len);
        auto* io = reinterpret_cast<struct usb_raw_ep_io*>(buf.data());
        io->ep = static_cast<uint16_t>(ep_handle);
        io->flags = 0;
        io->length = len;
        if (len > 0 && data) {
            std::memcpy(io->data, data, len);
        }
        return ioctl(fd, USB_RAW_IOCTL_EP_WRITE, io);
    }

    int ep_read(int ep_handle, void* data, uint32_t max_len) {
        std::vector<uint8_t> buf(sizeof(struct usb_raw_ep_io) + max_len);
        auto* io = reinterpret_cast<struct usb_raw_ep_io*>(buf.data());
        io->ep = static_cast<uint16_t>(ep_handle);
        io->flags = 0;
        io->length = max_len;
        int rc = ioctl(fd, USB_RAW_IOCTL_EP_READ, io);
        if (rc > 0 && data) {
            std::memcpy(data, io->data, static_cast<size_t>(rc));
        }
        return rc;
    }
};

inline void write_usb_string_desc(std::vector<uint8_t>& out, const char* ascii) {
    size_t len = std::strlen(ascii);
    out.resize(2 + len * 2);
    out[0] = static_cast<uint8_t>(out.size());
    out[1] = USB_DT_STRING;
    for (size_t i = 0; i < len; ++i) {
        out[2 + i * 2] = static_cast<uint8_t>(ascii[i]);
        out[2 + i * 2 + 1] = 0x00;
    }
}
