#pragma once

#include <cstddef>
#include <cstdint>

#include "wifi_config.h"

#if defined(ARDUINO_ARCH_ESP32)
#include <WiFiUdp.h>
#endif

class PskReporter {
public:
    // Queue one decoded station for the current FT8 cycle. A callsign can
    // occur only once in the queue; the strongest observation is retained.
    bool queueSpot(const Ft8Spot& spot);

    // Send all queued stations in one PSK Reporter datagram. The queue is
    // cleared only after WiFiUDP reports a successful endPacket().
    bool flush();

    size_t queuedCount() const { return queued_count_; }

private:
    static constexpr size_t kMaxQueuedSpots = 30;

    Ft8Spot queued_spots_[kMaxQueuedSpots]{};
    size_t queued_count_ = 0;
    uint32_t sequence_ = 0;
    uint32_t successful_packets_ = 0;
    uint32_t last_template_ms_ = 0;
    uint8_t receiver_id_[4]{};
    bool receiver_id_initialized_ = false;
    bool udp_initialized_ = false;

#if defined(ARDUINO_ARCH_ESP32)
    WiFiUDP udp_;
#endif

    void initializeReceiverId();
    bool shouldIncludeTemplates(uint32_t now_ms) const;
};

extern PskReporter pskReporter;
