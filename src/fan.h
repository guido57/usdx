#pragma once

#include <Arduino.h>

extern "C" {
#include "driver/temperature_sensor.h"
}

class Fan
{
public:
    Fan(uint8_t gpio,
        float highTemperature,
        float lowTemperature);

    bool begin();

    void update();

    float getTemperature() const;

    bool isOn() const;

private:
    uint8_t _gpio;

    float _highTemperature;
    float _lowTemperature;

    float _temperature;

    bool _fanOn;

    temperature_sensor_handle_t _sensor;
};