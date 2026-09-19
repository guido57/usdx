#include "pskreporter.h"
#include "debug.h"

#include <cstring>
#include <ctime>
#include <strings.h>

#include "ui.h"

#if defined(ARDUINO_ARCH_ESP32)
#include <Arduino.h>
#include <esp_system.h>
#endif

namespace {

constexpr size_t kMaxPacketSize = 1472;
constexpr uint16_t kReceiverTemplateId = 0x9992;
constexpr uint16_t kSenderTemplateId = 0x9993;
constexpr uint32_t kTemplateIntervalMs = 60UL * 60UL * 1000UL;
constexpr char kReporterHost[] = "report.pskreporter.info";
constexpr uint16_t kReporterPort = 4739;

// PSK Reporter receiver and sender templates. Template IDs are deliberately
// stable across packets, as required for collector-side template caching.
const uint8_t kReceiverTemplate[] = {
    0x00, 0x03, 0x00, 0x2C,
    0x99, 0x92, 0x00, 0x04, 0x00, 0x01,
    0x80, 0x02, 0xFF, 0xFF, 0x00, 0x00, 0x76, 0x8F,
    0x80, 0x04, 0xFF, 0xFF, 0x00, 0x00, 0x76, 0x8F,
    0x80, 0x08, 0xFF, 0xFF, 0x00, 0x00, 0x76, 0x8F,
    0x80, 0x09, 0xFF, 0xFF, 0x00, 0x00, 0x76, 0x8F,
    0x00, 0x00
};

const uint8_t kSenderTemplate[] = {
    0x00, 0x02, 0x00, 0x44,
    0x99, 0x93, 0x00, 0x08,
    0x80, 0x01, 0xFF, 0xFF, 0x00, 0x00, 0x76, 0x8F,
    0x80, 0x05, 0x00, 0x04, 0x00, 0x00, 0x76, 0x8F,
    0x80, 0x06, 0x00, 0x01, 0x00, 0x00, 0x76, 0x8F,
    0x80, 0x07, 0x00, 0x01, 0x00, 0x00, 0x76, 0x8F,
    0x80, 0x0A, 0xFF, 0xFF, 0x00, 0x00, 0x76, 0x8F,
    0x80, 0x0B, 0x00, 0x01, 0x00, 0x00, 0x76, 0x8F,
    0x80, 0x03, 0xFF, 0xFF, 0x00, 0x00, 0x76, 0x8F,
    0x00, 0x96, 0x00, 0x04
};

class PacketBuilder {
public:
    PacketBuilder(uint8_t* data, size_t capacity)
        : data_(data), capacity_(capacity) {}

    bool appendU8(uint8_t value)
    {
        if (offset_ + 1 > capacity_) {
            valid_ = false;
            return false;
        }
        data_[offset_++] = value;
        return true;
    }

    bool appendBe16(uint16_t value)
    {
        return appendU8((uint8_t)(value >> 8)) && appendU8((uint8_t)value);
    }

    bool appendBe32(uint32_t value)
    {
        return appendU8((uint8_t)(value >> 24)) &&
               appendU8((uint8_t)(value >> 16)) &&
               appendU8((uint8_t)(value >> 8)) &&
               appendU8((uint8_t)value);
    }

    bool appendBytes(const void* source, size_t length)
    {
        if (offset_ + length > capacity_) {
            valid_ = false;
            return false;
        }
        memcpy(data_ + offset_, source, length);
        offset_ += length;
        return true;
    }

    bool appendString(const char* text)
    {
        if (text == nullptr) {
            text = "";
        }
        const size_t length = strnlen(text, 255);
        return appendU8((uint8_t)length) && appendBytes(text, length);
    }

    bool padSet(size_t set_start)
    {
        while (((offset_ - set_start) & 3U) != 0U) {
            if (!appendU8(0)) {
                return false;
            }
        }
        return true;
    }

    bool patchBe16(size_t at, uint16_t value)
    {
        if (at + 2 > offset_) {
            valid_ = false;
            return false;
        }
        data_[at] = (uint8_t)(value >> 8);
        data_[at + 1] = (uint8_t)value;
        return true;
    }

