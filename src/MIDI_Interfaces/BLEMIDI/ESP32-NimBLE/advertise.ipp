#ifdef ESP32
#include <sdkconfig.h>
#if CONFIG_BT_BLE_ENABLED || CONFIG_BT_NIMBLE_ENABLED

#include "ble.h"

#if CS_MIDI_BLE_ESP_IDF_NIMBLE
#include <host/ble_gap.h>
#include <host/ble_hs.h>
#include <host/ble_hs_adv.h>
#if defined(CONFIG_BT_NIMBLE_EXT_ADV)
#include <host/ble_hs_mbuf.h>
#include <os/os_mbuf.h>
#endif
#include <services/gap/ble_svc_gap.h>
#else
#include <nimble/nimble/host/include/host/ble_gap.h>
#include <nimble/nimble/host/include/host/ble_hs.h>
#include <nimble/nimble/host/include/host/ble_hs_adv.h>
#if defined(CONFIG_BT_NIMBLE_EXT_ADV)
#include <nimble/nimble/host/include/host/ble_hs_mbuf.h>
#include <nimble/nimble/porting/nimble/include/os/os_mbuf.h>
#endif
#include <nimble/nimble/host/services/gap/include/services/gap/ble_svc_gap.h>
#endif

#include "ble-macro-fix.h"

#include "callbacks.h"
#include "gatt.h"
#include "util.hpp"

#include <string.h>

