#pragma once

#include <Arduino.h>
#include <FastLED.h>
#include <driver/spi_master.h>
#include <esp_heap_caps.h>
#include <string.h>

#ifndef FL_NO_EXCEPT
#define FL_NO_EXCEPT
#endif

// Hardware-DMA WS2812B FastLED controller using ESP32-C3 / ESP32-S3 SPI2 (GDMA).
//
// Why: On single-core ESP32-C3 (ESP-IDF 4.4), FastLED's RMT driver has no DMA
// and fires ~128 timing-critical CPU refill interrupts per 256-LED frame (~60 us
// apart), which can collide with Wi-Fi interrupts and cause sporadic single-frame
// pixel glitches. SPI2 + GDMA streams the entire frame autonomously in hardware
// with zero mid-frame CPU interrupts and full 24-bit RGB color fidelity.
//
// Timing (80 MHz APB / 25 = exact 3.200 MHz SPI clock -> 312.5 ns per SPI bit):
//   4 SPI bits per WS2812B bit = 1.250 us total (exact 800.0 kHz):
//     WS2812B '0' -> 0b1000 (312.5 ns HIGH, 937.5 ns LOW)
//     WS2812B '1' -> 0b1110 (937.5 ns HIGH, 312.5 ns LOW)
//   400 us LOW preamble + 400 us LOW trailer guarantees any SPI startup edge is
//   fully reset (>280 us WS2812B-V5 T_RES) before LED 0 bit 0 arrives.
template <int DATA_PIN, EOrder RGB_ORDER = GRB>
class SpiDmaWs2812Controller : public CPixelLEDController<RGB_ORDER> {
public:
    SpiDmaWs2812Controller() FL_NO_EXCEPT = default;

    void init() FL_NO_EXCEPT override {
        if (mInitialized) return;

        // Drive pin LOW before handing it to SPI2 MOSI so the strip starts idle-low
        pinMode(DATA_PIN, OUTPUT);
        digitalWrite(DATA_PIN, LOW);

        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = DATA_PIN;
        buscfg.miso_io_num = -1;
        buscfg.sclk_io_num = -1;
        buscfg.quadwp_io_num = -1;
        buscfg.quadhd_io_num = -1;
        buscfg.data4_io_num = -1;
        buscfg.data5_io_num = -1;
        buscfg.data6_io_num = -1;
        buscfg.data7_io_num = -1;
        buscfg.max_transfer_sz = 4092;
        buscfg.flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_MOSI;

        esp_err_t err = spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO);
        if (err != ESP_OK) {
            Serial.printf("[LED] SPI2 bus init failed (err=%d)\n", (int)err);
            return;
        }

        spi_device_interface_config_t devcfg = {};
        devcfg.command_bits = 0;
        devcfg.address_bits = 0;
        devcfg.dummy_bits = 0;
        devcfg.mode = 0;
        devcfg.clock_speed_hz = SPI_CLOCK_HZ;
        devcfg.spics_io_num = -1;
        devcfg.queue_size = 1;

        err = spi_bus_add_device(SPI2_HOST, &devcfg, &mSpiDev);
        if (err != ESP_OK) {
            Serial.printf("[LED] SPI2 add device failed (err=%d)\n", (int)err);
            spi_bus_free(SPI2_HOST);
            return;
        }

        Serial.printf("[LED] SPI2 GDMA WS2812B ready on GPIO %d (SPI clock: %d kHz, T0H=312ns, T1H=937ns)\n",
                      DATA_PIN, SPI_CLOCK_HZ / 1000);
        mInitialized = true;
    }

    uint16_t getMaxRefreshRate() const FL_NO_EXCEPT override { return 400; }

    void waitIdle() {
        if (!mInitialized || !mTransPending) return;
        spi_transaction_t* rtrans = nullptr;
        spi_device_get_trans_result(mSpiDev, &rtrans, portMAX_DELAY);
        mTransPending = false;
    }

