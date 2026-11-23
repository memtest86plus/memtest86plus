// CH340 / CH341 USB-to-Serial Mock (VID: 0x1A86, PID: 0x7523)
// Derived from Linux kernel drivers/usb/serial/ch341.c

#include "mock_backend.hpp"

constexpr uint8_t CH341_REQ_READ_VERSION = 0x5F;
constexpr uint8_t CH341_REQ_WRITE_REG    = 0x9A;
constexpr uint8_t CH341_REQ_READ_REG     = 0x95;
constexpr uint8_t CH341_REQ_SERIAL_INIT  = 0xA1;
constexpr uint8_t CH341_REQ_MODEM_CTRL   = 0xA4;

constexpr uint16_t CH341_REG_BREAK       = 0x05;
constexpr uint16_t CH341_REG_PRESCALER   = 0x12;
constexpr uint16_t CH341_REG_DIVISOR     = 0x13;
constexpr uint16_t CH341_REG_LCR         = 0x18;
constexpr uint16_t CH341_REG_LCR2        = 0x25;
constexpr uint16_t CH341_REG_STATUS      = 0x06;

struct Ch340State {
    uint8_t chip_version = 0x31;
    uint8_t prescaler = 0x03;
    uint8_t divisor = 0xCC;
    uint8_t lcr = 0xC3;
    uint8_t modem_ctrl = 0x00;
    uint8_t modem_status = 0xFF;
    bool initialized = false;
};

#pragma pack(push, 1)
struct Ch340ConfigBundle {
    struct usb_config_descriptor cfg;
    struct usb_interface_descriptor intf;
    struct usb_endpoint_descriptor ep_bulk_out;
    struct usb_endpoint_descriptor ep_bulk_in;
    struct usb_endpoint_descriptor ep_int_in;
};
#pragma pack(pop)

static const struct usb_device_descriptor g_dev_desc = {
    sizeof(struct usb_device_descriptor),
    USB_DT_DEVICE,
    __cpu_to_le16(0x0110),
    0xFF,
    0x00,
    0x00,
    64,
    __cpu_to_le16(0x1A86),
    __cpu_to_le16(0x7523),
    __cpu_to_le16(0x0264),
    1, 2, 3, 1
};

static const Ch340ConfigBundle g_cfg_bundle = {
    { sizeof(struct usb_config_descriptor), USB_DT_CONFIG, __cpu_to_le16(sizeof(Ch340ConfigBundle)), 1, 1, 0, USB_CONFIG_ATT_ONE, 50 },
    { sizeof(struct usb_interface_descriptor), USB_DT_INTERFACE, 0, 0, 3, 0xFF, 0x01, 0x02, 0 },
    { sizeof(struct usb_endpoint_descriptor), USB_DT_ENDPOINT, USB_DIR_OUT | 0x02, USB_ENDPOINT_XFER_BULK, __cpu_to_le16(32), 0, 0, 0 },
    { sizeof(struct usb_endpoint_descriptor), USB_DT_ENDPOINT, USB_DIR_IN  | 0x02, USB_ENDPOINT_XFER_BULK, __cpu_to_le16(32), 0, 0, 0 },
    { sizeof(struct usb_endpoint_descriptor), USB_DT_ENDPOINT, USB_DIR_IN  | 0x01, USB_ENDPOINT_XFER_INT,  __cpu_to_le16(8),  1, 0, 0 }
};

class Ch340Backend : public UsbSerialBackend {
public:
    const char* name() const override { return "ch340"; }

    const struct usb_device_descriptor& device_descriptor() const override {
        return g_dev_desc;
    }

    std::vector<uint8_t> config_descriptor() const override {
        return bytes_of(g_cfg_bundle);
    }

    const char* string_descriptor(uint8_t index) const override {
        switch (index) {
            case 1: return "QinHeng";
            case 2: return "USB2.0-Serial (CH340 Mock)";
            case 3: return "CH340-0001";
            default: return nullptr;
        }
    }

    bool handle_vendor(const struct usb_ctrlrequest& ctrl,
                       MockContext& ctx) override {
        uint16_t wValue = __le16_to_cpu(ctrl.wValue);
        uint16_t wIndex = __le16_to_cpu(ctrl.wIndex);
        uint16_t wLength = __le16_to_cpu(ctrl.wLength);
        bool dir_in = (ctrl.bRequestType & USB_DIR_IN) != 0;

        switch (ctrl.bRequest) {
            case CH341_REQ_READ_VERSION: {
                uint8_t ver[2] = { state_.chip_version, 0x00 };
                ctx.write(ver, sizeof(ver), wLength);
                ctx.log.line(name(), "READ_VERSION -> 0x%02X", state_.chip_version);
                return true;
            }
            case CH341_REQ_SERIAL_INIT:
                state_.initialized = true;
                state_.prescaler = static_cast<uint8_t>(wIndex & 0xFF);
                state_.divisor = static_cast<uint8_t>((wIndex >> 8) & 0xFF);
                if (!dir_in) {
                    ctx.ack(wLength);
                }
                ctx.log.line(name(), "SERIAL_INIT wValue=0x%04X wIndex=0x%04X",
                             wValue, wIndex);
                return true;
            case CH341_REQ_READ_REG: {
                uint8_t reg_lo = wValue & 0xFF;
                uint8_t resp[2] = { 0x00, 0x00 };
                if (reg_lo == CH341_REG_STATUS) {
                    resp[0] = state_.modem_status;
                    resp[1] = 0xEE;
                } else if (reg_lo == CH341_REG_LCR) {
                    resp[0] = state_.lcr;
                    resp[1] = 0x00;
                }
                ctx.write(resp, sizeof(resp), wLength);
                ctx.log.line(name(), "READ_REG 0x%04X -> {0x%02X, 0x%02X}",
                             wValue, resp[0], resp[1]);
                return true;
            }
            case CH341_REQ_WRITE_REG: {
                uint8_t reg_lo = wValue & 0xFF;
                if (reg_lo == CH341_REG_PRESCALER) {
                    state_.prescaler = wIndex & 0xFF;
                    state_.divisor = (wIndex >> 8) & 0xFF;
                } else if (reg_lo == CH341_REG_LCR || reg_lo == CH341_REG_LCR2) {
                    state_.lcr = wIndex & 0xFF;
                }
                if (!dir_in) {
                    ctx.ack(wLength);
                }
                ctx.log.line(name(), "WRITE_REG reg=0x%04X val=0x%04X",
                             wValue, wIndex);
                return true;
            }
            case CH341_REQ_MODEM_CTRL:
                state_.modem_ctrl = static_cast<uint8_t>(wValue & 0xFF);
                if (!dir_in) {
                    ctx.ack(wLength);
                }
                ctx.log.line(name(), "MODEM_CTRL DTR=%d RTS=%d",
                             !(state_.modem_ctrl & (1 << 5)),
                             !(state_.modem_ctrl & (1 << 6)));
                return true;
            default:
                ctx.log.line(name(), "unhandled vendor req=0x%02X", ctrl.bRequest);
                return false;
        }
    }

    void reset(MockContext& ctx) override {
        state_.initialized = false;
        ctx.log.line(name(), "reset");
    }

private:
    Ch340State state_;
};

std::unique_ptr<UsbSerialBackend> make_ch340_backend() {
    return std::make_unique<Ch340Backend>();
}
