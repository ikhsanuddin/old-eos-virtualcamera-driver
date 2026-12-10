#include "SharedChannel.h"
#include <sddl.h>
#include <algorithm>

SharedChannel& SharedChannel::Instance()
{
    static SharedChannel s;
    return s;
}

bool SharedChannel::Open()
{
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(ipc::kSddl, SDDL_REVISION_1, &sd, nullptr))
    {
        LOG(L"SharedChannel: SDDL conversion failed %lu", GetLastError());
        sd = nullptr;
    }
    SECURITY_ATTRIBUTES sa{ sizeof(sa), sd, FALSE };

    HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, sd ? &sa : nullptr, PAGE_READWRITE, 0, ipc::kSharedSize, ipc::kSectionName);
    DWORD createError = GetLastError();
    if (!section)
        section = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, ipc::kSectionName);
    if (!section)
    {
        LOG(L"SharedChannel: cannot create (%lu) or open (%lu) the section", createError, GetLastError());
        LocalFree(sd);
        return false;
    }

    void* view = MapViewOfFile(section, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, ipc::kSharedSize);
    if (!view)
    {
        LOG(L"SharedChannel: MapViewOfFile failed %lu", GetLastError());
        CloseHandle(section);
        LocalFree(sd);
        return false;
    }

    HANDLE ev = CreateEventW(sd ? &sa : nullptr, FALSE, FALSE, ipc::kCommandEventName);
    if (!ev)
        ev = OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, ipc::kCommandEventName);
    LocalFree(sd);

    auto* shared = static_cast<ipc::Shared*>(view);
    auto* magic = reinterpret_cast<volatile LONG*>(&shared->magic);
    if (InterlockedCompareExchange(magic, 0, 0) == 0)
    {
        shared->version = ipc::kVersion;
        shared->size = ipc::kSharedSize;
        shared->latestSlot = -1;
        shared->readingSlot = -1;
        for (uint32_t i = 0; i < ipc::kControlCount; i++)
        {
            shared->controls[i] = ipc::DefaultControl(static_cast<ipc::Control>(i));
            shared->controls[i].available = 0;
        }
        MemoryBarrier();
        InterlockedCompareExchange(magic, static_cast<LONG>(ipc::kMagic), 0);
    }
    else if (shared->magic != ipc::kMagic || shared->version != ipc::kVersion || shared->size != ipc::kSharedSize)
    {
        LOG(L"SharedChannel: layout mismatch (magic %08X version %u size %u, expected size %u)", shared->magic, shared->version,
            shared->size, ipc::kSharedSize);
        UnmapViewOfFile(view);
        CloseHandle(section);
        if (ev)
            CloseHandle(ev);
        return false;
    }

    m_section = section;
    m_commandEvent = ev;
    m_shared = shared;
    LOG(L"SharedChannel: mapped (%ls, %u bytes)", createError == ERROR_ALREADY_EXISTS ? L"existing" : L"created", ipc::kSharedSize);
    return true;
}

ipc::Shared* SharedChannel::Get()
{
    AcquireSRWLockShared(&m_lock);
    ipc::Shared* s = m_shared;
    ReleaseSRWLockShared(&m_lock);
    if (s)
        return s;

    AcquireSRWLockExclusive(&m_lock);
    ULONGLONG now = GetTickCount64();
    if (!m_shared && (m_lastAttempt == 0 || now - m_lastAttempt > 1000))
    {
        m_lastAttempt = now;
        Open();
    }
    s = m_shared;
    ReleaseSRWLockExclusive(&m_lock);
    return s;
}

bool SharedChannel::AppAlive()
{
    ipc::Shared* s = Get();
    if (!s || s->appPid == 0)
        return false;
    ULONGLONG beat = static_cast<ULONGLONG>(s->appHeartbeat);
    ULONGLONG now = GetTickCount64();
    return now >= beat ? now - beat < 3000 : true;
}

ipc::CameraState SharedChannel::State()
{
    ipc::Shared* s = Get();
    if (!s || !AppAlive())
        return ipc::CameraState::NoApp;
    return static_cast<ipc::CameraState>(s->cameraState);
}

