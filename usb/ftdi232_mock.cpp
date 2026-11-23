// FTDI FT232R / FT232BM USB-to-Serial Mock
// VID: 0x0403, PID: 0x6001
// Derived from Linux kernel drivers/usb/serial/ftdi_sio.c & ftdi_sio.h

#include "mock_backend.hpp"

constexpr uint8_t FTDI_SIO_RESET          = 0x00;
constexpr uint8_t FTDI_SIO_SET_MODEM_CTRL = 0x01;
constexpr uint8_t FTDI_SIO_SET_FLOW_CTRL  = 0x02;
constexpr uint8_t FTDI_SIO_SET_BAUDRATE   = 0x03;
constexpr uint8_t FTDI_SIO_SET_DATA       = 0x04;
constexpr uint8_t FTDI_SIO_GET_MODEM_STAT = 0x05;
constexpr uint8_t FTDI_SIO_SET_EVENT_CHAR = 0x06;
constexpr uint8_t FTDI_SIO_SET_ERROR_CHAR = 0x07;
constexpr uint8_t FTDI_SIO_SET_LATENCY    = 0x09;
constexpr uint8_t FTDI_SIO_GET_LATENCY    = 0x0A;
constexpr uint8_t FTDI_SIO_READ_EEPROM    = 0x90;

constexpr uint8_t FTDI_RS0_CTS  = (1 << 4);
constexpr uint8_t FTDI_RS0_DSR  = (1 << 5);
constexpr uint8_t FTDI_RS_TEMT  = (1 << 6);
constexpr uint8_t FTDI_RS_THRE  = (1 << 5);

struct Ftdi232State {
    uint16_t baud_divisor = 0x001A;
    uint16_t line_data = 0x0008;
    uint16_t flow_ctrl = 0x0000;
    uint8_t latency_timer = 16;
    bool dtr = false;
    bool rts = false;
    uint16_t eeprom[64]{};

    Ftdi232State() {
        eeprom[0] = 0x0000;
        eeprom[1] = 0x0403;
        eeprom[2] = 0x6001;
        eeprom[3] = 0x0600;
        eeprom[4] = 0x2D80;
        eeprom[5] = 0x0008;
    }
};

#pragma pack(push, 1)
struct FtdiConfigBundle {
    struct usb_config_descriptor cfg;
    struct usb_interface_descriptor intf;
    struct usb_endpoint_descriptor ep_bulk_in;
    struct usb_endpoint_descriptor ep_bulk_out;
};
#pragma pack(pop)

static const struct usb_device_descriptor g_dev_desc = {
    sizeof(struct usb_device_descriptor),
    USB_DT_DEVICE,
    __cpu_to_le16(0x0200),
    0x00,
    0x00,
    0x00,
    8,
    __cpu_to_le16(0x0403),
    __cpu_to_le16(0x6001),
    __cpu_to_le16(0x0600),
    1, 2, 3, 1
};

static const FtdiConfigBundle g_cfg_bundle = {
    { sizeof(struct usb_config_descriptor), USB_DT_CONFIG, __cpu_to_le16(sizeof(FtdiConfigBundle)), 1, 1, 0, USB_CONFIG_ATT_ONE, 45 },
    { sizeof(struct usb_interface_descriptor), USB_DT_INTERFACE, 0, 0, 2, 0xFF, 0xFF, 0xFF, 2 },
    { sizeof(struct usb_endpoint_descriptor), USB_DT_ENDPOINT, USB_DIR_IN  | 0x01, USB_ENDPOINT_XFER_BULK, __cpu_to_le16(64), 0, 0, 0 },
    { sizeof(struct usb_endpoint_descriptor), USB_DT_ENDPOINT, USB_DIR_OUT | 0x02, USB_ENDPOINT_XFER_BULK, __cpu_to_le16(64), 0, 0, 0 }
};

class Ftdi232Backend : public UsbSerialBackend {
public:
    const char* name() const override { return "ftdi232"; }

    const struct usb_device_descriptor& device_descriptor() const override {
        return g_dev_desc;
    }

