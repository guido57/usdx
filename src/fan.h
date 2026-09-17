#pragma once

#include <Arduino.h>
#include "driver/temperature_sensor.h"


class Fan
{
public:

    Fan(uint8_t gpio,
        float highTemperature,
        float lowTemperature,
        uint8_t minPercent = 30);

    bool begin();
    void update();

    float getTemperature() const;
    bool isOn() const;


private:

    static constexpr uint32_t CYCLE_TIME_MS = 20000; // 20 seconds

    uint8_t _gpio;

    uint8_t _minPWM; // Minimum apparent fan speed in percent (used as minimum ON time in the temperature range)    

    float _highTemperature;
    float _lowTemperature;

    // Minimum apparent fan speed in percent
    // Used as minimum ON time in the temperature range.
    uint8_t _minPercent;

    float _temperature;
    bool _fanOn;

    temperature_sensor_handle_t _sensor;

    uint32_t _cycleStart;
};