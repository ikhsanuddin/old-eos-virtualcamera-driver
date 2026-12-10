// WPD (Windows Portable Devices) transport for raw PTP operations.
// Uses the MTP vendor-extension commands of the in-box WPD MTP driver, so no driver
// replacement and no Canon SDK are needed.
#pragma once

#include <windows.h>
#include <PortableDeviceApi.h>
#include <wrl/client.h>

#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

namespace eos
{
    struct WpdDeviceInfo
    {
        std::wstring id;            // PnP device interface path (\\?\usb#vid_04a9&pid_31ea#...)
        std::wstring friendlyName;  // e.g. "Canon EOS 550D"
        std::wstring manufacturer;  // e.g. "Canon Inc."
    };

    struct PtpResponse
    {
        uint16_t code = 0;          // PTP response code (0x2001 = OK)
        std::vector<uint32_t> params;
        bool ok() const { return code == 0x2001; }
    };

    class WpdTransport
    {
    public:
        WpdTransport() = default;
        ~WpdTransport();
        WpdTransport(const WpdTransport&) = delete;
        WpdTransport& operator=(const WpdTransport&) = delete;

        // Lists WPD devices whose PnP id contains the given USB vendor id (default Canon 04A9).
        static HRESULT Enumerate(std::vector<WpdDeviceInfo>& devices, const wchar_t* vidFilter = L"vid_04a9");

        HRESULT Open(const std::wstring& deviceId);
        void Close();
        bool IsOpen() const { return m_device != nullptr; }
        const std::wstring& DeviceId() const { return m_deviceId; }

        // Vendor operation codes the device reports in its DeviceInfo.
        HRESULT GetSupportedVendorOps(std::vector<uint16_t>& ops);

        // Operation with no data phase.
        HRESULT Execute(uint16_t op, std::initializer_list<uint32_t> params, PtpResponse& response);
        // Operation with a device-to-host data phase.
        HRESULT ExecuteRead(uint16_t op, std::initializer_list<uint32_t> params, std::vector<uint8_t>& data, PtpResponse& response);
        // Operation with a host-to-device data phase.
        HRESULT ExecuteWrite(uint16_t op, std::initializer_list<uint32_t> params, const std::vector<uint8_t>& data, PtpResponse& response);

    private:
        HRESULT CreateCommand(REFPROPERTYKEY command, Microsoft::WRL::ComPtr<IPortableDeviceValues>& values);
        HRESULT SetOperation(IPortableDeviceValues* values, uint16_t op, std::initializer_list<uint32_t> params);
        HRESULT Send(IPortableDeviceValues* values, Microsoft::WRL::ComPtr<IPortableDeviceValues>& results);
        HRESULT ReadResponse(IPortableDeviceValues* results, PtpResponse& response);
        HRESULT EndTransfer(const wchar_t* context, PtpResponse& response);

        Microsoft::WRL::ComPtr<IPortableDevice> m_device;
        std::wstring m_deviceId;
    };
}