    std::vector<uint8_t> config_descriptor() const override {
        return bytes_of(g_cfg_bundle);
    }

    const char* string_descriptor(uint8_t index) const override {
        switch (index) {
            case 1: return "FTDI";
            case 2: return "FT232R USB UART (Mock)";
            case 3: return "A50285BI";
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
            case FTDI_SIO_RESET:
                ctx.ack(wLength);
                ctx.log.line(name(), "RESET type=%u", wValue);
                return true;
            case FTDI_SIO_SET_MODEM_CTRL:
                if (wValue & 0x0100) {
                    state_.dtr = (wValue & 0x0001) != 0;
                }
                if (wValue & 0x0200) {
                    state_.rts = (wValue & 0x0002) != 0;
                }
                ctx.ack(wLength);
                ctx.log.line(name(), "SET_MODEM_CTRL DTR=%d RTS=%d",
                             state_.dtr, state_.rts);
                return true;
            case FTDI_SIO_SET_FLOW_CTRL:
                state_.flow_ctrl = wIndex;
                ctx.ack(wLength);
                ctx.log.line(name(), "SET_FLOW_CTRL wIndex=0x%04X", wIndex);
                return true;
            case FTDI_SIO_SET_BAUDRATE:
                state_.baud_divisor = wValue;
                ctx.ack(wLength);
                ctx.log.line(name(), "SET_BAUDRATE divisor=0x%04X", wValue);
                return true;
            case FTDI_SIO_SET_DATA:
                state_.line_data = wValue;
                ctx.ack(wLength);
                ctx.log.line(name(), "SET_DATA line=0x%04X", wValue);
                return true;
            case FTDI_SIO_GET_MODEM_STAT: {
                uint8_t stat[2] = {
                    static_cast<uint8_t>(0x01 | FTDI_RS0_CTS | FTDI_RS0_DSR),
                    static_cast<uint8_t>(FTDI_RS_TEMT | FTDI_RS_THRE),
                };
                ctx.write(stat, sizeof(stat), wLength);
                return true;
            }
            case FTDI_SIO_SET_EVENT_CHAR:
            case FTDI_SIO_SET_ERROR_CHAR:
                ctx.ack(wLength);
                return true;
            case FTDI_SIO_SET_LATENCY:
                state_.latency_timer = static_cast<uint8_t>(wValue & 0xFF);
                ctx.ack(wLength);
                ctx.log.line(name(), "SET_LATENCY %u ms", state_.latency_timer);
                return true;
            case FTDI_SIO_GET_LATENCY:
                ctx.write(&state_.latency_timer, 1, wLength);
                return true;
            case FTDI_SIO_READ_EEPROM: {
                uint16_t word = (wIndex < 64)
                    ? __cpu_to_le16(state_.eeprom[wIndex]) : 0xFFFF;
                ctx.write(&word, sizeof(word), wLength);
                return true;
            }
            default:
                ctx.log.line(name(), "unhandled vendor req=0x%02X dir_in=%d",
                             ctrl.bRequest, dir_in);
                return false;
        }
    }

    size_t prepare_in(const uint8_t* src, size_t len,
                      uint8_t* dst, size_t capacity) override {
        if (capacity < 2) {
            return 0;
        }
        dst[0] = static_cast<uint8_t>(0x01 | FTDI_RS0_CTS | FTDI_RS0_DSR);
        dst[1] = static_cast<uint8_t>(FTDI_RS_TEMT | FTDI_RS_THRE);
        if (len > capacity - 2) {
            len = capacity - 2;
        }
        if (len) {
            std::memcpy(dst + 2, src, len);
        }
        return len + 2;
    }

    void reset(MockContext& ctx) override {
        state_.dtr = false;
        state_.rts = false;
        ctx.log.line(name(), "reset");
    }

private:
    Ftdi232State state_;
};

std::unique_ptr<UsbSerialBackend> make_ftdi232_backend() {
    return std::make_unique<Ftdi232Backend>();
}
