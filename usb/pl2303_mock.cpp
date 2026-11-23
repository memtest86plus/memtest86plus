// Prolific PL2303 (HXD / TA / GL) USB-to-Serial Mock
// VID: 0x067B, PID: 0x2303
// Derived from Linux kernel drivers/usb/serial/pl2303.c

#include "mock_backend.hpp"

#include <map>

constexpr uint8_t PL2303_VENDOR_WRITE_REQUEST = 0x01;
constexpr uint8_t PL2303_VENDOR_READ_REQUEST  = 0x01;
constexpr uint8_t PL2303_SET_LINE_REQUEST     = 0x20;
constexpr uint8_t PL2303_GET_LINE_REQUEST     = 0x21;
constexpr uint8_t PL2303_SET_CONTROL_REQUEST  = 0x22;
constexpr uint8_t PL2303_BREAK_REQUEST        = 0x23;

#pragma pack(push, 1)
struct Pl2303LineCoding {
    uint32_t dwDTERate;
    uint8_t  bCharFormat;
    uint8_t  bParityType;
    uint8_t  bDataBits;
};

struct Pl2303ConfigBundle {
    struct usb_config_descriptor cfg;
    struct usb_interface_descriptor intf;
    struct usb_endpoint_descriptor ep_int_in;
    struct usb_endpoint_descriptor ep_bulk_out;
    struct usb_endpoint_descriptor ep_bulk_in;
};
#pragma pack(pop)

struct Pl2303State {
    Pl2303LineCoding line{ __cpu_to_le32(9600), 0, 0, 8 };
    uint16_t control_lines = 0;
    std::map<uint16_t, uint8_t> regs;

    Pl2303State() {
        regs[0x8484] = 0x02;
        regs[0x8383] = 0x00;
        regs[0x0404] = 0x00;
    }
};

static const struct usb_device_descriptor g_dev_desc = {
    sizeof(struct usb_device_descriptor),
    USB_DT_DEVICE,
    __cpu_to_le16(0x0110),
    0x00,
    0x00,
    0x00,
    64,
    __cpu_to_le16(0x067B),
    __cpu_to_le16(0x2303),
    __cpu_to_le16(0x0300),
    1, 2, 0, 1
};

static const Pl2303ConfigBundle g_cfg_bundle = {
    { sizeof(struct usb_config_descriptor), USB_DT_CONFIG, __cpu_to_le16(sizeof(Pl2303ConfigBundle)), 1, 1, 0, USB_CONFIG_ATT_ONE, 50 },
    { sizeof(struct usb_interface_descriptor), USB_DT_INTERFACE, 0, 0, 3, 0xFF, 0x00, 0x00, 0 },
    { sizeof(struct usb_endpoint_descriptor), USB_DT_ENDPOINT, USB_DIR_IN  | 0x01, USB_ENDPOINT_XFER_INT,  __cpu_to_le16(10), 1, 0, 0 },
    { sizeof(struct usb_endpoint_descriptor), USB_DT_ENDPOINT, USB_DIR_OUT | 0x02, USB_ENDPOINT_XFER_BULK, __cpu_to_le16(64), 0, 0, 0 },
    { sizeof(struct usb_endpoint_descriptor), USB_DT_ENDPOINT, USB_DIR_IN  | 0x03, USB_ENDPOINT_XFER_BULK, __cpu_to_le16(64), 0, 0, 0 }
};

class Pl2303Backend : public UsbSerialBackend {
public:
    const char* name() const override { return "pl2303"; }

    const struct usb_device_descriptor& device_descriptor() const override {
        return g_dev_desc;
    }

    std::vector<uint8_t> config_descriptor() const override {
        return bytes_of(g_cfg_bundle);
    }

    const char* string_descriptor(uint8_t index) const override {
        switch (index) {
            case 1: return "Prolific Technology Inc.";
            case 2: return "USB-Serial Controller (PL2303 Mock)";
            default: return nullptr;
        }
    }

    bool handle_vendor(const struct usb_ctrlrequest& ctrl,
                       MockContext& ctx) override {
        return handle_request(ctrl, ctx);
    }

    bool handle_class(const struct usb_ctrlrequest& ctrl,
                      MockContext& ctx) override {
        return handle_request(ctrl, ctx);
    }

    void reset(MockContext& ctx) override {
        state_.control_lines = 0;
        ctx.log.line(name(), "reset");
    }

private:
    bool handle_request(const struct usb_ctrlrequest& ctrl,
                        MockContext& ctx) {
        uint8_t req_type = ctrl.bRequestType & USB_TYPE_MASK;
        bool dir_in = (ctrl.bRequestType & USB_DIR_IN) != 0;
        uint16_t wValue = __le16_to_cpu(ctrl.wValue);
        uint16_t wIndex = __le16_to_cpu(ctrl.wIndex);
        uint16_t wLength = __le16_to_cpu(ctrl.wLength);

        if (req_type == USB_TYPE_VENDOR &&
            ctrl.bRequest == PL2303_VENDOR_READ_REQUEST && dir_in) {
            uint8_t val = state_.regs.count(wValue) ? state_.regs[wValue] : 0x00;
            ctx.write(&val, 1, wLength);
            ctx.log.line(name(), "VENDOR_READ [0x%04X] -> 0x%02X", wValue, val);
            return true;
        }
        if (req_type == USB_TYPE_VENDOR &&
            ctrl.bRequest == PL2303_VENDOR_WRITE_REQUEST && !dir_in) {
            state_.regs[wValue] = static_cast<uint8_t>(wIndex & 0xFF);
            ctx.ack(wLength);
            ctx.log.line(name(), "VENDOR_WRITE [0x%04X] = 0x%04X", wValue, wIndex);
            return true;
        }
        if (req_type == USB_TYPE_CLASS) {
            if (ctrl.bRequest == PL2303_SET_LINE_REQUEST && !dir_in) {
                ctx.read(&state_.line, sizeof(state_.line));
                ctx.log.line(name(),
                             "SET_LINE_CODING baud=%u bits=%u parity=%u stop=%u",
                             __le32_to_cpu(state_.line.dwDTERate),
                             state_.line.bDataBits, state_.line.bParityType,
                             state_.line.bCharFormat);
                return true;
            }
            if (ctrl.bRequest == PL2303_GET_LINE_REQUEST && dir_in) {
                ctx.write(&state_.line, sizeof(state_.line), wLength);
                ctx.log.line(name(), "GET_LINE_CODING -> baud=%u",
                             __le32_to_cpu(state_.line.dwDTERate));
                return true;
            }
            if (ctrl.bRequest == PL2303_SET_CONTROL_REQUEST && !dir_in) {
                state_.control_lines = wValue;
                ctx.ack(wLength);
                ctx.log.line(name(), "SET_CONTROL DTR=%d RTS=%d",
                             (wValue & 1) != 0, (wValue & 2) != 0);
                return true;
            }
            if (ctrl.bRequest == PL2303_BREAK_REQUEST && !dir_in) {
                ctx.ack(wLength);
                ctx.log.line(name(), "BREAK state=0x%04X", wValue);
                return true;
            }
        }
        ctx.log.line(name(), "unhandled type=0x%02X req=0x%02X",
                     ctrl.bRequestType, ctrl.bRequest);
        return false;
    }

    Pl2303State state_;
};

std::unique_ptr<UsbSerialBackend> make_pl2303_backend() {
    return std::make_unique<Pl2303Backend>();
}
