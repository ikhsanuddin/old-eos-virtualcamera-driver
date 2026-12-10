#include "EosValues.h"

#include <cstdio>
#include <cmath>

namespace eos
{
    namespace
    {
        struct NumEntry { uint32_t raw; double num; };
        struct LabelEntry { uint32_t raw; const wchar_t* label; };

        // Aperture (D101): raw -> f-number
        const NumEntry kAperture[] = {
            {0x08,1.0},{0x0B,1.1},{0x0C,1.2},{0x0D,1.2},{0x10,1.4},{0x13,1.6},{0x14,1.8},{0x15,1.8},{0x18,2.0},{0x1B,2.2},
            {0x1C,2.5},{0x1D,2.5},{0x20,2.8},{0x23,3.2},{0x24,3.5},{0x25,3.5},{0x28,4.0},{0x2B,4.5},{0x2C,4.5},{0x2D,5.0},
            {0x30,5.6},{0x33,6.3},{0x34,6.7},{0x35,7.1},{0x38,8.0},{0x3B,9.0},{0x3C,9.5},{0x3D,10},{0x40,11},{0x43,13},
            {0x44,13},{0x45,14},{0x48,16},{0x4B,18},{0x4C,19},{0x4D,20},{0x50,22},{0x53,25},{0x54,27},{0x55,29},{0x58,32},
            {0x5B,36},{0x5C,38},{0x5D,40},{0x60,45},{0x63,51},{0x64,54},{0x65,57},{0x68,64},{0x6B,72},{0x6C,76},{0x6D,81},{0x70,91},
        };

        // Shutter speed (D102): raw -> seconds
        const NumEntry kShutter[] = {
            {0x10,30},{0x13,25},{0x14,20},{0x15,20},{0x18,15},{0x1B,13},{0x1C,10},{0x1D,10},{0x20,8},{0x23,6},{0x24,6},{0x25,5},
            {0x28,4},{0x2B,3.2},{0x2C,3},{0x2D,2.5},{0x30,2},{0x33,1.6},{0x34,1.5},{0x35,1.3},{0x38,1},{0x3B,0.8},{0x3C,0.7},
            {0x3D,0.6},{0x40,0.5},{0x43,0.4},{0x44,0.3},{0x45,0.3},{0x48,1.0/4},{0x4B,1.0/5},{0x4C,1.0/6},{0x4D,1.0/6},{0x50,1.0/8},
            {0x53,1.0/10},{0x54,1.0/10},{0x55,1.0/13},{0x58,1.0/15},{0x5B,1.0/20},{0x5C,1.0/20},{0x5D,1.0/25},{0x60,1.0/30},
            {0x63,1.0/40},{0x64,1.0/45},{0x65,1.0/50},{0x68,1.0/60},{0x6B,1.0/80},{0x6C,1.0/90},{0x6D,1.0/100},{0x70,1.0/125},
            {0x73,1.0/160},{0x74,1.0/180},{0x75,1.0/200},{0x78,1.0/250},{0x7B,1.0/320},{0x7C,1.0/350},{0x7D,1.0/400},{0x80,1.0/500},
            {0x83,1.0/640},{0x84,1.0/750},{0x85,1.0/800},{0x88,1.0/1000},{0x8B,1.0/1250},{0x8C,1.0/1500},{0x8D,1.0/1600},
            {0x90,1.0/2000},{0x93,1.0/2500},{0x94,1.0/3000},{0x95,1.0/3200},{0x98,1.0/4000},{0x9B,1.0/5000},{0x9C,1.0/6000},
            {0x9D,1.0/6400},{0xA0,1.0/8000},{0xA8,1.0/16000},
        };

        // ISO (D103): raw -> ISO number
        const NumEntry kIso[] = {
            {0x28,6},{0x30,12},{0x38,25},{0x40,50},{0x43,64},{0x45,80},{0x48,100},{0x4B,125},{0x4D,160},{0x50,200},{0x53,250},
            {0x55,320},{0x58,400},{0x5B,500},{0x5D,640},{0x60,800},{0x63,1000},{0x65,1250},{0x68,1600},{0x6B,2000},{0x6D,2500},
            {0x70,3200},{0x73,4000},{0x75,5000},{0x78,6400},{0x7B,8000},{0x7D,10000},{0x80,12800},{0x83,16000},{0x85,20000},{0x88,25600},
        };

