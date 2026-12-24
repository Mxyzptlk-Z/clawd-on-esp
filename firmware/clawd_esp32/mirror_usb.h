#pragma once

#include <Arduino.h>
#include <driver/usb_serial_jtag.h>

// The S3's built-in USB-Serial/JTAG link has no UART clock. The IDF driver
// queues USB packets in blocks, avoiding HWCDC's FreeRTOS queue per byte.
class MirrorUsb : public Print {
 public:
  void begin() {
    usb_serial_jtag_driver_config_t config = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    config.rx_buffer_size = 32768;
    config.tx_buffer_size = 2048;
    buffered = usb_serial_jtag_is_driver_installed() || usb_serial_jtag_driver_install(&config) == ESP_OK;
    if (!buffered) {
      Serial.setRxBufferSize(16384);
      Serial.begin(2000000);
    }
  }

  int read(uint8_t *bytes, size_t capacity) {
    if (buffered) return usb_serial_jtag_read_bytes(bytes, capacity, 0);
    const int available = Serial.available();
    return available > 0 ? Serial.read(bytes, min(capacity, (size_t)available)) : 0;
  }

  using Print::write;
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t *data, size_t size) override {
    if (!buffered) return Serial.write(data, size);
    // Serial diagnostics must never hold up a WLAN-only session.
    const int sent = usb_serial_jtag_write_bytes(data, size, 0);
    return sent > 0 ? (size_t)sent : 0;
  }

 private:
  bool buffered = false;
};
