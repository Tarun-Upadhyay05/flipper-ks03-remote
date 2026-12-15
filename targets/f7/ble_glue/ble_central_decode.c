#include "ble_central_decode.h"
#include <ble/core/ble_std.h>
#include <ble/core/ble_defs.h>
#include <ble/core/auto/ble_vs_codes.h>
#include <string.h>

static uint16_t word(const uint8_t* data) {
    return data[0] | ((uint16_t)data[1] << 8);
}

bool ble_central_service16(const uint8_t* data, uint8_t size, uint16_t uuid) {
    static const uint8_t base[] = {
        0xfb, 0x34, 0x9b, 0x5f, 0x80, 0x00, 0x00, 0x80, 0x00, 0x10, 0x00, 0x00};
    if(size == 2) return word(data) == uuid;
    return size == 16 && !memcmp(data, base, sizeof(base)) && word(data + 12) == uuid &&
           !word(data + 14);
}

bool ble_central_ad_service16(const uint8_t* data, uint8_t size, uint16_t uuid) {
    while(size && data[0] && data[0] < size) {
        uint8_t n = data[0], type = data[1];
        unsigned stride = (type == 2 || type == 3 || type == 0x16) ? 2 :
                          (type == 6 || type == 7 || type == 0x21) ? 16 :
                                                                     0;
        unsigned limit = (type == 0x16 || type == 0x21) ? (n - 1U < stride ? n - 1U : stride) :
                                                          n - 1U;
        for(unsigned i = 0; stride && i + stride <= limit; i += stride) {
            if(ble_central_service16(data + 2 + i, stride, uuid)) return true;
        }
        data += n + 1;
        size -= n + 1;
    }
    return false;
}

void ble_central_ad_name(const uint8_t* data, uint8_t size, char* result, uint8_t capacity) {
    if(!capacity) return;
    result[0] = 0;
    while(size && data[0] && data[0] < size) {
        uint8_t n = data[0];
        if(data[1] == 8 || data[1] == 9) {
            unsigned length = (n < capacity ? n : capacity) - 1U;
            for(unsigned i = 0; i < length; i++) {
                uint8_t c = data[i + 2];
                result[i] = c >= 32 && c < 127 ? (char)c : '?';
            }
            result[length] = 0;
            if(data[1] == 9) return;
        }
        data += n + 1;
        size -= n + 1;
    }
}

static void
    advertisements(const uint8_t* p, size_t n, bool extended, BleCentralCallback cb, void* ctx) {
    if(!n) return;
    unsigned reports = *p++;
    n--;
    for(unsigned i = 0; i < reports; i++) {
        const size_t header = extended ? 24 : 9;
        if(n < header) return;
        size_t length = p[header - 1];
        size_t record = header + length + (extended ? 0U : 1U);
        if(n < record) return;
        BleCentralEvent event = {
            .kind = CentralAdvertisement,
            .address_type = p[extended ? 2 : 1],
            .rssi = (int8_t)(extended ? p[13] : p[header + length]),
            .data = p + header,
            .size = length,
        };
        memcpy(event.address, p + (extended ? 3 : 2), 6);
        if(event.address_type <= 1) cb(&event, ctx);
        p += record;
        n -= record;
    }
}

static void
    discovery(uint16_t code, const uint8_t* p, size_t n, BleCentralCallback cb, void* ctx) {
    if(n < 4 || n - 4 != p[3]) return;
    uint8_t stride = p[2];
    BleCentralEvent e = {.link = word(p)};
    unsigned prefix;
    if(code == ACI_ATT_READ_BY_GROUP_TYPE_RESP_VSEVT_CODE) {
        e.kind = CentralService;
        prefix = 4;
    } else if(code == ACI_ATT_READ_BY_TYPE_RESP_VSEVT_CODE) {
        e.kind = CentralCharacteristic;
        prefix = 5;
    } else {
        e.kind = CentralDescriptor;
        prefix = 2;
        stride = stride == 1 ? 4 : stride == 2 ? 18 : 0;
    }
    if((stride != prefix + 2 && stride != prefix + 16) || p[3] % stride) return;
    e.size = stride - prefix;
    for(size_t i = 4; i < n; i += stride) {
        e.first = word(p + i);
        if(e.kind == CentralService) e.last = word(p + i + 2);
        if(e.kind == CentralCharacteristic) {
            e.properties = p[i + 2];
            e.last = word(p + i + 3);
        }
        e.data = p + i + prefix;
        cb(&e, ctx);
    }
}