    size_t size() const { return offset_; }
    bool valid() const { return valid_; }

private:
    uint8_t* data_;
    size_t capacity_;
    size_t offset_ = 0;
    bool valid_ = true;
};

bool isNonEmpty(const char* text)
{
    return text != nullptr && text[0] != '\0';
}

bool isPlausibleAmateurFrequency(uint32_t f)
{
    return
        (f >= 135700U && f <= 137800U) ||
        (f >= 472000U && f <= 479000U) ||
        (f >= 1800000U && f <= 2000000U) ||
        (f >= 3500000U && f <= 4000000U) ||
        (f >= 5000000U && f <= 5500000U) ||
        (f >= 7000000U && f <= 7300000U) ||
        (f >= 10100000U && f <= 10150000U) ||
        (f >= 14000000U && f <= 14350000U) ||
        (f >= 18068000U && f <= 18168000U) ||
        (f >= 21000000U && f <= 21450000U) ||
        (f >= 24890000U && f <= 24990000U) ||
        (f >= 28000000U && f <= 29700000U) ||
        (f >= 50000000U && f <= 54000000U) ||
        (f >= 70000000U && f <= 71000000U) ||
        (f >= 144000000U && f <= 148000000U) ||
        (f >= 222000000U && f <= 225000000U) ||
        (f >= 420000000U && f <= 450000000U);
}

} // namespace

PskReporter pskReporter;

void PskReporter::initializeReceiverId()
{
    if (receiver_id_initialized_) {
        return;
    }

#if defined(ARDUINO_ARCH_ESP32)
    const uint32_t value = esp_random();
#else
    const uint32_t value = (uint32_t)std::time(nullptr);
#endif
    receiver_id_[0] = (uint8_t)(value >> 24);
    receiver_id_[1] = (uint8_t)(value >> 16);
    receiver_id_[2] = (uint8_t)(value >> 8);
    receiver_id_[3] = (uint8_t)value;
    receiver_id_initialized_ = true;
}

bool PskReporter::queueSpot(const Ft8Spot& spot)
{
    if (!isNonEmpty(spot.callsign)) {
        LOG(LOG_WARN, "[psk] skip spot: missing station callsign\r\n");
        return false;
    }
    if (!isPlausibleAmateurFrequency(spot.freq_hz)) {
        LOG(LOG_WARN, "[psk] skip spot: implausible frequency=%lu callsign=%s\r\n",
            (unsigned long)spot.freq_hz, spot.callsign);
        return false;
    }

    for (size_t i = 0; i < queued_count_; ++i) {
        if (strcasecmp(queued_spots_[i].callsign, spot.callsign) != 0) {
            continue;
        }

        Ft8Spot& retained = queued_spots_[i];
        if (spot.snr_db > retained.snr_db) {
            char previous_grid[sizeof(retained.grid)];
            strlcpy(previous_grid, retained.grid, sizeof(previous_grid));
            retained = spot;
            if (!isNonEmpty(retained.grid) && isNonEmpty(previous_grid)) {
                strlcpy(retained.grid, previous_grid, sizeof(retained.grid));
            }
        } else if (!isNonEmpty(retained.grid) && isNonEmpty(spot.grid)) {
            strlcpy(retained.grid, spot.grid, sizeof(retained.grid));
        }
        return true;
    }

    if (queued_count_ >= kMaxQueuedSpots) {
        LOG(LOG_WARN, "[psk] queue full: dropping callsign=%s\r\n", spot.callsign);
        return false;
    }

    queued_spots_[queued_count_++] = spot;
    return true;
}

bool PskReporter::shouldIncludeTemplates(uint32_t now_ms) const
{
    return successful_packets_ < 3 ||
           last_template_ms_ == 0 ||
           (uint32_t)(now_ms - last_template_ms_) >= kTemplateIntervalMs;
}

