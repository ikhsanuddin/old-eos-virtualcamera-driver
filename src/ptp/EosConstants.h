// Canon EOS PTP constants. Values documented in docs/protocol-notes.md.
#pragma once
#include <cstdint>

namespace eos
{
    namespace rc
    {
        constexpr uint16_t OK = 0x2001;
        constexpr uint16_t GeneralError = 0x2002;
        constexpr uint16_t OperationNotSupported = 0x2005;
        constexpr uint16_t DevicePropNotSupported = 0x200A;
        constexpr uint16_t DeviceBusy = 0x2019;
        constexpr uint16_t InvalidDevicePropValue = 0x201C;
        constexpr uint16_t CanonOperationRefused = 0xA005;
        constexpr uint16_t CanonLowBattery = 0xA101;
        constexpr uint16_t CanonNotReady = 0xA102;
    }

    namespace op
    {
        constexpr uint16_t GetObjectInfo = 0x9103;
        constexpr uint16_t GetObject = 0x9104;
        constexpr uint16_t RemoteRelease = 0x910F;
        constexpr uint16_t SetDevicePropValueEx = 0x9110;
        constexpr uint16_t GetRemoteMode = 0x9113;
        constexpr uint16_t SetRemoteMode = 0x9114;
        constexpr uint16_t SetEventMode = 0x9115;
        constexpr uint16_t GetEvent = 0x9116;
        constexpr uint16_t TransferComplete = 0x9117;
        constexpr uint16_t PCHDDCapacity = 0x911A;
        constexpr uint16_t SetUILock = 0x911B;
        constexpr uint16_t ResetUILock = 0x911C;
        constexpr uint16_t KeepDeviceOn = 0x911D;
        constexpr uint16_t RequestDevicePropValue = 0x9127;
        constexpr uint16_t RemoteReleaseOn = 0x9128;
        constexpr uint16_t RemoteReleaseOff = 0x9129;
        constexpr uint16_t PopupBuiltinFlash = 0x9131;
        constexpr uint16_t InitiateViewfinder = 0x9151;
        constexpr uint16_t TerminateViewfinder = 0x9152;
        constexpr uint16_t GetViewFinderData = 0x9153;
        constexpr uint16_t DoAf = 0x9154;
        constexpr uint16_t DriveLens = 0x9155;
        constexpr uint16_t DepthOfFieldPreview = 0x9156;
        constexpr uint16_t ClickWB = 0x9157;
        constexpr uint16_t Zoom = 0x9158;
        constexpr uint16_t ZoomPosition = 0x9159;
        constexpr uint16_t AfCancel = 0x9160;
    }

    namespace ev
    {
        constexpr uint32_t ObjectAddedEx = 0xC181;
        constexpr uint32_t ObjectRemoved = 0xC182;
        constexpr uint32_t RequestObjectTransfer = 0xC186;
        constexpr uint32_t PropValueChanged = 0xC189;
        constexpr uint32_t AvailListChanged = 0xC18A;
        constexpr uint32_t CameraStatusChanged = 0xC18B;
        constexpr uint32_t WillSoonShutdown = 0xC18D;
    }

    namespace prop
    {
        constexpr uint32_t Aperture = 0xD101;
        constexpr uint32_t ShutterSpeed = 0xD102;
        constexpr uint32_t ISOSpeed = 0xD103;
        constexpr uint32_t ExpCompensation = 0xD104;
        constexpr uint32_t AutoExposureMode = 0xD105;
        constexpr uint32_t DriveMode = 0xD106;
        constexpr uint32_t MeteringMode = 0xD107;
        constexpr uint32_t FocusMode = 0xD108;
        constexpr uint32_t WhiteBalance = 0xD109;
        constexpr uint32_t ColorTemperature = 0xD10A;
        constexpr uint32_t WhiteBalanceAdjustA = 0xD10B;
        constexpr uint32_t WhiteBalanceAdjustB = 0xD10C;
        constexpr uint32_t ColorSpace = 0xD10F;
        constexpr uint32_t PictureStyle = 0xD110;
        constexpr uint32_t BatteryPower = 0xD111;
        constexpr uint32_t CameraTime = 0xD113;
        constexpr uint32_t AutoPowerOff = 0xD114;
        constexpr uint32_t Owner = 0xD115;
        constexpr uint32_t ModelID = 0xD116;
        constexpr uint32_t AvailableShots = 0xD11B;
        constexpr uint32_t CaptureDestination = 0xD11C;
        constexpr uint32_t BracketMode = 0xD11D;
        constexpr uint32_t ImageFormat = 0xD120;
        constexpr uint32_t ImageFormatCF = 0xD121;
        constexpr uint32_t ImageFormatSD = 0xD122;
        constexpr uint32_t ImageFormatExtHD = 0xD123;
        constexpr uint32_t QuickReviewTime = 0xD1A9;
        constexpr uint32_t SerialNumber = 0xD1AF;
        constexpr uint32_t EVFOutputDevice = 0xD1B0;
        constexpr uint32_t EVFMode = 0xD1B1;
        constexpr uint32_t DepthOfFieldPreview = 0xD1B2;
        constexpr uint32_t EVFSharpness = 0xD1B3;
        constexpr uint32_t EVFWBMode = 0xD1B4;
        constexpr uint32_t EVFColorTemp = 0xD1B6;
        constexpr uint32_t ExposureSimMode = 0xD1B7;
        constexpr uint32_t EVFRecordStatus = 0xD1B8;
        constexpr uint32_t LvAfSystem = 0xD1BA;
        constexpr uint32_t MovSize = 0xD1BB;
        constexpr uint32_t FlashChargingState = 0xD1C0;
        constexpr uint32_t AloMode = 0xD1C1;
        constexpr uint32_t BuiltinStroboMode = 0xD1C6;
        constexpr uint32_t Artist = 0xD1D0;
        constexpr uint32_t Copyright = 0xD1D1;
        constexpr uint32_t LensName = 0xD1D8;
        constexpr uint32_t AEB = 0xD1D9;
        constexpr uint32_t StroboFiring = 0xD1DC;
        constexpr uint32_t LensID = 0xD1DD;
        constexpr uint32_t HighISONoiseReduction = 0xD178;
        constexpr uint32_t ShutterCounter = 0xD1AC;
        constexpr uint32_t LensStatus = 0xD1A8;
        constexpr uint32_t TempStatus = 0xD1AB;
    }

    // EVFOutputDevice bitmask
    constexpr uint32_t kEvfOutputTft = 1;
    constexpr uint32_t kEvfOutputPc = 2;

    // CaptureDestination values
    constexpr uint32_t kCaptureToCard = 1;
    constexpr uint32_t kCaptureToPc = 4;
}
