// The panel's side of the shared section: reads what the tray app publishes and sends commands back.
#pragma once
#include "../common/PanelIpc.h"

class TrayLink
{
public:
    TrayLink() = default;
    TrayLink(const TrayLink&) = delete;
    TrayLink& operator=(const TrayLink&) = delete;
    ~TrayLink() { Close(); }

    bool IsOpen() const { return m_view != nullptr; }
    bool Open();       // false while the tray app isn't running
    void Close();
    bool TrayAlive() const;
    HWND PanelWindow() const; // the panel the tray app is talking to right now

    // Each returns true and fills in the data when it changed since seq.
    bool ReadSnapshot(uint64_t& seq, panelipc::Snapshot& out);
    bool ReadPreview(uint64_t& seq, std::vector<uint8_t>& bgra, uint32_t& width, uint32_t& height);

    bool Send(HWND from, panelipc::Command command, int64_t a = 0, int64_t b = 0, int64_t c = 0) const;

private:
    const panelipc::Header* Head() const { return reinterpret_cast<const panelipc::Header*>(m_view); }
    HWND TrayWindow() const;
    bool Lock() const;
    void Unlock() const;

    HANDLE m_section = nullptr;
    HANDLE m_lock = nullptr;
    HANDLE m_process = nullptr;
    const uint8_t* m_view = nullptr;
    std::vector<uint8_t> m_scratch;
};