bool PskReporter::flush()
{
    if (queued_count_ == 0) {
        return true;
    }

#if !defined(ARDUINO_ARCH_ESP32)
    queued_count_ = 0;
    return true;
#else
    const char* receiver_callsign = ui_get_mycall();
    if (!isNonEmpty(receiver_callsign)) {
        LOG(LOG_ERROR, "[psk] batch not sent: missing receiver callsign\r\n");
        return false;
    }

    initializeReceiverId();
    const uint32_t now_ms = millis();
    const bool include_templates = shouldIncludeTemplates(now_ms);

    uint8_t packet[kMaxPacketSize];
    PacketBuilder out(packet, sizeof(packet));

    out.appendBe16(10);                         // IPFIX version
    const size_t packet_length_at = out.size();
    out.appendBe16(0);                          // Patched after assembly
    out.appendBe32((uint32_t)time(nullptr));    // Export time
    out.appendBe32(sequence_);                  // First report sequence number
    out.appendBytes(receiver_id_, sizeof(receiver_id_));

    if (include_templates) {
        out.appendBytes(kReceiverTemplate, sizeof(kReceiverTemplate));
        out.appendBytes(kSenderTemplate, sizeof(kSenderTemplate));
    }

    const size_t receiver_set_start = out.size();
    out.appendBe16(kReceiverTemplateId);
    const size_t receiver_length_at = out.size();
    out.appendBe16(0);
    out.appendString(receiver_callsign);
    out.appendString(ui_get_mygrid());
    out.appendString(ui_get_mysoftware());
    out.appendString(ui_get_myantenna());
    out.padSet(receiver_set_start);
    out.patchBe16(receiver_length_at, (uint16_t)(out.size() - receiver_set_start));

    const size_t sender_set_start = out.size();
    out.appendBe16(kSenderTemplateId);
    const size_t sender_length_at = out.size();
    out.appendBe16(0);
    for (size_t i = 0; i < queued_count_; ++i) {
        const Ft8Spot& spot = queued_spots_[i];
        out.appendString(spot.callsign);
        out.appendBe32(spot.freq_hz);
        out.appendU8((uint8_t)spot.snr_db);
        out.appendU8(0x80); // iMD is unknown/null
        out.appendString(isNonEmpty(spot.mode) ? spot.mode : "FT8");
        out.appendU8(0x01); // Information source: automatically decoded
        out.appendString(spot.grid);
        out.appendBe32(spot.timestamp);
    }
    out.padSet(sender_set_start);
    out.patchBe16(sender_length_at, (uint16_t)(out.size() - sender_set_start));
    out.patchBe16(packet_length_at, (uint16_t)out.size());

    if (!out.valid()) {
        LOG(LOG_ERROR, "[psk] batch assembly overflow: seq=%lu records=%u capacity=%u\r\n",
            (unsigned long)sequence_, (unsigned)queued_count_, (unsigned)sizeof(packet));
        return false;
    }

    if (!udp_initialized_) {
        udp_initialized_ = (udp_.begin(0) == 1);
        if (!udp_initialized_) {
            LOG(LOG_ERROR, "[psk] packet seq=%lu records=%u bytes=%u templates=%s "
                "write=0 endPacket=not-called result=udp-begin-failed\r\n",
                (unsigned long)sequence_, (unsigned)queued_count_,
                (unsigned)out.size(), include_templates ? "yes" : "no");
            return false;
        }
    }

    if (udp_.beginPacket(kReporterHost, kReporterPort) != 1) {
        LOG(LOG_ERROR, "[psk] packet seq=%lu records=%u bytes=%u templates=%s "
            "write=0 endPacket=not-called result=begin-failed\r\n",
            (unsigned long)sequence_, (unsigned)queued_count_,
            (unsigned)out.size(), include_templates ? "yes" : "no");
        return false;
    }

    const size_t written = udp_.write(packet, out.size());
    const int end_result = udp_.endPacket();
    const bool success = written == out.size() && end_result == 1;
    LOG(success ? LOG_INFO : LOG_ERROR,
        "[psk] packet seq=%lu records=%u bytes=%u templates=%s "
        "write=%u endPacket=%d result=%s\r\n",
        (unsigned long)sequence_, (unsigned)queued_count_,
        (unsigned)out.size(), include_templates ? "yes" : "no",
        (unsigned)written, end_result, success ? "ok" : "failed");

    if (!success) {
        return false;
    }

    sequence_ += (uint32_t)queued_count_;
    ++successful_packets_;
    if (include_templates) {
        last_template_ms_ = now_ms;
    }
    queued_count_ = 0;
    return true;
#endif
}
