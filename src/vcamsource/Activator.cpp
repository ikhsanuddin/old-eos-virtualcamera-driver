#include "Activator.h"

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;

Activator::Activator()
{
    if (SUCCEEDED(MFCreateAttributes(&m_a, 8)))
        m_a->SetGUID(MFT_TRANSFORM_CLSID_Attribute, CLSID_CanonOldEosCameraSource);
}

IFACEMETHODIMP Activator::ActivateObject(REFIID riid, void** object)
{
    if (!object)
        return E_POINTER;
    *object = nullptr;
    std::lock_guard lock(m_lock);
    if (!m_source)
    {
        ComPtr<MediaSource> source = Make<MediaSource>();
        if (!source)
            return E_OUTOFMEMORY;
        RETURN_IF_FAILED(source->Initialize(m_a.Get()));
        m_source = source;
        LOG(L"Activator: media source created");
    }
    return m_source.CopyTo(riid, object);
}

IFACEMETHODIMP Activator::ShutdownObject()
{
    ComPtr<MediaSource> source;
    {
        std::lock_guard lock(m_lock);
        source.Swap(m_source);
    }
    if (source)
        source->Shutdown();
    return S_OK;
}

IFACEMETHODIMP Activator::DetachObject()
{
    std::lock_guard lock(m_lock);
    m_source.Reset();
    return S_OK;
}
