// WCH CH9102X / CH9102F USB-to-Serial Mock
// VID: 0x1A86, PID: 0x55D4
// Derived from Linux kernel drivers/usb/class/cdc-acm.c & WCH ch343ser

#include "mock_backend.hpp"

constexpr uint8_t USB_CDC_REQ_SET_LINE_CODING        = 0x20;
constexpr uint8_t USB_CDC_REQ_GET_LINE_CODING        = 0x21;
constexpr uint8_t USB_CDC_REQ_SET_CONTROL_LINE_STATE = 0x22;
constexpr uint8_t USB_CDC_REQ_SEND_BREAK             = 0x23;

#pragma pack(push, 1)
struct CdcLineCoding {
    uint32_t dwDTERate;
    uint8_t  bCharFormat;
    uint8_t  bParityType;
    uint8_t  bDataBits;
};

struct CdcHeaderFuncDesc {
    uint8_t  bFunctionLength;
    uint8_t  bDescriptorType;
    uint8_t  bDescriptorSubtype;
    uint16_t bcdCDC;
};

struct CdcCallMgmtFuncDesc {
    uint8_t bFunctionLength;
    uint8_t bDescriptorType;
    uint8_t bDescriptorSubtype;
    uint8_t bmCapabilities;
    uint8_t bDataInterface;
};

struct CdcAcmFuncDesc {
    uint8_t bFunctionLength;
    uint8_t bDescriptorType;
    uint8_t bDescriptorSubtype;
    uint8_t bmCapabilities;
};

struct CdcUnionFuncDesc {
    uint8_t bFunctionLength;
    uint8_t bDescriptorType;
    uint8_t bDescriptorSubtype;
    uint8_t bControlInterface;
    uint8_t bSubordinateInterface0;
};

struct Ch9102xConfigBundle {
    struct usb_config_descriptor cfg;
    struct usb_interface_assoc_descriptor iad;
    struct usb_interface_descriptor intf_comm;
    CdcHeaderFuncDesc   cdc_hdr;
    CdcCallMgmtFuncDesc cdc_call;
    CdcAcmFuncDesc      cdc_acm;
    CdcUnionFuncDesc    cdc_union;
    struct usb_endpoint_descriptor ep_int_in;
    struct usb_interface_descriptor intf_data;
    struct usb_endpoint_descriptor ep_bulk_out;
    struct usb_endpoint_descriptor ep_bulk_in;
};

struct Ch9102xState {
    CdcLineCoding line{ __cpu_to_le32(115200), 0, 0, 8 };
    uint16_t ctrl_lines = 0;
};
#pragma pack(pop)

static const struct usb_device_descriptor g_dev_desc = {
    sizeof(struct usb_device_descriptor),
    USB_DT_DEVICE,
    __cpu_to_le16(0x0110),
    0xEF,
    0x02,
    0x01,
    64,
    __cpu_to_le16(0x1A86),
    __cpu_to_le16(0x55D4),
    __cpu_to_le16(0x0443),
    1, 2, 3, 1
};

static const Ch9102xConfigBundle g_cfg_bundle = {
    { sizeof(struct usb_config_descriptor), USB_DT_CONFIG, __cpu_to_le16(sizeof(Ch9102xConfigBundle)), 2, 1, 0, USB_CONFIG_ATT_ONE, 50 },
    { sizeof(struct usb_interface_assoc_descriptor), USB_DT_INTERFACE_ASSOCIATION, 0, 2, USB_CLASS_COMM, 0x02, 0x01, 0 },
    { sizeof(struct usb_interface_descriptor), USB_DT_INTERFACE, 0, 0, 1, USB_CLASS_COMM, 0x02, 0x01, 0 },
    { sizeof(CdcHeaderFuncDesc), 0x24, 0x00, __cpu_to_le16(0x0110) },
    { sizeof(CdcCallMgmtFuncDesc), 0x24, 0x01, 0x00, 0x01 },
    { sizeof(CdcAcmFuncDesc), 0x24, 0x02, 0x02 },
    { sizeof(CdcUnionFuncDesc), 0x24, 0x06, 0x00, 0x01 },
    { sizeof(struct usb_endpoint_descriptor), USB_DT_ENDPOINT, USB_DIR_IN | 0x01, USB_ENDPOINT_XFER_INT, __cpu_to_le16(10), 1, 0, 0 },
    { sizeof(struct usb_interface_descriptor), USB_DT_INTERFACE, 1, 0, 2, USB_CLASS_CDC_DATA, 0x00, 0x00, 0 },
    { sizeof(struct usb_endpoint_descriptor), USB_DT_ENDPOINT, USB_DIR_OUT | 0x02, USB_ENDPOINT_XFER_BULK, __cpu_to_le16(64), 0, 0, 0 },
    { sizeof(struct usb_endpoint_descriptor), USB_DT_ENDPOINT, USB_DIR_IN  | 0x02, USB_ENDPOINT_XFER_BULK, __cpu_to_le16(64), 0, 0, 0 }
};

