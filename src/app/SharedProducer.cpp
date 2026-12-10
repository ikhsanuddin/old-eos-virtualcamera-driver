#include "SharedProducer.h"
#include "../common/Log.h"
#include <sddl.h>
#include <cstring>
#include <algorithm>

SharedProducer::~SharedProducer()
{
    Detach();
    if (m_shared)
        UnmapViewOfFile(m_shared);
    if (m_section)
        CloseHandle(m_section);
    if (m_commandEvent)
        CloseHandle(m_commandEvent);
}

bool SharedProducer::TryOpen()
{
    if (m_shared)
        return true;
    ULONGLONG now = GetTickCount64();
    if (m_lastAttempt && now - m_lastAttempt < 500)
        return false;
    m_lastAttempt = now;

    bool created = false;
    HANDLE section = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, ipc::kSectionName);
    PSECURITY_DESCRIPTOR sd = nullptr;
    ConvertStringSecurityDescriptorToSecurityDescriptorW(ipc::kSddl, SDDL_REVISION_1, &sd, nullptr);
    SECURITY_ATTRIBUTES sa{ sizeof(sa), sd, FALSE };
    if (!section)
    {
        // Works only with SeCreateGlobalPrivilege (elevated); otherwise wait for the media source to create it.
        section = CreateFileMappingW(INVALID_HANDLE_VALUE, sd ? &sa : nullptr, PAGE_READWRITE, 0, ipc::kSharedSize, ipc::kSectionName);
        created = section && GetLastError() != ERROR_ALREADY_EXISTS;
    }
    if (!section)
    {
        LocalFree(sd);
        return false;
    }
    void* view = MapViewOfFile(section, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, ipc::kSharedSize);
    if (!view)
    {
        LOG(L"Shared: MapViewOfFile failed %lu", GetLastError());
        CloseHandle(section);
        LocalFree(sd);
        return false;
    }
    auto* shared = static_cast<ipc::Shared*>(view);
    auto* magic = reinterpret_cast<volatile LONG*>(&shared->magic);
    if (InterlockedCompareExchange(magic, 0, 0) == 0)
    {
        shared->version = ipc::kVersion;
        shared->size = ipc::kSharedSize;
        shared->latestSlot = -1;
        shared->readingSlot = -1;
        for (uint32_t i = 0; i < ipc::kControlCount; i++)
            shared->controls[i] = ipc::DefaultControl(static_cast<ipc::Control>(i));
        MemoryBarrier();
        InterlockedCompareExchange(magic, static_cast<LONG>(ipc::kMagic), 0);
    }
    if (shared->magic != ipc::kMagic || shared->version != ipc::kVersion || shared->size != ipc::kSharedSize)
    {
        LOG(L"Shared: layout mismatch (size %u, expected %u) - restart the FrameServer service", shared->size, ipc::kSharedSize);
        UnmapViewOfFile(view);
        CloseHandle(section);
        LocalFree(sd);
        return false;
    }

    HANDLE ev = OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, ipc::kCommandEventName);
    if (!ev)
        ev = CreateEventW(sd ? &sa : nullptr, FALSE, FALSE, ipc::kCommandEventName);
    LocalFree(sd);

    m_section = section;
    m_shared = shared;
    m_commandEvent = ev;
    m_commandRead = shared->commandWrite; // ignore commands queued before we attached
    InterlockedExchange(&shared->commandRead, m_commandRead);
    InterlockedExchange(&shared->appPid, static_cast<LONG>(GetCurrentProcessId()));
    Heartbeat();
    LOG(L"Shared: %ls section (%u bytes), command event %ls", created ? L"created" : L"opened", ipc::kSharedSize, ev ? L"ok" : L"missing");
    return true;
}

void SharedProducer::Heartbeat()
{
    if (!m_shared)
        return;
    InterlockedExchange(&m_shared->appPid, static_cast<LONG>(GetCurrentProcessId()));
    InterlockedExchange64(&m_shared->appHeartbeat, static_cast<LONG64>(GetTickCount64()));
}

void SharedProducer::SetState(ipc::CameraState state, const std::wstring& name, const std::wstring& status)
{
    if (!m_shared)
        return;
    wcsncpy_s(m_shared->cameraName, name.c_str(), _TRUNCATE);
    wcsncpy_s(m_shared->statusText, status.c_str(), _TRUNCATE);
    InterlockedExchange(&m_shared->cameraState, static_cast<LONG>(state));
    InterlockedIncrement(&m_shared->statusSerial);
}

