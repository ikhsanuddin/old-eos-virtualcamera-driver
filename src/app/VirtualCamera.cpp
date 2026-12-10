#include "VirtualCamera.h"
#include "../common/Ids.h"
#include "../common/Log.h"
#include <vector>

HRESULT VirtualCamera::Create(const std::wstring& friendlyName)
{
    Remove();
    // The primary source CLSID first, then its aliases: a device ID still held open by some client
    // (after an earlier removal was vetoed) cannot be created again until that client lets go.
    // The source that worked last time goes first: the device ID (and with it what apps such as Windows Camera
    // remember as "the last camera") depends on it, so it should stay the same across restarts.
    std::vector<const wchar_t*> ids{ kSourceClsidString };
    for (const wchar_t* alias : kSourceClsidAliases)
        ids.push_back(alias);
    DWORD preferred = 0, size = sizeof(preferred);
    if (RegGetValueW(HKEY_CURRENT_USER, kAppRegKey, L"VirtualCameraSource", RRF_RT_REG_DWORD, nullptr, &preferred, &size) != ERROR_SUCCESS ||
        preferred >= ids.size())
        preferred = 0;
    std::vector<size_t> order{ preferred };
    for (size_t i = 0; i < ids.size(); i++)
        if (i != preferred)
            order.push_back(i);
    HRESULT hr = E_FAIL;
    for (size_t i : order)
    {
        Microsoft::WRL::ComPtr<IMFVirtualCamera> camera;
        hr = MFCreateVirtualCamera(MFVirtualCameraType_SoftwareCameraSource, MFVirtualCameraLifetime_Session,
            MFVirtualCameraAccess_CurrentUser, friendlyName.c_str(), ids[i], nullptr, 0, &camera);
        if (FAILED(hr))
        {
            LOG(L"VirtualCamera: MFCreateVirtualCamera(%ls) failed 0x%08X", ids[i], hr);
            continue;
        }
        hr = camera->Start(nullptr);
        if (FAILED(hr))
        {
            LOG(L"VirtualCamera: Start with source %zu failed 0x%08X", i, hr);
            camera->Shutdown();
            continue;
        }
        m_camera = camera;
        LOG(L"VirtualCamera: '%ls' is available (source %zu)", friendlyName.c_str(), i);
        if (i != preferred)
        {
            DWORD value = static_cast<DWORD>(i);
            RegSetKeyValueW(HKEY_CURRENT_USER, kAppRegKey, L"VirtualCameraSource", REG_DWORD, &value, sizeof(value));
        }
        return S_OK;
    }
    return hr;
}

void VirtualCamera::Remove()
{
    if (!m_camera)
        return;
    HRESULT hr = m_camera->Remove();
    m_camera->Shutdown();
    m_camera.Reset();
    LOG(L"VirtualCamera: removed (0x%08X)", hr);
}
