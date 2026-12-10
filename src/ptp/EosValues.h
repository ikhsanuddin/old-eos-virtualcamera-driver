// Human-readable names and value labels for Canon EOS properties.
#pragma once
#include "EosCamera.h"
#include <string>

namespace eos
{
    // Friendly property name, or nullptr if the property is not one we present.
    const wchar_t* PropertyName(uint32_t code);
    // Label for a raw value of a property ("f/5.6", "1/125", "ISO 400", ...). Falls back to hex.
    std::wstring FormatValue(uint32_t code, uint32_t raw);
    std::wstring FormatProperty(const Property& p);

    // Numeric helpers used for mapping Windows camera controls.
    double ApertureFNumber(uint32_t raw);        // 0 if unknown/auto
    double ShutterSeconds(uint32_t raw);         // 0 if unknown/auto/bulb
    uint32_t IsoNumber(uint32_t raw);            // 0 = auto/unknown
    double ExposureCompensationStops(uint32_t raw);
}
