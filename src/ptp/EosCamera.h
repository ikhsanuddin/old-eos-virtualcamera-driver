// Canon EOS camera session over PTP (WPD transport).
#pragma once

#include "WpdTransport.h"
#include "EosConstants.h"

#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace eos
{
    // HRESULT carrying a PTP response code (0x8004xxxx).
    inline HRESULT PtpError(uint16_t code) { return MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, code); }
    inline bool IsPtpError(HRESULT hr, uint16_t code) { return hr == PtpError(code); }

    enum class PropType : uint8_t { Unknown, U8, I8, U16, I16, U32, I32, Str };

    // Wire type of an EOS property's value (the event stream carries no type field).
    PropType PropertyType(uint32_t code);
    bool PropertyIsReadOnly(uint32_t code);

    struct Property
    {
        uint32_t code = 0;
        PropType type = PropType::Unknown;
        uint32_t value = 0;               // raw value (low bytes significant for u8/u16)
        std::string text;                 // string properties
        std::vector<uint32_t> allowed;    // allowed values from AvailListChanged (raw)
        bool readOnly = false;
        uint64_t serial = 0;              // bumps on every change

        int32_t SignedValue() const;
    };

    struct LiveViewFrame
    {
        std::vector<uint8_t> jpeg;
        bool hasAfFrame = false;
        uint32_t afX = 0, afY = 0, afW = 0, afH = 0;
        bool hasZoomPosition = false;
        uint32_t zoomX = 0, zoomY = 0;
    };

    // A file the camera produced for a capture to the PC.
    struct CapturedFile
    {
        std::string name;   // camera file name, e.g. IMG_0123.JPG
        uint16_t format = 0; // PTP object format (0x3801 JPEG, 0xB103 CR2)
        std::vector<uint8_t> data;
        bool IsJpeg() const { return format == 0x3801 || (data.size() > 3 && data[0] == 0xFF && data[1] == 0xD8); }
    };

    class EosCamera
    {
    public:
        EosCamera() = default;
        ~EosCamera();

        HRESULT Connect(const std::wstring& deviceId, const std::wstring& friendlyName);
        void Disconnect();
        bool IsConnected() const { return m_connected; }
        const std::wstring& Name() const { return m_name; }
        const std::wstring& DeviceId() const { return m_transport.DeviceId(); }

        // Drains the camera's event queue and updates the property cache.
        // changed (optional) receives the property codes that changed.
        HRESULT PollEvents(std::vector<uint32_t>* changed = nullptr);

        HRESULT StartLiveView();
        HRESULT StopLiveView();
        bool InLiveView() const { return m_liveView; }
        // S_OK with a frame, S_FALSE if the camera has no frame ready yet.
        HRESULT GetLiveViewFrame(LiveViewFrame& frame);

        HRESULT SetProperty(uint32_t code, uint32_t value);
        HRESULT SetPropertyString(uint32_t code, const std::string& value);
        bool GetProperty(uint32_t code, Property& out) const;
        std::vector<Property> Properties() const;
        uint64_t PropertySerial() const { return m_propSerial; }

        HRESULT AutoFocus();
        HRESULT CancelAutoFocus();
        // amount: -3..-1 drive towards near, 1..3 drive towards far (larger = bigger step).
        HRESULT DriveLens(int amount);
        // Live view magnification: 1, 5 or 10.
        HRESULT SetLiveViewZoom(uint32_t magnification);
        HRESULT SetLiveViewZoomPosition(uint32_t x, uint32_t y);
        HRESULT KeepDeviceOn();
        HRESULT PopupFlash();
        // Takes a still picture (saved where CaptureDestination points, normally the card).
        HRESULT Capture();
        // Full press without autofocus (EDSDK "Completely_NonAF"): shoots even when AF cannot lock.
        HRESULT CaptureWithoutAf();
        // SetProperty that waits out DeviceBusy (AF running, a property change still being applied).
        HRESULT SetPropertyWhenReady(uint32_t code, uint32_t value, DWORD timeoutMs = 6000);
        // Takes a picture straight to the PC (no memory card needed) and downloads every file it produced
        // (JPEG and/or RAW). The previous capture destination is restored afterwards.
        HRESULT CaptureToPc(std::vector<CapturedFile>& files, DWORD timeoutMs = 20000);
        const std::vector<uint16_t>& VendorOps() const { return m_vendorOps; }

        uint16_t LastResponseCode() const { return m_lastResponse; }
        bool SupportsOperation(uint16_t opcode) const;

    private:
        HRESULT Run(uint16_t op, std::initializer_list<uint32_t> params);
        void ParseEvents(const std::vector<uint8_t>& data, std::vector<uint32_t>* changed, size_t& records);
        void StoreValue(Property& p, const uint8_t* data, size_t size);

        mutable std::recursive_mutex m_lock;
        WpdTransport m_transport;
        std::wstring m_name;
        bool m_connected = false;
        bool m_liveView = false;
        bool m_evfChanged = false;
        uint32_t m_evfOutputBefore = 0;
        uint16_t m_lastResponse = 0;
        uint64_t m_propSerial = 0;
        std::vector<uint16_t> m_vendorOps;
        std::map<uint32_t, Property> m_props;

        struct PendingObject
        {
            uint32_t handle = 0;
            uint16_t format = 0;
            uint32_t size = 0;
            std::string name;
        };
        std::vector<PendingObject> m_newObjects; // objects announced by ObjectAddedEx / RequestObjectTransfer
        bool m_traceEvents = false;
    };
}