        const LabelEntry kWhiteBalance[] = {
            {0,L"Auto"},{1,L"Daylight"},{2,L"Cloudy"},{3,L"Tungsten"},{4,L"Fluorescent"},{5,L"Flash"},{6,L"Custom"},
            {8,L"Shadow"},{9,L"Color temperature"},{10,L"PC-1"},{11,L"PC-2"},{12,L"PC-3"},{15,L"Manual 2"},{16,L"Manual 3"},
            {18,L"Manual 4"},{19,L"Manual 5"},{20,L"PC-4"},{21,L"PC-5"},{23,L"AWB White"},
        };
        const LabelEntry kAeMode[] = {
            {0,L"P"},{1,L"Tv"},{2,L"Av"},{3,L"M"},{4,L"Bulb"},{5,L"A-DEP"},{6,L"DEP"},{7,L"Custom"},{8,L"Lock"},{9,L"Full auto"},
            {10,L"Night portrait"},{11,L"Sports"},{12,L"Portrait"},{13,L"Landscape"},{14,L"Close-up"},{15,L"Flash off"},
            {19,L"Creative auto"},{20,L"Movie"},
        };
        const LabelEntry kFocusMode[] = { {0,L"One Shot"},{1,L"AI Servo"},{2,L"AI Focus"},{3,L"Manual (MF)"} };
        const LabelEntry kMetering[] = {
            {0,L"Center-weighted"},{1,L"Spot"},{2,L"Average"},{3,L"Evaluative"},{4,L"Partial"},{5,L"Center-weighted average"},
        };
        const LabelEntry kDrive[] = {
            {0,L"Single"},{1,L"Continuous"},{2,L"Video"},{4,L"Continuous high"},{5,L"Continuous low"},{7,L"Continuous timer"},
            {0x10,L"Timer 10 s"},{0x11,L"Timer 2 s"},
        };
        const LabelEntry kPictureStyle[] = {
            {0x81,L"Standard"},{0x82,L"Portrait"},{0x83,L"Landscape"},{0x84,L"Neutral"},{0x85,L"Faithful"},{0x86,L"Monochrome"},
            {0x87,L"Auto"},{0x21,L"User defined 1"},{0x22,L"User defined 2"},{0x23,L"User defined 3"},
        };
        const LabelEntry kLvAf[] = { {0,L"Quick mode"},{1,L"Live mode"},{2,L"Live face detection"},{3,L"Live multi"} };
        const LabelEntry kColorSpace[] = { {1,L"sRGB"},{2,L"Adobe RGB"} };
        const LabelEntry kAlo[] = { {0,L"Standard"},{1,L"Low"},{2,L"Strong"},{3,L"Off"} };
        const LabelEntry kCaptureDest[] = { {1,L"Memory card"},{2,L"Memory card"},{4,L"Computer"} };
        const LabelEntry kBattery[] = { {0,L"Low"},{1,L"50%"},{2,L"100%"},{4,L"75%"},{5,L"25%"} };

        template <size_t N>
        const wchar_t* FindLabel(const LabelEntry (&table)[N], uint32_t raw)
        {
            for (const auto& e : table)
                if (e.raw == raw)
                    return e.label;
            return nullptr;
        }

        template <size_t N>
        double FindNum(const NumEntry (&table)[N], uint32_t raw)
        {
            for (const auto& e : table)
                if (e.raw == raw)
                    return e.num;
            return 0;
        }

        std::wstring Hex(uint32_t raw)
        {
            wchar_t buf[16];
            swprintf_s(buf, L"0x%X", raw);
            return buf;
        }

        std::wstring Fmt(const wchar_t* fmt, double v)
        {
            wchar_t buf[32];
            swprintf_s(buf, fmt, v);
            return buf;
        }
    }

    double ApertureFNumber(uint32_t raw) { return FindNum(kAperture, raw & 0xFFFF); }
    double ShutterSeconds(uint32_t raw) { return FindNum(kShutter, raw & 0xFFFF); }
    uint32_t IsoNumber(uint32_t raw) { return static_cast<uint32_t>(FindNum(kIso, raw & 0xFFFF)); }

    double ExposureCompensationStops(uint32_t raw)
    {
        int v = static_cast<int8_t>(raw & 0xFF);
        int a = v < 0 ? -v : v;
        double frac = 0;
        switch (a % 8)
        {
        case 3: frac = 1.0 / 3; break;
        case 4: frac = 0.5; break;
        case 5: frac = 2.0 / 3; break;
        default: break;
        }
        double stops = (a / 8) + frac;
        return v < 0 ? -stops : stops;
    }