bool SharedChannel::CopyFrame(LONG64& seq, std::vector<uint8_t>& nv12, uint32_t& width, uint32_t& height)
{
    ipc::Shared* s = Get();
    if (!s || State() != ipc::CameraState::Streaming)
        return false;
    LONG64 latest = s->frameSeq;
    if (latest == seq)
        return false;
    LONG slot = s->latestSlot;
    if (slot < 0 || slot >= static_cast<LONG>(ipc::kSlots))
        return false;

    InterlockedExchange(&s->readingSlot, slot);
    MemoryBarrier();
    const ipc::FrameSlot& fs = s->slots[slot];
    LONG64 s1 = fs.seq;
    bool ok = false;
    if ((s1 & 1) == 0)
    {
        MemoryBarrier();
        uint32_t w = fs.width, h = fs.height, bytes = fs.bytes;
        if (w >= 2 && h >= 2 && w <= ipc::kMaxWidth && h <= ipc::kMaxHeight && (w & 1) == 0 && (h & 1) == 0 && bytes == w * h * 3 / 2)
        {
            nv12.resize(bytes);
            memcpy(nv12.data(), s->frames[slot], bytes);
            MemoryBarrier();
            if (fs.seq == s1)
            {
                width = w;
                height = h;
                ok = true;
            }
        }
    }
    InterlockedExchange(&s->readingSlot, -1);
    if (ok)
        seq = latest;
    return ok;
}

void SharedChannel::StreamStarted(uint32_t width, uint32_t height, uint32_t fps)
{
    ipc::Shared* s = Get();
    if (!s)
        return;
    InterlockedExchange(&s->requestedWidth, static_cast<LONG>(width));
    InterlockedExchange(&s->requestedHeight, static_cast<LONG>(height));
    InterlockedExchange(&s->requestedFps, static_cast<LONG>(fps));
    InterlockedIncrement(&s->streaming);
    Heartbeat();
    if (m_commandEvent)
        SetEvent(m_commandEvent);
}

void SharedChannel::StreamStopped()
{
    ipc::Shared* s = Get();
    if (!s)
        return;
    if (InterlockedDecrement(&s->streaming) < 0)
        InterlockedExchange(&s->streaming, 0);
    if (m_commandEvent)
        SetEvent(m_commandEvent);
}

void SharedChannel::Heartbeat()
{
    ipc::Shared* s = Get();
    if (!s)
        return;
    InterlockedExchange64(&s->sourceHeartbeat, static_cast<LONG64>(GetTickCount64()));
    InterlockedExchange(&s->sourcePid, static_cast<LONG>(GetCurrentProcessId()));
}

void SharedChannel::PushCommand(ipc::CommandType type, ipc::Control control, LONG value, LONG flags)
{
    ipc::Shared* s = Get();
    if (!s)
        return;
    LONG index = InterlockedIncrement(&s->commandWrite) - 1;
    ipc::Command& cmd = s->commands[static_cast<ULONG>(index) % ipc::kCommandSlots];
    InterlockedExchange(&cmd.seq, 0);
    cmd.type = static_cast<uint32_t>(type);
    cmd.control = static_cast<uint32_t>(control);
    cmd.value = value;
    cmd.flags = flags;
    MemoryBarrier();
    InterlockedExchange(&cmd.seq, index + 1);
    if (m_commandEvent)
        SetEvent(m_commandEvent);
}

ipc::ControlState SharedChannel::GetControl(ipc::Control c)
{
    ipc::Shared* s = Get();
    uint32_t i = static_cast<uint32_t>(c);
    if (s && i < ipc::kControlCount && AppAlive())
    {
        ipc::ControlState st = s->controls[i];
        if (st.max > st.min && st.step > 0)
            return st;
    }
    return ipc::DefaultControl(c);
}

LONG SharedChannel::RequestPhoto()
{
    ipc::Shared* s = Get();
    if (!s || !AppAlive())
        return 0;
    static volatile LONG counter = 0;
    LONG id = (static_cast<LONG>(GetTickCount64() & 0x3FFF) << 16) | (InterlockedIncrement(&counter) & 0xFFFF);
    if (id == 0)
        id = 1;
    PushCommand(ipc::CommandType::CapturePhoto, ipc::Control::Count, id, 0);
    return id;
}

bool SharedChannel::FetchPhoto(LONG id, std::vector<uint8_t>& jpeg, HRESULT& result)
{
    ipc::Shared* s = Get();
    if (!s || InterlockedCompareExchange(&s->photoDone, 0, 0) != id)
        return false;
    MemoryBarrier();
    uint32_t bytes = std::min<uint32_t>(s->photoBytes, ipc::kMaxPhotoBytes);
    jpeg.assign(s->photo, s->photo + bytes);
    result = s->photoResult;
    return true;
}

void SharedChannel::UpdateControl(ipc::Control c, LONG value, LONG flags)
{
    ipc::Shared* s = Get();
    uint32_t i = static_cast<uint32_t>(c);
    if (!s || i >= ipc::kControlCount)
        return;
    InterlockedExchange(&s->controls[i].value, value);
    InterlockedExchange(&s->controls[i].flags, flags);
}
