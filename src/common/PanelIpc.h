// Contract between the tray app and the control panel, a separate WinUI 3 process in the same session.
//
// The tray app owns the camera. It publishes a snapshot (camera state, properties with their labels, image controls)
// and the live preview into a Local\ section, guarded by a named mutex. The panel polls the section and sends
// commands back with WM_COPYDATA to the tray app's message window. Live view runs while a panel is connected.
#pragma once

#include <windows.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include "Ipc.h"

namespace panelipc
{
    constexpr wchar_t kSectionName[] = L"Local\\CanonOldEosCamera.Panel.v1";
    constexpr wchar_t kLockName[] = L"Local\\CanonOldEosCamera.Panel.Lock.v1";
    constexpr wchar_t kInstanceMutex[] = L"Local\\CanonOldEosCamera.Panel.Instance";
    constexpr wchar_t kPanelExe[] = L"panel\\CanonOldEosCameraPanel.exe"; // relative to the tray app's folder
    constexpr wchar_t kPanelTitle[] = L"Canon Old EOS Camera Driver";        // the panel's window title

    constexpr uint32_t kMagic = 0x4C4E5043; // 'CPNL'
    constexpr uint32_t kVersion = 1;
    constexpr ULONG_PTR kCopyDataTag = 0x43504E4C; // COPYDATASTRUCT::dwData of every panel command

    constexpr uint32_t kMaxSnapshotBytes = 1024 * 1024;
    constexpr uint32_t kMaxPreviewBytes = ipc::kMaxWidth * ipc::kMaxHeight * 4;
    constexpr size_t kSnapshotOffset = 4096;
    constexpr size_t kPreviewOffset = kSnapshotOffset + kMaxSnapshotBytes;
    constexpr size_t kSectionBytes = kPreviewOffset + kMaxPreviewBytes;

    struct Header
    {
        uint32_t magic;
        uint32_t version;
        uint32_t trayPid;
        uint32_t reserved0;
        uint64_t trayWindow;  // HWND the panel sends commands to
        uint64_t panelWindow; // HWND of the connected panel, 0 if none (a second panel instance hands over to it)
        uint64_t snapshotSeq; // bumps on every snapshot write
        uint32_t snapshotBytes;
        uint32_t previewWidth;
        uint32_t previewHeight;
        uint32_t reserved1;
        uint64_t previewSeq;  // bumps on every preview frame (BGRA, top-down, opaque)
    };
    static_assert(sizeof(Header) <= kSnapshotOffset);

    enum class Command : uint32_t
    {
        Hello = 1,   // a = panel HWND: start publishing, live view on
        Bye,         // panel is closing: live view off
        AutoFocus,
        FocusStep,   // a = -3..3, negative is nearer
        TakePhoto,
        PopupFlash,
        Magnify,     // a = 1, 5 or 10
        SetProperty, // a = property code, b = raw value
        SetControl,  // a = ipc::Control, b = value, c = flags
        ResetImage,  // zoom, pan, tilt, brightness, contrast and saturation back to default
    };

    struct CommandData
    {
        uint32_t command;
        uint32_t reserved;
        int64_t a, b, c;
    };

    struct Choice
    {
        uint32_t value = 0;
        std::wstring label;
    };

    struct Property
    {
        uint32_t code = 0;
        uint32_t value = 0;
        bool readOnly = true;
        std::wstring name;           // "Aperture"
        std::wstring display;        // current value as text, "f/5.6"
        std::vector<Choice> choices; // values the camera accepts right now (just the current one when it offers no list)
    };

    struct Snapshot
    {
        ipc::CameraState state = ipc::CameraState::NoCamera;
        std::wstring cameraName;
        std::wstring status; // extra detail from the service, may be empty
        bool virtualCamera = false;
        bool liveView = false;
        bool clientStreaming = false;
        double fps = 0;
        uint32_t outputWidth = 0, outputHeight = 0;
        std::vector<Property> properties;
        ipc::ControlState controls[ipc::kControlCount]{};
    };