void ble_central_decode(
    uint16_t* link,
    uint8_t code_id,
    const uint8_t* p,
    size_t n,
    BleCentralCallback cb,
    void* ctx) {
    BleCentralEvent e = {0};
    if(code_id == HCI_DISCONNECTION_COMPLETE_EVT_CODE) {
        if(n < 4 || p[0] || word(p + 1) != *link) return;
        e.kind = CentralDisconnected;
        e.link = *link;
        *link = UINT16_MAX;
        e.status = p[3];
    } else if(code_id == HCI_LE_META_EVT_CODE && n) {
        uint8_t sub = *p++;
        n--;
        if(sub == HCI_LE_ADVERTISING_REPORT_SUBEVT_CODE ||
           sub == HCI_LE_EXTENDED_ADVERTISING_REPORT_SUBEVT_CODE) {
            advertisements(p, n, sub == HCI_LE_EXTENDED_ADVERTISING_REPORT_SUBEVT_CODE, cb, ctx);
            return;
        }
        if(sub != HCI_LE_CONNECTION_COMPLETE_SUBEVT_CODE &&
           sub != HCI_LE_ENHANCED_CONNECTION_COMPLETE_SUBEVT_CODE)
            return;
        if(n < (sub == HCI_LE_CONNECTION_COMPLETE_SUBEVT_CODE ? 18U : 30U)) return;
        e.status = p[0];
        e.kind = e.status ? CentralConnectFailed : CentralConnected;
        if(!e.status) {
            if(p[3] != 0) return; /* central role */
            *link = e.link = word(p + 1);
            e.address_type = p[4];
            memcpy(e.address, p + 5, 6);
        }
    } else if(code_id == HCI_VENDOR_SPECIFIC_DEBUG_EVT_CODE && n >= 2) {
        uint16_t code = word(p);
        p += 2;
        n -= 2;
        if(code == ACI_GAP_PROC_COMPLETE_VSEVT_CODE) {
            if(n < 3 || n - 3 != p[2]) return;
            if(p[0] == GAP_OBSERVATION_PROC)
                e.kind = CentralScanEnded;
            else if(p[0] == GAP_DIRECT_CONNECTION_ESTABLISHMENT_PROC && p[1] != 0)
                e.kind = CentralConnectFailed;
            else
                return;
            e.status = p[1];
        } else {
            if(n < 2 || word(p) != *link || *link == UINT16_MAX) return;
            e.link = *link;
            switch(code) {
            case ACI_GATT_PROC_TIMEOUT_VSEVT_CODE:
                e.kind = CentralFault;
                break;
            case ACI_ATT_READ_BY_GROUP_TYPE_RESP_VSEVT_CODE:
            case ACI_ATT_READ_BY_TYPE_RESP_VSEVT_CODE:
            case ACI_ATT_FIND_INFO_RESP_VSEVT_CODE:
                discovery(code, p, n, cb, ctx);
                return;
            case ACI_ATT_READ_RESP_VSEVT_CODE:
                if(n < 3 || n - 3 != p[2]) return;
                e.kind = CentralValue;
                e.data = p + 3;
                e.size = p[2];
                break;
            case ACI_GATT_NOTIFICATION_VSEVT_CODE:
                if(n < 5 || n - 5 != p[4]) return;
                e.kind = CentralNotification;
                e.first = word(p + 2);
                e.data = p + 5;
                e.size = p[4];
                break;
            case ACI_GATT_NOTIFICATION_EXT_VSEVT_CODE:
                if(n < 8 || word(p + 4) || n - 8 != word(p + 6)) return;
                e.kind = CentralNotification;
                e.first = word(p + 2);
                e.data = p + 8;
                e.size = n - 8;
                break;
            case ACI_GATT_PROC_COMPLETE_VSEVT_CODE:
                if(n < 3) return;
                e.kind = CentralProcedureDone;
                e.status = p[2];
                break;
            default:
                return;
            }
        }
    } else
        return;
    cb(&e, ctx);
}