namespace cs::midi_ble_nimble {

inline uint8_t slave_itvl_range[4] {0xFF, 0xFF, 0xFF, 0xFF};

#if defined(CONFIG_BT_NIMBLE_EXT_ADV)
inline int
set_extended_advertising_fields(uint8_t instance,
                                const struct ble_hs_adv_fields &fields,
                                bool scan_response) {
    auto *om = ble_hs_mbuf_from_flat("", 0);
    if (!om)
        return BLE_HS_ENOMEM;
    if (auto rc = ble_hs_adv_set_fields_mbuf(&fields, om); rc != 0) {
        os_mbuf_free_chain(om);
        return rc;
    }
    return scan_response ? ble_gap_ext_adv_rsp_set_data(instance, om)
                         : ble_gap_ext_adv_set_data(instance, om);
}
#endif

/// Begin advertising, including the MIDI service UUID and the device name.
/// Attaches the @ref cs_midi_ble_gap_callback.
inline void advertise(uint8_t addr_type) {
    const char *name = ble_svc_gap_device_name();
    const size_t full_name_len = strlen(name);
    const uint8_t name_len = static_cast<uint8_t>(
        full_name_len > BLE_HS_ADV_MAX_FIELD_SZ ? BLE_HS_ADV_MAX_FIELD_SZ
                                                : full_name_len);
    const bool name_is_complete = name_len == full_name_len;
#if defined(CONFIG_BT_NIMBLE_EXT_ADV)
    // Arduino-ESP32 4.x enables extended advertising, which disables NimBLE's
    // legacy ble_gap_adv_* entry points. Reserve the final extended instance
    // for the same legacy-PDU advertising used on older cores.
    constexpr int8_t tx_power_no_preference = 127;
#if defined(CONFIG_BT_NIMBLE_MAX_EXT_ADV_INSTANCES)
    constexpr uint8_t legacy_adv_instance =
        CONFIG_BT_NIMBLE_MAX_EXT_ADV_INSTANCES;
#else
    constexpr uint8_t legacy_adv_instance = 1;
#endif

    if (ble_gap_ext_adv_active(legacy_adv_instance))
        CS_CHECK_ZERO_V(ble_gap_ext_adv_stop(legacy_adv_instance));

    struct ble_gap_ext_adv_params adv_params {};
    adv_params.legacy_pdu = true;
    adv_params.connectable = true;
    adv_params.scannable = true;
    adv_params.own_addr_type = addr_type;
    adv_params.primary_phy = BLE_HCI_LE_PHY_1M;
    adv_params.secondary_phy = BLE_HCI_LE_PHY_1M;
    adv_params.itvl_min = BLE_GAP_ADV_FAST_INTERVAL1_MIN;
    adv_params.itvl_max = BLE_GAP_ADV_FAST_INTERVAL1_MAX;
    adv_params.tx_power = tx_power_no_preference;

    ESP_LOGI("CS-BLEMIDI", "Start advertising (address type=%d)", addr_type);
    int8_t tx_power = tx_power_no_preference;
    CS_CHECK_ZERO_V(ble_gap_ext_adv_configure(legacy_adv_instance, &adv_params,
                                              &tx_power,
                                              cs_midi_ble_gap_callback, NULL));

    struct ble_hs_adv_fields fields {};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.tx_pwr_lvl = tx_power;
    fields.tx_pwr_lvl_is_present = 1;
    fields.uuids128 = &midi_ble_service_uuid;
    fields.num_uuids128 = 1;
    fields.uuids128_is_complete = 1;
    fields.slave_itvl_range = slave_itvl_range;
    CS_CHECK_ZERO_V(
        set_extended_advertising_fields(legacy_adv_instance, fields, false));

    struct ble_hs_adv_fields rsp_fields {};
    rsp_fields.name = reinterpret_cast<const uint8_t *>(name);
    rsp_fields.name_len = name_len;
    rsp_fields.name_is_complete = name_is_complete;
    CS_CHECK_ZERO_V(
        set_extended_advertising_fields(legacy_adv_instance, rsp_fields, true));

    CS_CHECK_ZERO_V(ble_gap_ext_adv_start(legacy_adv_instance, 0, 0));
#else
    // Set the advertisement data included in our advertisements:
    //  - Flags (indicates advertisement type and other general info).
    //  - Advertising tx power.
    //  - 128-bit MIDI service UUID
    struct ble_hs_adv_fields fields {};
    // The scan response includes the following data:
    //  - Device name
    struct ble_hs_adv_fields rsp_fields {};

    //  - Discoverability in forthcoming advertisement (general)
    //  - BLE-only (BR/EDR unsupported).
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    // Indicate that the TX power level field should be included; have the
    // stack fill this value automatically.
    fields.tx_pwr_lvl = BLE_HS_ADV_TX_PWR_LVL_AUTO;
    fields.tx_pwr_lvl_is_present = 1;
    // Advertise the MIDI service ID
    fields.uuids128 = &midi_ble_service_uuid;
    fields.num_uuids128 = 1;
    fields.uuids128_is_complete = 1;
    // Specify the desired connection interval
    fields.slave_itvl_range = slave_itvl_range;

    // Respond with the device name (it may be too long to fit in the
    // first advertisement packet, since it already contains a 16-byte UUID).
    rsp_fields.name = reinterpret_cast<const uint8_t *>(name);
    rsp_fields.name_len = name_len;
    rsp_fields.name_is_complete = name_is_complete;

    // Pass the data to the BLE stack
    CS_CHECK_ZERO_V(ble_gap_adv_set_fields(&fields));
    CS_CHECK_ZERO_V(ble_gap_adv_rsp_set_fields(&rsp_fields));
    // Begin advertising
    struct ble_gap_adv_params adv_params {};
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    ESP_LOGI("CS-BLEMIDI", "Start advertising (address type=%d)", addr_type);
    CS_CHECK_ZERO_V(ble_gap_adv_start(addr_type, NULL, BLE_HS_FOREVER,
                                      &adv_params, cs_midi_ble_gap_callback,
                                      NULL));
#endif
}

inline void set_advertise_connection_interval(uint16_t min_itvl,
                                              uint16_t max_itvl) {
    slave_itvl_range[0] = (min_itvl >> 0) & 0xFF;
    slave_itvl_range[1] = (min_itvl >> 8) & 0xFF;
    slave_itvl_range[2] = (max_itvl >> 0) & 0xFF;
    slave_itvl_range[3] = (max_itvl >> 8) & 0xFF;
}

} // namespace cs::midi_ble_nimble

#endif // CONFIG_BT_BLE_ENABLED
#endif // ESP32