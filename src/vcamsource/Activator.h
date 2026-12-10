#pragma once
#include "Common.h"
#include "MediaSource.h"
#include <mutex>

// COM entry point Frame Server creates (CLSID passed to MFCreateVirtualCamera).
class __declspec(uuid("316485B9-EB6B-461C-A377-E4FF2971FB70")) Activator : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
    Microsoft::WRL::ChainInterfaces<IMFActivate, IMFAttributes>>
{
public:
    Activator();

    // IMFActivate
    IFACEMETHODIMP ActivateObject(REFIID riid, void** object) override;
    IFACEMETHODIMP ShutdownObject() override;
    IFACEMETHODIMP DetachObject() override;

    // IMFAttributes (forwarded)
    IFACEMETHODIMP GetItem(REFGUID key, PROPVARIANT* value) override { return !m_a ? E_OUTOFMEMORY : m_a->GetItem(key, value); }
    IFACEMETHODIMP GetItemType(REFGUID key, MF_ATTRIBUTE_TYPE* type) override { return !m_a ? E_OUTOFMEMORY : m_a->GetItemType(key, type); }
    IFACEMETHODIMP CompareItem(REFGUID key, REFPROPVARIANT value, BOOL* result) override { return !m_a ? E_OUTOFMEMORY : m_a->CompareItem(key, value, result); }
    IFACEMETHODIMP Compare(IMFAttributes* theirs, MF_ATTRIBUTES_MATCH_TYPE type, BOOL* result) override { return !m_a ? E_OUTOFMEMORY : m_a->Compare(theirs, type, result); }
    IFACEMETHODIMP GetUINT32(REFGUID key, UINT32* value) override { return !m_a ? E_OUTOFMEMORY : m_a->GetUINT32(key, value); }
    IFACEMETHODIMP GetUINT64(REFGUID key, UINT64* value) override { return !m_a ? E_OUTOFMEMORY : m_a->GetUINT64(key, value); }
    IFACEMETHODIMP GetDouble(REFGUID key, double* value) override { return !m_a ? E_OUTOFMEMORY : m_a->GetDouble(key, value); }
    IFACEMETHODIMP GetGUID(REFGUID key, GUID* value) override { return !m_a ? E_OUTOFMEMORY : m_a->GetGUID(key, value); }
    IFACEMETHODIMP GetStringLength(REFGUID key, UINT32* length) override { return !m_a ? E_OUTOFMEMORY : m_a->GetStringLength(key, length); }
    IFACEMETHODIMP GetString(REFGUID key, LPWSTR value, UINT32 size, UINT32* length) override { return !m_a ? E_OUTOFMEMORY : m_a->GetString(key, value, size, length); }
    IFACEMETHODIMP GetAllocatedString(REFGUID key, LPWSTR* value, UINT32* length) override { return !m_a ? E_OUTOFMEMORY : m_a->GetAllocatedString(key, value, length); }
    IFACEMETHODIMP GetBlobSize(REFGUID key, UINT32* size) override { return !m_a ? E_OUTOFMEMORY : m_a->GetBlobSize(key, size); }
    IFACEMETHODIMP GetBlob(REFGUID key, UINT8* buffer, UINT32 size, UINT32* blobSize) override { return !m_a ? E_OUTOFMEMORY : m_a->GetBlob(key, buffer, size, blobSize); }
    IFACEMETHODIMP GetAllocatedBlob(REFGUID key, UINT8** buffer, UINT32* size) override { return !m_a ? E_OUTOFMEMORY : m_a->GetAllocatedBlob(key, buffer, size); }
    IFACEMETHODIMP GetUnknown(REFGUID key, REFIID riid, LPVOID* object) override { return !m_a ? E_OUTOFMEMORY : m_a->GetUnknown(key, riid, object); }
    IFACEMETHODIMP SetItem(REFGUID key, REFPROPVARIANT value) override { return !m_a ? E_OUTOFMEMORY : m_a->SetItem(key, value); }
    IFACEMETHODIMP DeleteItem(REFGUID key) override { return !m_a ? E_OUTOFMEMORY : m_a->DeleteItem(key); }
    IFACEMETHODIMP DeleteAllItems() override { return !m_a ? E_OUTOFMEMORY : m_a->DeleteAllItems(); }
    IFACEMETHODIMP SetUINT32(REFGUID key, UINT32 value) override { return !m_a ? E_OUTOFMEMORY : m_a->SetUINT32(key, value); }
    IFACEMETHODIMP SetUINT64(REFGUID key, UINT64 value) override { return !m_a ? E_OUTOFMEMORY : m_a->SetUINT64(key, value); }
    IFACEMETHODIMP SetDouble(REFGUID key, double value) override { return !m_a ? E_OUTOFMEMORY : m_a->SetDouble(key, value); }
    IFACEMETHODIMP SetGUID(REFGUID key, REFGUID value) override { return !m_a ? E_OUTOFMEMORY : m_a->SetGUID(key, value); }
    IFACEMETHODIMP SetString(REFGUID key, LPCWSTR value) override { return !m_a ? E_OUTOFMEMORY : m_a->SetString(key, value); }
    IFACEMETHODIMP SetBlob(REFGUID key, const UINT8* buffer, UINT32 size) override { return !m_a ? E_OUTOFMEMORY : m_a->SetBlob(key, buffer, size); }
    IFACEMETHODIMP SetUnknown(REFGUID key, IUnknown* value) override { return !m_a ? E_OUTOFMEMORY : m_a->SetUnknown(key, value); }
    IFACEMETHODIMP LockStore() override { return !m_a ? E_OUTOFMEMORY : m_a->LockStore(); }
    IFACEMETHODIMP UnlockStore() override { return !m_a ? E_OUTOFMEMORY : m_a->UnlockStore(); }
    IFACEMETHODIMP GetCount(UINT32* count) override { return !m_a ? E_OUTOFMEMORY : m_a->GetCount(count); }
    IFACEMETHODIMP GetItemByIndex(UINT32 index, GUID* key, PROPVARIANT* value) override { return !m_a ? E_OUTOFMEMORY : m_a->GetItemByIndex(index, key, value); }
    IFACEMETHODIMP CopyAllItems(IMFAttributes* dest) override { return !m_a ? E_OUTOFMEMORY : m_a->CopyAllItems(dest); }

private:
    Microsoft::WRL::ComPtr<IMFAttributes> m_a;
    Microsoft::WRL::ComPtr<MediaSource> m_source;
    std::mutex m_lock;
};