protected:
    void showPixels(PixelController<RGB_ORDER>& pixels) FL_NO_EXCEPT override {
        if (!mInitialized) return;

        // Wait for any previous async DMA frame to complete before touching the buffer
        waitIdle();

        int numLeds = pixels.size();
        if (numLeds <= 0) return;

        size_t dataBytes = (size_t)numLeds * BYTES_PER_PIXEL_SPI;
        size_t totalBytes = PREAMBLE_ZERO_BYTES + dataBytes + TRAILER_ZERO_BYTES;
        // Round up to 4-byte alignment for GDMA efficiency
        size_t allocBytes = (totalBytes + 3U) & ~3U;

        if (!mDmaBuf || mDmaBufSize < allocBytes) {
            if (mDmaBuf) {
                heap_caps_free(mDmaBuf);
                mDmaBuf = nullptr;
            }
            mDmaBuf = (uint8_t*)heap_caps_calloc(1, allocBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
            if (!mDmaBuf) {
                Serial.println("[LED] Failed to allocate SPI DMA buffer!");
                return;
            }
            mDmaBufSize = allocBytes;
        }

        // Encode all scaled/dithered GRB bytes directly into the DMA buffer.
        // Leading PREAMBLE_ZERO_BYTES (400 us LOW) and trailing TRAILER_ZERO_BYTES
        // (400 us LOW) stay 0x00, guaranteeing a full WS2812B-V5 reset before LED 0
        // and clean latch after the final LED.
        uint8_t* out = mDmaBuf + PREAMBLE_ZERO_BYTES;
        while (pixels.has(1)) {
            encodeByte(pixels.loadAndScale0(), out); out += 4;
            encodeByte(pixels.loadAndScale1(), out); out += 4;
            encodeByte(pixels.loadAndScale2(), out); out += 4;
            pixels.advanceData();
            pixels.stepDithering();
        }

        memset(&mTrans, 0, sizeof(mTrans));
        mTrans.length = totalBytes * 8; // length is in bits
        mTrans.tx_buffer = mDmaBuf;
        mTrans.rx_buffer = nullptr;

        esp_err_t err = spi_device_queue_trans(mSpiDev, &mTrans, portMAX_DELAY);
        if (err == ESP_OK) {
            mTransPending = true;
        }
    }

private:
    static constexpr int SPI_CLOCK_HZ = 3200000;          // 3.2 MHz (80 MHz / 25 -> 312.5 ns/bit)
    static constexpr size_t BYTES_PER_PIXEL_SPI = 12;     // 3 color bytes * 4 SPI bytes (32 bits/byte)
    static constexpr size_t PREAMBLE_ZERO_BYTES = 160;    // 400 us LOW before LED 0 (>280 us V5 reset)
    static constexpr size_t TRAILER_ZERO_BYTES = 160;     // 400 us LOW latch reset (>280 us V5 reset)

    // 1 color byte (8 LED bits) -> 4 SPI bytes (2 LED bits per byte, MSB first)
    // '0' -> 0b1000 (0x8: 312.5 ns H / 937.5 ns L)
    // '1' -> 0b1110 (0xE: 937.5 ns H / 312.5 ns L)
    static inline void encodeByte(uint8_t val, uint8_t* out) {
        static constexpr uint8_t PAIR_LUT[4] = { 0x88, 0x8E, 0xE8, 0xEE };
        out[0] = PAIR_LUT[(val >> 6) & 0x03];
        out[1] = PAIR_LUT[(val >> 4) & 0x03];
        out[2] = PAIR_LUT[(val >> 2) & 0x03];
        out[3] = PAIR_LUT[val & 0x03];
    }

    spi_device_handle_t mSpiDev = nullptr;
    spi_transaction_t mTrans = {};
    uint8_t* mDmaBuf = nullptr;
    size_t mDmaBufSize = 0;
    bool mInitialized = false;
    bool mTransPending = false;
};
