#include <Arduino.h>
#include "fan.h"


Fan::Fan(uint8_t gpio,
         float highTemperature,
         float lowTemperature,
         uint8_t minPWM)
{
    _gpio = gpio;

    _highTemperature = highTemperature;
    _lowTemperature = lowTemperature;

    _minPWM = minPWM;

    if (_minPWM > 100)
        _minPWM = 100;

    _temperature = 0.0f;
    _fanOn = false;

    _sensor = nullptr;

    _cycleStart = 0;
}


bool Fan::begin()
{
    if (_sensor != nullptr)
        return true;


    pinMode(_gpio, OUTPUT);

    // Fan initially OFF
    digitalWrite(_gpio, LOW);


    // Configure temperature sensor
    temperature_sensor_config_t config =
        TEMPERATURE_SENSOR_CONFIG_DEFAULT(20, 100);

    esp_err_t ret =
        temperature_sensor_install(&config, &_sensor);

    if (ret != ESP_OK)
        return false;


    ret = temperature_sensor_enable(_sensor);

    if (ret != ESP_OK)
        return false;


    _cycleStart = millis();

    return true;
}


void Fan::update()
{
    if (_sensor == nullptr)
        return;


    // Read temperature
    if (temperature_sensor_get_celsius(_sensor, &_temperature) != ESP_OK)
    {
        // Fail-safe: fan continuously ON
        _fanOn = true;
        digitalWrite(_gpio, HIGH);

        printf("Fan::update() - Failed to read temperature sensor. "
               "Fan ON.\n");

        return;
    }


    // ------------------------------------------------------------
    // Temperature below low threshold
    // ------------------------------------------------------------

    if (_temperature <= _lowTemperature)
    {
        _fanOn = false;
        digitalWrite(_gpio, LOW);

        // printf("Fan::update() - Temperature %.2f°C below "
        //        "low threshold %.2f°C. Fan OFF.\n",
        //        _temperature,
        //        _lowTemperature);

        return;
    }


    // ------------------------------------------------------------
    // Temperature above high threshold
    // ------------------------------------------------------------

    if (_temperature >= _highTemperature)
    {
        _fanOn = true;
        digitalWrite(_gpio, HIGH);

        // printf("Fan::update() - Temperature %.2f°C above "
        //        "high threshold %.2f°C. Fan ON.\n",
        //        _temperature,
        //        _highTemperature);

        return;
    }


    // ------------------------------------------------------------
    // Temperature between low and high thresholds
    // ------------------------------------------------------------

    float ratio =
        (_temperature - _lowTemperature) /
        (_highTemperature - _lowTemperature);


    // Apparent speed:
    //
    // lowTemperature  -> _minPWM
    // highTemperature -> 100%
    //
    float speedPercent =
        _minPWM +
        ratio * (100.0f - _minPWM);


    // Convert apparent speed into ON time within the 20 s cycle.
    //
    // Example:
    //
    // 25% ->  5 s ON + 15 s OFF
    // 50% -> 10 s ON + 10 s OFF
    // 75% -> 15 s ON +  5 s OFF
    // 100% -> 20 s ON
    //
    uint32_t onTime =
        (uint32_t)roundf(
            CYCLE_TIME_MS * speedPercent / 100.0f
        );


    // Start a new cycle when the previous one has expired.
    uint32_t elapsed = millis() - _cycleStart;

    if (elapsed >= CYCLE_TIME_MS)
    {
        _cycleStart = millis();
        elapsed = 0;
    }


    // ON during the first part of the cycle,
    // OFF during the remaining part.
    bool newFanOn = (elapsed < onTime);


    if (newFanOn != _fanOn)
    {
        _fanOn = newFanOn;
        digitalWrite(_gpio, _fanOn ? HIGH : LOW);
    }


    // printf("Fan::update() - Temperature %.2f°C, "
    //        "speed %.1f%%, ON time %lu ms, Fan %s.\n",
    //        _temperature,
    //        speedPercent,
    //        (unsigned long)onTime,
    //        _fanOn ? "ON" : "OFF");
}


float Fan::getTemperature() const
{
    return roundf(_temperature);
}


bool Fan::isOn() const
{
    return _fanOn;
}