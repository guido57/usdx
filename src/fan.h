#pragma once

#include <Arduino.h>
#include "driver/temperature_sensor.h"

class Fan
{
public:

    Fan(uint8_t gpio,
        float highTemperature,
        float lowTemperature,
        uint16_t minPWM = 5000);

    bool begin();
    void update();

    float getTemperature() const;
    bool isOn() const;

private:

    static constexpr uint32_t PWM_FREQUENCY = 20;
    static constexpr uint8_t PWM_RESOLUTION = 14;
    static constexpr uint16_t MAX_PWM = 16383; // 2^14 - 1

    uint8_t _gpio;

    float _highTemperature;
    float _lowTemperature;

    uint8_t _minPWM;

    float _temperature;
    bool _fanOn;

    temperature_sensor_handle_t _sensor;
};