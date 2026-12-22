#ifdef ARDUINO_ARCH_RP2040
#include "pn7160.hpp"
#include <Arduino.h>

// Single caller. Pump NCI while waiting for a reply, retaining RF events
// for the next poll. No worker task or second owner of the Wire bus.
esp_err_t PN7160_NCI::start() {
    return initialized_ ? ESP_OK : ESP_ERR_INVALID_STATE;
}

void PN7160_NCI::stop() {
    initialized_ = false;
    tag_in_field_ = false;
    head_ = count_ = 0;
}

void PN7160_NCI::shutdown() {
    stop();
    transport_.deinit();
}

esp_err_t PN7160_NCI::invalidate(esp_err_t error) {
    // After a timeout a late response must never satisfy another exchange.
    stop();
    return error;
}

esp_err_t PN7160_NCI::dispatch(const NciMessage& msg) {
    if (msg.get_mt() != nci::PKT_MT_CTRL_NOTIFICATION) return invalidate(ESP_FAIL);
    if (msg.get_gid() == nci::CORE_GID) {
        switch (msg.get_oid()) {
            case nci::CORE_RESET_OID:
            case nci::CORE_GENERIC_ERROR_OID:
            case nci::CORE_INTERFACE_ERROR_OID: return invalidate(ESP_FAIL);
            default: return ESP_OK; // Includes connection credit notifications.
        }
    }
    if (msg.get_gid() != nci::RF_GID) return ESP_OK;
    NciEventType type;
    switch (msg.get_oid()) {
        case nci::RF_INTF_ACTIVATED_OID:
            if (msg.get_len() < 7) return invalidate(ESP_FAIL);
            tag_in_field_ = true;
            type = NciEventType::RF_INTF_ACTIVATED;
            break;
        case nci::RF_DISCOVER_OID:
            type = NciEventType::RF_DISCOVER;
            break;
        case nci::RF_DEACTIVATE_OID:
            tag_in_field_ = false;
            // Do not hand a stale activation to the application after removal.
            head_ = count_ = 0;
            type = NciEventType::RF_DEACTIVATE;
            break;
        case nci::RF_ISO_DEP_NAK_PRESENCE_OID:
            tag_in_field_ = msg.get_status() == nci::STATUS_OK;
            return ESP_OK;
        default: return ESP_OK;
    }
    if (count_ == pending_.size()) return invalidate(ESP_FAIL);
    pending_[(head_ + count_) % pending_.size()] = {type, msg};
    ++count_;
    return ESP_OK;
}

esp_err_t PN7160_NCI::get_event(NciEvent& event, uint32_t timeout) {
    if (!initialized_) return ESP_ERR_INVALID_STATE;
    const uint32_t start = millis();
    while (!count_) {
        NciMessage msg;
        const uint32_t elapsed = millis() - start;
        if (timeout && elapsed >= timeout) return ESP_ERR_TIMEOUT;
        const auto err = read_nci_packet(msg, timeout ? timeout - elapsed : 0);
        if (err == ESP_ERR_TIMEOUT) return err;
        if (err != ESP_OK || dispatch(msg) != ESP_OK) return invalidate(ESP_FAIL);
        if (!timeout && !count_) return ESP_ERR_TIMEOUT;
    }
    event = pending_[head_];
    head_ = (head_ + 1) % pending_.size();
    --count_;
    return ESP_OK;
}

esp_err_t PN7160_NCI::send_command_wait_response(const NciMessage& cmd, NciMessage& rsp,
                                                 uint32_t timeout) {
    if (write_nci_packet(cmd) != ESP_OK) return invalidate(ESP_FAIL);
    const uint32_t start = millis();
    for (;;) {
        const uint32_t elapsed = millis() - start;
        if (elapsed >= timeout) return invalidate(ESP_ERR_TIMEOUT);
        const auto err = read_nci_packet(rsp, timeout - elapsed);
        if (err != ESP_OK) return invalidate(err);
        if (rsp.is_control_response(cmd.get_gid(), cmd.get_oid())) {
            if (!rsp.get_len() || rsp.get_pbf()) return invalidate(ESP_FAIL);
            return rsp.get_status();
        }
        if (dispatch(rsp) != ESP_OK) return ESP_FAIL;
    }
}

std::expected<std::vector<uint8_t>, esp_err_t>
PN7160_NCI::send_apdu_sync(std::span<const uint8_t> apdu, uint32_t timeout) {
    if (!initialized_ || !tag_in_field_) return std::unexpected(ESP_ERR_INVALID_STATE);
    if (apdu.empty() || apdu.size() > nci::NCI_MAX_PAYLOAD_SIZE || !timeout)
        return std::unexpected(ESP_ERR_INVALID_ARG);
    NciMessage packet;
    packet.build_data(apdu);
    if (send_data_packet(packet) != ESP_OK) return std::unexpected(invalidate(ESP_FAIL));
    const uint32_t start = millis();
    std::vector<uint8_t> result;
    for (;;) {
        const uint32_t elapsed = millis() - start;
        if (elapsed >= timeout) return std::unexpected(invalidate(ESP_ERR_TIMEOUT));
        const auto err = read_nci_packet(packet, timeout - elapsed);
        if (err != ESP_OK) return std::unexpected(invalidate(err));
        if (packet.get_mt() == nci::PKT_MT_DATA && packet.get_gid() == 0) {
            const auto payload = packet.get_payload();
            if (result.size() + payload.size() > 4096) return std::unexpected(invalidate(ESP_FAIL));
            result.insert(result.end(), payload.begin(), payload.end());
            if (!packet.get_pbf()) return result;
        } else if (dispatch(packet) != ESP_OK || !tag_in_field_) {
            return std::unexpected(invalidate(ESP_FAIL));
        }
    }
}
#endif
