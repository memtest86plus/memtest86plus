// Silicon Labs CP2102 USB-to-UART Bridge Mock (VID: 0x10C4, PID: 0xEA60)
// Derived from Linux kernel drivers/usb/serial/cp210x.c

#include "mock_backend.hpp"

constexpr uint8_t CP210X_IFC_ENABLE      = 0x00;
constexpr uint8_t CP210X_SET_BAUDDIV     = 0x01;
constexpr uint8_t CP210X_GET_BAUDDIV     = 0x02;
constexpr uint8_t CP210X_SET_LINE_CTL    = 0x03;
constexpr uint8_t CP210X_GET_LINE_CTL    = 0x04;
constexpr uint8_t CP210X_SET_BREAK       = 0x05;
constexpr uint8_t CP210X_IMM_CHAR        = 0x06;
constexpr uint8_t CP210X_SET_MHS         = 0x07;
constexpr uint8_t CP210X_GET_MDMSTS      = 0x08;
constexpr uint8_t CP210X_SET_XON         = 0x09;
constexpr uint8_t CP210X_SET_XOFF        = 0x0A;
constexpr uint8_t CP210X_SET_EVENTMASK   = 0x0B;
constexpr uint8_t CP210X_GET_EVENTMASK   = 0x0C;
constexpr uint8_t CP210X_SET_CHAR        = 0x0D;
constexpr uint8_t CP210X_GET_CHARS       = 0x0E;
constexpr uint8_t CP210X_GET_PROPS       = 0x0F;
constexpr uint8_t CP210X_GET_COMM_STATUS = 0x10;
constexpr uint8_t CP210X_RESET           = 0x11;
constexpr uint8_t CP210X_PURGE           = 0x12;
constexpr uint8_t CP210X_SET_FLOW        = 0x13;
constexpr uint8_t CP210X_GET_FLOW        = 0x14;
constexpr uint8_t CP210X_EMBED_EVENTS    = 0x15;
constexpr uint8_t CP210X_GET_EVENTSTATE  = 0x16;
constexpr uint8_t CP210X_SET_CHARS       = 0x19;
constexpr uint8_t CP210X_GET_BAUDRATE    = 0x1D;
constexpr uint8_t CP210X_SET_BAUDRATE    = 0x1E;
constexpr uint8_t CP210X_VENDOR_SPECIFIC = 0xFF;

constexpr uint16_t CP210X_GET_PARTNUM    = 0x370B;
constexpr uint8_t  CP210X_PARTNUM_CP2102 = 0x02;

#pragma pack(push, 1)
struct Cp2102ConfigBundle {
    struct usb_config_descriptor cfg;
    struct usb_interface_descriptor intf;
    struct usb_endpoint_descriptor ep_bulk_out;
    struct usb_endpoint_descriptor ep_bulk_in;
};

struct Cp2102CommStatus {
    uint32_t ulErrors;
    uint32_t ulHoldReasons;
    uint32_t ulAmountInInQueue;
    uint32_t ulAmountInOutQueue;
    uint8_t  bEofReceived;
    uint8_t  bWaitForImmediate;
    uint8_t  bReserved;
};
#pragma pack(pop)

struct Cp2102State {
    bool uart_enabled = false;
    uint32_t baudrate = 115200;
    uint16_t line_ctl = 0x0800;
    uint8_t modem_hs = 0x00;
    uint8_t modem_sts = 0x30;
    uint8_t flow_ctrl[16]{};
    uint8_t special_chars[6]{};
    uint16_t event_mask = 0;
};

static const struct usb_device_descriptor g_dev_desc = {
    sizeof(struct usb_device_descriptor),
    USB_DT_DEVICE,
    __cpu_to_le16(0x0110),
    0x00,
    0x00,
    0x00,
    64,
    __cpu_to_le16(0x10C4),
    __cpu_to_le16(0xEA60),
    __cpu_to_le16(0x0100),
    1, 2, 3, 1
};