    const wchar_t* PropertyName(uint32_t code)
    {
        switch (code)
        {
        case prop::Aperture: return L"Aperture";
        case prop::ShutterSpeed: return L"Shutter speed";
        case prop::ISOSpeed: return L"ISO";
        case prop::ExpCompensation: return L"Exposure compensation";
        case prop::AutoExposureMode: return L"Shooting mode (dial)";
        case prop::DriveMode: return L"Drive mode";
        case prop::MeteringMode: return L"Metering mode";
        case prop::FocusMode: return L"AF mode";
        case prop::WhiteBalance: return L"White balance";
        case prop::ColorTemperature: return L"Color temperature (K)";
        case prop::WhiteBalanceAdjustA: return L"WB shift blue/amber";
        case prop::WhiteBalanceAdjustB: return L"WB shift green/magenta";
        case prop::ColorSpace: return L"Color space";
        case prop::PictureStyle: return L"Picture style";
        case prop::BatteryPower: return L"Battery";
        case prop::AutoPowerOff: return L"Auto power off (s)";
        case prop::Owner: return L"Owner";
        case prop::Artist: return L"Artist";
        case prop::Copyright: return L"Copyright";
        case prop::SerialNumber: return L"Serial number";
        case prop::AvailableShots: return L"Shots remaining";
        case prop::CaptureDestination: return L"Save photos to";
        case prop::ImageFormat: return L"Image quality";
        case prop::QuickReviewTime: return L"Image review time";
        case prop::EVFOutputDevice: return L"Live view output";
        case prop::EVFMode: return L"Live view enabled";
        case prop::LvAfSystem: return L"Live view AF method";
        case prop::ExposureSimMode: return L"Exposure simulation";
        case prop::AloMode: return L"Auto Lighting Optimizer";
        case prop::HighISONoiseReduction: return L"High ISO noise reduction";
        case prop::LensName: return L"Lens";
        case prop::ShutterCounter: return L"Shutter count";
        case prop::BuiltinStroboMode: return L"Built-in flash mode";
        case prop::FlashChargingState: return L"Flash charging";
        case prop::AEB: return L"Exposure bracketing (AEB)";
        default: return nullptr;
        }
    }

    std::wstring FormatValue(uint32_t code, uint32_t raw)
    {
        const wchar_t* label = nullptr;
        switch (code)
        {
        case prop::Aperture:
        {
            double f = ApertureFNumber(raw);
            if (f > 0) return Fmt(f < 10 ? L"f/%.1f" : L"f/%.0f", f);
            return (raw == 0 || (raw & 0xFFFF) == 0xFFFF) ? L"Auto" : Hex(raw);
        }
        case prop::ShutterSpeed:
        {
            uint32_t r = raw & 0xFFFF;
            if (r == 0) return L"Auto";
            if (r == 0x04 || r == 0x0C) return L"Bulb";
            double s = ShutterSeconds(r);
            if (s <= 0) return Hex(raw);
            if (s >= 0.3) return Fmt(L"%.1f\"", s);
            return Fmt(L"1/%.0f", 1.0 / s);
        }
        case prop::ISOSpeed:
        {
            uint32_t r = raw & 0xFFFF;
            if (r == 0) return L"Auto";
            uint32_t iso = IsoNumber(r);
            return iso ? L"ISO " + std::to_wstring(iso) : Hex(raw);
        }
        case prop::ExpCompensation:
            return Fmt(L"%+.1f EV", ExposureCompensationStops(raw));
        case prop::WhiteBalance: label = FindLabel(kWhiteBalance, raw & 0xFF); break;
        case prop::AutoExposureMode: label = FindLabel(kAeMode, raw & 0xFFFF); break;
        case prop::FocusMode: label = FindLabel(kFocusMode, raw); break;
        case prop::MeteringMode: label = FindLabel(kMetering, raw & 0xFF); break;
        case prop::DriveMode: label = FindLabel(kDrive, raw & 0xFFFF); break;
        case prop::PictureStyle: label = FindLabel(kPictureStyle, raw & 0xFF); break;
        case prop::LvAfSystem: label = FindLabel(kLvAf, raw); break;
        case prop::ColorSpace: label = FindLabel(kColorSpace, raw & 0xFFFF); break;
        case prop::AloMode: label = FindLabel(kAlo, raw); break;
        case prop::CaptureDestination: label = FindLabel(kCaptureDest, raw); break;
        case prop::BatteryPower: label = FindLabel(kBattery, raw & 0xFFFF); break;
        case prop::ColorTemperature: return std::to_wstring(raw) + L" K";
        case prop::AEB:
            if ((raw & 0xFF) == 0) return L"Off";
            return Fmt(L"\u00B1%.1f EV", ExposureCompensationStops(raw & 0xFF));
        case prop::QuickReviewTime:
            if (raw == 0) return L"Off";
            if (raw == 0xFF) return L"Hold";
            return std::to_wstring(raw) + L" s";
        case prop::EVFOutputDevice:
        {
            std::wstring s;
            if (raw & 1) s += L"Camera LCD ";
            if (raw & 2) s += L"PC ";
            return s.empty() ? L"Off" : s;
        }
        case prop::AvailableShots:
        case prop::ShutterCounter:
        case prop::AutoPowerOff:
            return std::to_wstring(static_cast<int32_t>(raw));
        case prop::WhiteBalanceAdjustA:
        case prop::WhiteBalanceAdjustB:
            return std::to_wstring(static_cast<int32_t>(raw));
        default:
            break;
        }
        return label ? std::wstring(label) : Hex(raw);
    }

    std::wstring FormatProperty(const Property& p)
    {
        if (p.type == PropType::Str)
            return std::wstring(p.text.begin(), p.text.end());
        return FormatValue(p.code, p.value);
    }
}
