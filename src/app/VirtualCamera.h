// Owns the Windows 11 virtual camera (MFCreateVirtualCamera, session lifetime, current user).
#pragma once
#include <windows.h>
#include <mfvirtualcamera.h>
#include <wrl/client.h>
#include <string>

class VirtualCamera
{
public:
    ~VirtualCamera() { Remove(); }
    HRESULT Create(const std::wstring& friendlyName);
    void Remove();
    bool Exists() const { return m_camera != nullptr; }

private:
    Microsoft::WRL::ComPtr<IMFVirtualCamera> m_camera;
};
