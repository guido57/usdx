#include <Arduino.h>
#include "fan.h"


Fan::Fan(uint8_t gpio,
         float highTemperature,
         float lowTemperature,
         uint16_t minPWM)
{
    _gpio = gpio;

    _highTemperature = highTemperature;
    _lowTemperature = lowTemperature;

    _minPWM = minPWM;

    _temperature = 0.0f;
    _fanOn = false;

    _sensor = nullptr;
}


bool Fan::begin()
{
    if (_sensor != nullptr)
        return true;


    pinMode(_gpio, OUTPUT);

    // Configure PWM
    if (!ledcAttach(_gpio, PWM_FREQUENCY, PWM_RESOLUTION))
        return false;

    // Fan initially OFF
    ledcWrite(_gpio, 0);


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


    return true;
}


void Fan::update()
{
    if (_sensor == nullptr)
        return;


    // Read temperature
    if (temperature_sensor_get_celsius(_sensor, &_temperature) != ESP_OK)
    {
        // Fail-safe: full speed
        _fanOn = true;
        ledcWrite(_gpio, MAX_PWM);
        printf("Fan::update() - Failed to read temperature sensor. Fan at full speed.\n");
        return;
    }


    // Below low temperature: fan OFF
    if (_temperature <= _lowTemperature)
    {
        _fanOn = false;
        ledcWrite(_gpio, 0);
        printf("Fan::update() - Temperature %.2f°C below low threshold %.2f°C. Fan OFF.\n", _temperature, _lowTemperature);
        return;
    }


    // Above high temperature: fan at maximum speed
    if (_temperature >= _highTemperature)
    {
        _fanOn = true;
        ledcWrite(_gpio, MAX_PWM);
        printf("Fan::update() - Temperature %.2f°C above high threshold %.2f°C. Fan at maximum speed.\n", _temperature, _highTemperature);
        return;
    }


    // Temperature is between lowTemperature and highTemperature.
    //
    // Map temperature linearly:
    //
    // lowTemperature  -> minPWM
    // highTemperature -> MAX_PWM

    float ratio =
        (_temperature - _lowTemperature) /
        (_highTemperature - _lowTemperature);

    uint16_t pwm =
        (uint16_t)roundf(
            _minPWM +
            ratio * (MAX_PWM - _minPWM)
        );


    _fanOn = true;

    // pwm = 255; // TEMPORARY: Set fan to full speed for testing purposes. Remove this line after testing.
    ledcWrite(_gpio, pwm);
    printf("Fan::update() - Temperature %.2f°C between thresholds. Fan PWM set to %d.\n", _temperature, pwm);
}


float Fan::getTemperature() const
{
    return roundf(_temperature);
}


bool Fan::isOn() const
{
    return _fanOn;
}