bool SharedProducer::Demand(ULONGLONG staleMs) const
{
    if (!m_shared || m_shared->streaming <= 0)
        return false;
    ULONGLONG beat = static_cast<ULONGLONG>(m_shared->sourceHeartbeat);
    ULONGLONG now = GetTickCount64();
    return now < beat || now - beat < staleMs;
}

void SharedProducer::RequestedSize(uint32_t& width, uint32_t& height) const
{
    width = 1280;
    height = 720;
    if (!m_shared)
        return;
    LONG w = m_shared->requestedWidth, h = m_shared->requestedHeight;
    if (w >= 160 && h >= 120 && w <= static_cast<LONG>(ipc::kMaxWidth) && h <= static_cast<LONG>(ipc::kMaxHeight) && (w % 2) == 0 && (h % 2) == 0)
    {
        width = static_cast<uint32_t>(w);
        height = static_cast<uint32_t>(h);
    }
}

void SharedProducer::Publish(const uint8_t* nv12, uint32_t width, uint32_t height)
{
    if (!m_shared)
        return;
    uint32_t bytes = width * height * 3 / 2;
    if (bytes > ipc::kMaxFrameBytes)
        return;
    LONG latest = m_shared->latestSlot;
    LONG reading = m_shared->readingSlot;
    LONG slot = 0;
    for (LONG i = 0; i < static_cast<LONG>(ipc::kSlots); i++)
    {
        if (i != latest && i != reading)
        {
            slot = i;
            break;
        }
    }
    ipc::FrameSlot& fs = m_shared->slots[slot];
    InterlockedIncrement64(&fs.seq); // odd: writing
    fs.width = width;
    fs.height = height;
    fs.stride = width;
    fs.bytes = bytes;
    LARGE_INTEGER qpc;
    QueryPerformanceCounter(&qpc);
    fs.qpc = qpc.QuadPart;
    memcpy(m_shared->frames[slot], nv12, bytes);
    MemoryBarrier();
    InterlockedIncrement64(&fs.seq); // even: complete
    InterlockedExchange(&m_shared->latestSlot, slot);
    InterlockedIncrement64(&m_shared->frameSeq);
}

void SharedProducer::PublishPhoto(LONG id, const std::vector<uint8_t>& jpeg, HRESULT result)
{
    if (!m_shared)
        return;
    uint32_t bytes = static_cast<uint32_t>(std::min<size_t>(jpeg.size(), ipc::kMaxPhotoBytes));
    if (bytes)
        memcpy(m_shared->photo, jpeg.data(), bytes);
    m_shared->photoBytes = bytes;
    m_shared->photoResult = result;
    MemoryBarrier();
    InterlockedExchange(&m_shared->photoDone, id);
}

bool SharedProducer::NextCommand(ipc::Command& command)
{
    if (!m_shared)
        return false;
    LONG write = m_shared->commandWrite;
    if (write - m_commandRead > static_cast<LONG>(ipc::kCommandSlots))
        m_commandRead = write - static_cast<LONG>(ipc::kCommandSlots); // overrun: drop the oldest
    if (m_commandRead >= write)
        return false;
    const ipc::Command& c = m_shared->commands[static_cast<ULONG>(m_commandRead) % ipc::kCommandSlots];
    if (c.seq != m_commandRead + 1)
        return false; // slot not finished yet
    MemoryBarrier();
    command = c;
    m_commandRead++;
    InterlockedExchange(&m_shared->commandRead, m_commandRead);
    return true;
}

void SharedProducer::SetControl(ipc::Control c, const ipc::ControlState& state)
{
    uint32_t i = static_cast<uint32_t>(c);
    if (!m_shared || i >= ipc::kControlCount)
        return;
    m_shared->controls[i] = state;
    InterlockedIncrement(&m_shared->controlsSerial);
}

void SharedProducer::Detach()
{
    if (!m_shared)
        return;
    InterlockedExchange(&m_shared->cameraState, static_cast<LONG>(ipc::CameraState::NoApp));
    InterlockedExchange(&m_shared->appPid, 0);
    InterlockedExchange64(&m_shared->appHeartbeat, 0);
}
