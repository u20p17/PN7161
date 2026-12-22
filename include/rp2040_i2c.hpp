#pragma once
#ifdef ARDUINO_ARCH_RP2040
#include "transport.hpp"
#include <Wire.h>

// Borrow the application's already running bus. All operations run on the
// caller's core, serialized with keypad and other Wire users.
class PN7161PicoI2C final : public IPN7160Transport {
public:
    PN7161PicoI2C(TwoWire& bus, uint8_t address, int irq, int ven, int dwl = -1)
        : wire_(bus), address_(address), irq_(irq), ven_(ven), dwl_(dwl) {}

    esp_err_t init() override {
        if (irq_ < 0 || ven_ < 0 || address_ < 8 || address_ > 0x77) return ESP_ERR_INVALID_ARG;
        if (wire_.setBufferSize(258) < 258) return ESP_FAIL;
        pinMode(irq_, INPUT);
        if (dwl_ >= 0) {
            pinMode(dwl_, OUTPUT);
            digitalWrite(dwl_, LOW);
        }
        pinMode(ven_, OUTPUT);
        set_ven(false);
        return ESP_OK;
    }
    void deinit() override { set_ven(false); }
    void set_ven(bool enabled) override {
        if (has_ven()) digitalWrite(ven_, enabled ? HIGH : LOW);
    }
    bool has_ven() const override { return ven_ >= 0; }
    bool read_irq_level() const override { return digitalRead(irq_) == HIGH; }
    esp_err_t wait_for_irq(bool level, TickType_t timeout) override {
        const uint32_t start = millis();
        while (read_irq_level() != level) {
            if (uint32_t(millis() - start) >= timeout) return ESP_ERR_TIMEOUT;
            delay(1);
        }
        return ESP_OK;
    }
    esp_err_t read(uint8_t* data, size_t size) override {
        if (wire_.requestFrom(address_, size) != size) return ESP_FAIL;
        for (size_t i = 0; i < size; ++i) data[i] = wire_.read();
        return ESP_OK;
    }
    esp_err_t write(const uint8_t* data, size_t size) override {
        wire_.beginTransmission(address_);
        const auto written = wire_.write(data, size);
        return wire_.endTransmission() == 0 && written == size ? ESP_OK : ESP_FAIL;
    }
private:
    TwoWire& wire_;
    uint8_t address_;
    int irq_, ven_, dwl_;
};
#endif