class Ch9102xBackend : public UsbSerialBackend {
public:
    const char* name() const override { return "ch9102x"; }

    const struct usb_device_descriptor& device_descriptor() const override {
        return g_dev_desc;
    }

    std::vector<uint8_t> config_descriptor() const override {
        return bytes_of(g_cfg_bundle);
    }

    const char* string_descriptor(uint8_t index) const override {
        switch (index) {
            case 1: return "WCH";
            case 2: return "USB Single Serial (CH9102X Mock)";
            case 3: return "54A1000001";
            default: return nullptr;
        }
    }

    bool handle_vendor(const struct usb_ctrlrequest& ctrl,
                       MockContext& ctx) override {
        ctx.log.line(name(), "unhandled vendor req=0x%02X", ctrl.bRequest);
        return false;
    }

    bool handle_class(const struct usb_ctrlrequest& ctrl,
                      MockContext& ctx) override {
        bool dir_in = (ctrl.bRequestType & USB_DIR_IN) != 0;
        uint16_t wValue = __le16_to_cpu(ctrl.wValue);
        uint16_t wLength = __le16_to_cpu(ctrl.wLength);

        switch (ctrl.bRequest) {
            case USB_CDC_REQ_SET_LINE_CODING:
                if (!dir_in) {
                    ctx.read(&state_.line, sizeof(state_.line));
                    ctx.log.line(name(),
                                 "SET_LINE_CODING baud=%u bits=%u parity=%u stop=%u",
                                 __le32_to_cpu(state_.line.dwDTERate),
                                 state_.line.bDataBits, state_.line.bParityType,
                                 state_.line.bCharFormat);
                    return true;
                }
                return false;
            case USB_CDC_REQ_GET_LINE_CODING:
                if (dir_in) {
                    ctx.write(&state_.line, sizeof(state_.line), wLength);
                    ctx.log.line(name(), "GET_LINE_CODING -> baud=%u",
                                 __le32_to_cpu(state_.line.dwDTERate));
                    return true;
                }
                return false;
            case USB_CDC_REQ_SET_CONTROL_LINE_STATE:
                if (!dir_in) {
                    state_.ctrl_lines = wValue;
                    ctx.ack(wLength);
                    ctx.log.line(name(), "SET_CONTROL_LINE_STATE DTR=%d RTS=%d",
                                 (wValue & 1) != 0, (wValue & 2) != 0);
                    return true;
                }
                return false;
            case USB_CDC_REQ_SEND_BREAK:
                if (!dir_in) {
                    ctx.ack(wLength);
                    ctx.log.line(name(), "SEND_BREAK duration=%u ms", wValue);
                    return true;
                }
                return false;
            default:
                ctx.log.line(name(), "unhandled class req=0x%02X", ctrl.bRequest);
                return false;
        }
    }

    void reset(MockContext& ctx) override {
        state_.ctrl_lines = 0;
        ctx.log.line(name(), "reset");
    }

private:
    Ch9102xState state_;
};

std::unique_ptr<UsbSerialBackend> make_ch9102x_backend() {
    return std::make_unique<Ch9102xBackend>();
}