static const Cp2102ConfigBundle g_cfg_bundle = {
    { sizeof(struct usb_config_descriptor), USB_DT_CONFIG, __cpu_to_le16(sizeof(Cp2102ConfigBundle)), 1, 1, 0, USB_CONFIG_ATT_ONE, 50 },
    { sizeof(struct usb_interface_descriptor), USB_DT_INTERFACE, 0, 0, 2, 0xFF, 0x00, 0x00, 0 },
    { sizeof(struct usb_endpoint_descriptor), USB_DT_ENDPOINT, USB_DIR_OUT | 0x01, USB_ENDPOINT_XFER_BULK, __cpu_to_le16(64), 0, 0, 0 },
    { sizeof(struct usb_endpoint_descriptor), USB_DT_ENDPOINT, USB_DIR_IN  | 0x01, USB_ENDPOINT_XFER_BULK, __cpu_to_le16(64), 0, 0, 0 }
};

class Cp2102Backend : public UsbSerialBackend {
public:
    const char* name() const override { return "cp2102"; }

    const struct usb_device_descriptor& device_descriptor() const override {
        return g_dev_desc;
    }

    std::vector<uint8_t> config_descriptor() const override {
        return bytes_of(g_cfg_bundle);
    }

    const char* string_descriptor(uint8_t index) const override {
        switch (index) {
            case 1: return "Silicon Labs";
            case 2: return "CP2102 USB to UART Bridge Controller (Mock)";
            case 3: return "0001";
            default: return nullptr;
        }
    }