    // Flat binary encoding. Both ends are this same build on the same machine, so no versioning beyond kVersion.
    class Writer
    {
    public:
        void U32(uint32_t v) { Raw(&v, sizeof(v)); }
        void F64(double v) { Raw(&v, sizeof(v)); }
        void Str(const std::wstring& s)
        {
            U32(static_cast<uint32_t>(s.size()));
            Raw(s.data(), s.size() * sizeof(wchar_t));
        }
        void Raw(const void* p, size_t n)
        {
            const auto* b = static_cast<const uint8_t*>(p);
            m_data.insert(m_data.end(), b, b + n);
        }
        const std::vector<uint8_t>& Data() const { return m_data; }

    private:
        std::vector<uint8_t> m_data;
    };

    class Reader
    {
    public:
        Reader(const uint8_t* data, size_t size) : m_data(data), m_size(size) {}
        bool Ok() const { return m_ok; }
        uint32_t U32() { uint32_t v = 0; Raw(&v, sizeof(v)); return v; }
        double F64() { double v = 0; Raw(&v, sizeof(v)); return v; }
        std::wstring Str()
        {
            uint32_t n = U32();
            if (!m_ok || n > (m_size - m_pos) / sizeof(wchar_t))
            {
                m_ok = false;
                return {};
            }
            std::wstring s(reinterpret_cast<const wchar_t*>(m_data + m_pos), n);
            m_pos += n * sizeof(wchar_t);
            return s;
        }
        void Raw(void* p, size_t n)
        {
            if (!m_ok || n > m_size - m_pos)
            {
                m_ok = false;
                std::memset(p, 0, n);
                return;
            }
            std::memcpy(p, m_data + m_pos, n);
            m_pos += n;
        }

    private:
        const uint8_t* m_data;
        size_t m_size;
        size_t m_pos = 0;
        bool m_ok = true;
    };

    inline std::vector<uint8_t> Serialize(const Snapshot& s)
    {
        Writer w;
        w.U32(static_cast<uint32_t>(s.state));
        w.Str(s.cameraName);
        w.Str(s.status);
        w.U32((s.virtualCamera ? 1u : 0u) | (s.liveView ? 2u : 0u) | (s.clientStreaming ? 4u : 0u));
        w.F64(s.fps);
        w.U32(s.outputWidth);
        w.U32(s.outputHeight);
        w.U32(static_cast<uint32_t>(s.properties.size()));
        for (const auto& p : s.properties)
        {
            w.U32(p.code);
            w.U32(p.value);
            w.U32(p.readOnly ? 1 : 0);
            w.Str(p.name);
            w.Str(p.display);
            w.U32(static_cast<uint32_t>(p.choices.size()));
            for (const auto& c : p.choices)
            {
                w.U32(c.value);
                w.Str(c.label);
            }
        }
        w.Raw(s.controls, sizeof(s.controls));
        return w.Data();
    }

    inline bool Deserialize(const uint8_t* data, size_t size, Snapshot& s)
    {
        Reader r(data, size);
        Snapshot out;
        out.state = static_cast<ipc::CameraState>(r.U32());
        out.cameraName = r.Str();
        out.status = r.Str();
        uint32_t flags = r.U32();
        out.virtualCamera = (flags & 1) != 0;
        out.liveView = (flags & 2) != 0;
        out.clientStreaming = (flags & 4) != 0;
        out.fps = r.F64();
        out.outputWidth = r.U32();
        out.outputHeight = r.U32();
        uint32_t count = r.U32();
        for (uint32_t i = 0; i < count && r.Ok(); i++)
        {
            Property p;
            p.code = r.U32();
            p.value = r.U32();
            p.readOnly = r.U32() != 0;
            p.name = r.Str();
            p.display = r.Str();
            uint32_t choices = r.U32();
            for (uint32_t j = 0; j < choices && r.Ok(); j++)
            {
                Choice c;
                c.value = r.U32();
                c.label = r.Str();
                p.choices.push_back(std::move(c));
            }
            out.properties.push_back(std::move(p));
        }
        r.Raw(out.controls, sizeof(out.controls));
        if (!r.Ok())
            return false;
        s = std::move(out);
        return true;
    }
}
