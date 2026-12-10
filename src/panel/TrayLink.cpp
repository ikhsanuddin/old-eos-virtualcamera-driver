#include "pch.h"
#include "TrayLink.h"

using namespace panelipc;

bool TrayLink::Open()
{
    Close();
    m_section = OpenFileMappingW(FILE_MAP_READ, FALSE, kSectionName);
    m_lock = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, kLockName);
    if (m_section && m_lock)
        m_view = static_cast<const uint8_t*>(MapViewOfFile(m_section, FILE_MAP_READ, 0, 0, kSectionBytes));
    // The tray app fills in the header right after it creates the section, so an empty one means "not yet".
    if (!m_view || Head()->magic != kMagic || Head()->version != kVersion || !Head()->trayPid)
    {
        Close();
        return false;
    }
    m_process = OpenProcess(SYNCHRONIZE, FALSE, Head()->trayPid);
    if (!m_process || !TrayAlive())
    {
        Close();
        return false;
    }
    return true;
}

void TrayLink::Close()
{
    if (m_view)
        UnmapViewOfFile(m_view);
    for (HANDLE* h : { &m_section, &m_lock, &m_process })
    {
        if (*h)
            CloseHandle(*h);
        *h = nullptr;
    }
    m_view = nullptr;
}

bool TrayLink::TrayAlive() const
{
    return m_process && WaitForSingleObject(m_process, 0) == WAIT_TIMEOUT && IsWindow(TrayWindow());
}

HWND TrayLink::TrayWindow() const
{
    return m_view ? reinterpret_cast<HWND>(static_cast<uintptr_t>(Head()->trayWindow)) : nullptr;
}

HWND TrayLink::PanelWindow() const
{
    return m_view ? reinterpret_cast<HWND>(static_cast<uintptr_t>(Head()->panelWindow)) : nullptr;
}

bool TrayLink::Lock() const
{
    DWORD r = WaitForSingleObject(m_lock, 100);
    return r == WAIT_OBJECT_0 || r == WAIT_ABANDONED;
}

void TrayLink::Unlock() const
{
    ReleaseMutex(m_lock);
}

bool TrayLink::ReadSnapshot(uint64_t& seq, Snapshot& out)
{
    if (!m_view || Head()->snapshotSeq == seq || !Lock())
        return false;
    uint32_t bytes = std::min(Head()->snapshotBytes, kMaxSnapshotBytes);
    uint64_t newSeq = Head()->snapshotSeq;
    m_scratch.assign(m_view + kSnapshotOffset, m_view + kSnapshotOffset + bytes);
    Unlock();
    seq = newSeq;
    return Deserialize(m_scratch.data(), m_scratch.size(), out);
}

bool TrayLink::ReadPreview(uint64_t& seq, std::vector<uint8_t>& bgra, uint32_t& width, uint32_t& height)
{
    if (!m_view || Head()->previewSeq == seq || !Lock())
        return false;
    uint32_t w = Head()->previewWidth, h = Head()->previewHeight;
    size_t bytes = static_cast<size_t>(w) * h * 4;
    bool ok = bytes > 0 && bytes <= kMaxPreviewBytes;
    if (ok)
        bgra.assign(m_view + kPreviewOffset, m_view + kPreviewOffset + bytes);
    seq = Head()->previewSeq;
    Unlock();
    width = w;
    height = h;
    return ok;
}

bool TrayLink::Send(HWND from, Command command, int64_t a, int64_t b, int64_t c) const
{
    HWND tray = TrayWindow();
    if (!tray)
        return false;
    CommandData data{ static_cast<uint32_t>(command), 0, a, b, c };
    COPYDATASTRUCT cds{ kCopyDataTag, sizeof(data), &data };
    DWORD_PTR result = 0;
    return SendMessageTimeoutW(tray, WM_COPYDATA, reinterpret_cast<WPARAM>(from), reinterpret_cast<LPARAM>(&cds),
        SMTO_ABORTIFHUNG, 1000, &result) && result;
}