    bool handle_vendor(const struct usb_ctrlrequest& ctrl,
                       MockContext& ctx) override {
        bool dir_in = (ctrl.bRequestType & USB_DIR_IN) != 0;
        uint16_t wValue = __le16_to_cpu(ctrl.wValue);
        uint16_t wLength = __le16_to_cpu(ctrl.wLength);

        switch (ctrl.bRequest) {
            case CP210X_IFC_ENABLE:
                state_.uart_enabled = (wValue != 0);
                if (!dir_in) {
                    ctx.ack(wLength);
                }
                ctx.log.line(name(), "IFC_ENABLE -> %s",
                             state_.uart_enabled ? "ON" : "OFF");
                return true;

            case CP210X_SET_BAUDRATE: {
                uint32_t baud_le = 0;
                if (!dir_in && ctx.read(&baud_le, sizeof(baud_le)) ==
                                   static_cast<int>(sizeof(baud_le))) {
                    state_.baudrate = __le32_to_cpu(baud_le);
                    ctx.log.line(name(), "SET_BAUDRATE -> %u", state_.baudrate);
                    return true;
                }
                return false;
            }
            case CP210X_GET_BAUDRATE: {
                uint32_t baud_le = __cpu_to_le32(state_.baudrate);
                ctx.write(&baud_le, sizeof(baud_le), wLength);
                ctx.log.line(name(), "GET_BAUDRATE -> %u", state_.baudrate);
                return true;
            }
            case CP210X_SET_BAUDDIV:
                if (wValue > 0) {
                    state_.baudrate = 3686400u / wValue;
                }
                if (!dir_in) {
                    ctx.ack(wLength);
                }
                ctx.log.line(name(), "SET_BAUDDIV -> %u", state_.baudrate);
                return true;

            case CP210X_GET_BAUDDIV: {
                uint16_t div_le = __cpu_to_le16(
                    state_.baudrate ? static_cast<uint16_t>(3686400u / state_.baudrate) : 0x0020);
                ctx.write(&div_le, sizeof(div_le), wLength);
                return true;
            }
            case CP210X_SET_LINE_CTL:
                state_.line_ctl = wValue;
                if (!dir_in) {
                    ctx.ack(wLength);
                }
                ctx.log.line(name(), "SET_LINE_CTL -> 0x%04X", state_.line_ctl);
                return true;

            case CP210X_GET_LINE_CTL: {
                uint16_t lc_le = __cpu_to_le16(state_.line_ctl);
                ctx.write(&lc_le, sizeof(lc_le), wLength);
                return true;
            }
            case CP210X_SET_MHS:
                if (wValue & 0x0100) {
                    if (wValue & 0x0001) {
                        state_.modem_hs |= 0x01;
                    } else {
                        state_.modem_hs &= ~0x01;
                    }
                }
                if (wValue & 0x0200) {
                    if (wValue & 0x0002) {
                        state_.modem_hs |= 0x02;
                    } else {
                        state_.modem_hs &= ~0x02;
                    }
                }
                if (!dir_in) {
                    ctx.ack(wLength);
                }
                ctx.log.line(name(), "SET_MHS DTR=%d RTS=%d",
                             (state_.modem_hs & 1) != 0,
                             (state_.modem_hs & 2) != 0);
                return true;

            case CP210X_GET_MDMSTS:
                ctx.write(&state_.modem_sts, 1, wLength);
                return true;

            case CP210X_SET_FLOW:
                if (!dir_in) {
                    ctx.read(state_.flow_ctrl, sizeof(state_.flow_ctrl));
                }
                ctx.log.line(name(), "SET_FLOW");
                return true;

            case CP210X_GET_FLOW:
                ctx.write(state_.flow_ctrl, sizeof(state_.flow_ctrl), wLength);
                return true;

            case CP210X_SET_CHARS:
                if (!dir_in) {
                    ctx.read(state_.special_chars, sizeof(state_.special_chars));
                }
                return true;

            case CP210X_GET_CHARS:
                ctx.write(state_.special_chars, sizeof(state_.special_chars), wLength);
                return true;

            case CP210X_SET_EVENTMASK:
                state_.event_mask = wValue;
                if (!dir_in) {
                    ctx.ack(wLength);
                }
                return true;

            case CP210X_GET_EVENTMASK: {
                uint16_t em_le = __cpu_to_le16(state_.event_mask);
                ctx.write(&em_le, sizeof(em_le), wLength);
                return true;
            }
            case CP210X_GET_COMM_STATUS: {
                Cp2102CommStatus cs{};
                ctx.write(&cs, sizeof(cs), wLength);
                return true;
            }
            case CP210X_GET_PROPS: {
                uint8_t props[0x3C]{};
                props[0] = 0x3C;
                props[2] = 0x01;
                ctx.write(props, sizeof(props), wLength);
                return true;
            }
            case CP210X_SET_BREAK:
            case CP210X_PURGE:
            case CP210X_RESET:
            case CP210X_IMM_CHAR:
            case CP210X_SET_XON:
            case CP210X_SET_XOFF:
            case CP210X_SET_CHAR:
            case CP210X_EMBED_EVENTS:
                if (!dir_in) {
                    ctx.ack(wLength);
                }
                ctx.log.line(name(), "CMD 0x%02X wValue=0x%04X",
                             ctrl.bRequest, wValue);
                return true;

            case CP210X_VENDOR_SPECIFIC:
                if (dir_in && wValue == CP210X_GET_PARTNUM) {
                    uint8_t partnum = CP210X_PARTNUM_CP2102;
                    ctx.write(&partnum, 1, wLength);
                    ctx.log.line(name(), "GET_PARTNUM -> 0x%02X (CP2102)", partnum);
                    return true;
                }
                return false;

            default:
                ctx.log.line(name(), "unhandled vendor req=0x%02X", ctrl.bRequest);
                return false;
        }
    }

    void reset(MockContext& ctx) override {
        state_.uart_enabled = false;
        ctx.log.line(name(), "reset");
    }

private:
    Cp2102State state_;
};

std::unique_ptr<UsbSerialBackend> make_cp2102_backend() {
    return std::make_unique<Cp2102Backend>();
}
