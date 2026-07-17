#include "fan.h"


Fan::Fan(uint8_t gpio,
         float highTemperature,
         float lowTemperature)
{
    _gpio = gpio;

    _highTemperature = highTemperature;
    _lowTemperature = lowTemperature;

    _temperature = 0.0f;
    _fanOn = false;

    _sensor = nullptr;
}


bool Fan::begin()
{
    pinMode(_gpio, OUTPUT);
    digitalWrite(_gpio, LOW);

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


    if (temperature_sensor_get_celsius(_sensor, &_temperature) != ESP_OK)
        return;


    // hysteresis control

    if (!_fanOn)
    {
        if (_temperature >= _highTemperature)
        {
            _fanOn = true;
            digitalWrite(_gpio, HIGH);
        }
    }
    else
    {
        if (_temperature <= _lowTemperature)
        {
            _fanOn = false;
            digitalWrite(_gpio, LOW);
        }
    }
}


float Fan::getTemperature() const
{
    return roundf(_temperature); // the value comes from an 8 bits ADC, so we can round it to the nearest integer
}


bool Fan::isOn() const
{
    return _fanOn;
}