#include "WpdTransport.h"

#include <PortableDevice.h>
// MTP vendor-extension keys are not in PortableDeviceGuids.lib: instantiate them here.
#include <initguid.h>
#include <propkeydef.h>
#include <WpdMtpExtensions.h>

#include <algorithm>
#include <cwctype>
#include <memory>

using Microsoft::WRL::ComPtr;

namespace eos
{
    namespace
    {
        constexpr DWORD kReadChunk = 512 * 1024;

        std::wstring ToLower(std::wstring s)
        {
            std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
            return s;
        }

        std::wstring GetDeviceString(IPortableDeviceManager* manager, const wchar_t* id,
            HRESULT (STDMETHODCALLTYPE IPortableDeviceManager::*getter)(LPCWSTR, WCHAR*, DWORD*))
        {
            DWORD length = 0;
            if (FAILED((manager->*getter)(id, nullptr, &length)) || length == 0)
                return {};
            std::wstring value(length, L'\0');
            if (FAILED((manager->*getter)(id, value.data(), &length)))
                return {};
            value.resize(wcsnlen(value.c_str(), value.size()));
            return value;
        }

        struct CoTaskMemString
        {
            LPWSTR p = nullptr;
            ~CoTaskMemString() { CoTaskMemFree(p); }
        };
    }

    WpdTransport::~WpdTransport()
    {
        Close();
    }

    HRESULT WpdTransport::Enumerate(std::vector<WpdDeviceInfo>& devices, const wchar_t* vidFilter)
    {
        devices.clear();
        ComPtr<IPortableDeviceManager> manager;
        HRESULT hr = CoCreateInstance(CLSID_PortableDeviceManager, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&manager));
        if (FAILED(hr))
            return hr;

        manager->RefreshDeviceList();
        DWORD count = 0;
        hr = manager->GetDevices(nullptr, &count);
        if (FAILED(hr) || count == 0)
            return hr;

        std::vector<PWSTR> ids(count, nullptr);
        hr = manager->GetDevices(ids.data(), &count);
        if (FAILED(hr))
            return hr;

        const std::wstring filter = vidFilter ? ToLower(vidFilter) : std::wstring();
        for (DWORD i = 0; i < count; i++)
        {
            std::wstring id = ids[i];
            CoTaskMemFree(ids[i]);
            if (!filter.empty() && ToLower(id).find(filter) == std::wstring::npos)
                continue;

            WpdDeviceInfo info;
            info.id = id;
            info.friendlyName = GetDeviceString(manager.Get(), id.c_str(), &IPortableDeviceManager::GetDeviceFriendlyName);
            info.manufacturer = GetDeviceString(manager.Get(), id.c_str(), &IPortableDeviceManager::GetDeviceManufacturer);
            devices.push_back(std::move(info));
        }
        return S_OK;
    }

    HRESULT WpdTransport::Open(const std::wstring& deviceId)
    {
        Close();

        ComPtr<IPortableDeviceValues> client;
        HRESULT hr = CoCreateInstance(CLSID_PortableDeviceValues, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&client));
        if (FAILED(hr))
            return hr;
        client->SetStringValue(WPD_CLIENT_NAME, L"Canon Old EOS Camera Driver");
        client->SetUnsignedIntegerValue(WPD_CLIENT_MAJOR_VERSION, 1);
        client->SetUnsignedIntegerValue(WPD_CLIENT_MINOR_VERSION, 0);
        client->SetUnsignedIntegerValue(WPD_CLIENT_REVISION, 0);
        client->SetUnsignedIntegerValue(WPD_CLIENT_SECURITY_QUALITY_OF_SERVICE, SECURITY_IMPERSONATION);
        client->SetUnsignedIntegerValue(WPD_CLIENT_DESIRED_ACCESS, GENERIC_READ | GENERIC_WRITE);

        // Free-threaded variant so the device can be used from any MTA thread.
        ComPtr<IPortableDevice> device;
        hr = CoCreateInstance(CLSID_PortableDeviceFTM, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&device));
        if (FAILED(hr))
            return hr;

        hr = device->Open(deviceId.c_str(), client.Get());
        if (FAILED(hr))
            return hr;

        m_device = device;
        m_deviceId = deviceId;
        return S_OK;
    }

    void WpdTransport::Close()
    {
        if (m_device)
        {
            m_device->Close();
            m_device.Reset();
        }
        m_deviceId.clear();
    }

    HRESULT WpdTransport::CreateCommand(REFPROPERTYKEY command, ComPtr<IPortableDeviceValues>& values)
    {
        HRESULT hr = CoCreateInstance(CLSID_PortableDeviceValues, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&values));
        if (FAILED(hr))
            return hr;
        hr = values->SetGuidValue(WPD_PROPERTY_COMMON_COMMAND_CATEGORY, command.fmtid);
        if (SUCCEEDED(hr))
            hr = values->SetUnsignedIntegerValue(WPD_PROPERTY_COMMON_COMMAND_ID, command.pid);
        return hr;
    }

    HRESULT WpdTransport::SetOperation(IPortableDeviceValues* values, uint16_t op, std::initializer_list<uint32_t> params)
    {
        HRESULT hr = values->SetUnsignedIntegerValue(WPD_PROPERTY_MTP_EXT_OPERATION_CODE, op);
        if (FAILED(hr))
            return hr;

        ComPtr<IPortableDevicePropVariantCollection> collection;
        hr = CoCreateInstance(CLSID_PortableDevicePropVariantCollection, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&collection));
        if (FAILED(hr))
            return hr;

        for (uint32_t p : params)
        {
            PROPVARIANT pv;
            PropVariantInit(&pv);
            pv.vt = VT_UI4;
            pv.ulVal = p;
            hr = collection->Add(&pv);
            if (FAILED(hr))
                return hr;
        }
        return values->SetIPortableDevicePropVariantCollectionValue(WPD_PROPERTY_MTP_EXT_OPERATION_PARAMS, collection.Get());
    }

    HRESULT WpdTransport::Send(IPortableDeviceValues* values, ComPtr<IPortableDeviceValues>& results)
    {
        if (!m_device)
            return E_NOT_VALID_STATE;

        HRESULT hr = m_device->SendCommand(0, values, &results);
        if (FAILED(hr))
            return hr;

        HRESULT commandHr = S_OK;
        if (SUCCEEDED(results->GetErrorValue(WPD_PROPERTY_COMMON_HRESULT, &commandHr)) && FAILED(commandHr))
            return commandHr;
        return S_OK;
    }

    HRESULT WpdTransport::ReadResponse(IPortableDeviceValues* results, PtpResponse& response)
    {
        response = {};
        ULONG code = 0;
        HRESULT hr = results->GetUnsignedIntegerValue(WPD_PROPERTY_MTP_EXT_RESPONSE_CODE, &code);
        if (FAILED(hr))
            return hr;
        response.code = static_cast<uint16_t>(code);

        ComPtr<IPortableDevicePropVariantCollection> params;
        if (SUCCEEDED(results->GetIPortableDevicePropVariantCollectionValue(WPD_PROPERTY_MTP_EXT_RESPONSE_PARAMS, &params)) && params)
        {
            DWORD count = 0;
            params->GetCount(&count);
            for (DWORD i = 0; i < count; i++)
            {
                PROPVARIANT pv;
                PropVariantInit(&pv);
                if (SUCCEEDED(params->GetAt(i, &pv)))
                {
                    response.params.push_back(pv.vt == VT_UI4 ? pv.ulVal : 0);
                    PropVariantClear(&pv);
                }
            }
        }
        return S_OK;
    }

    HRESULT WpdTransport::EndTransfer(const wchar_t* context, PtpResponse& response)
    {
        ComPtr<IPortableDeviceValues> cmd;
        HRESULT hr = CreateCommand(WPD_COMMAND_MTP_EXT_END_DATA_TRANSFER, cmd);
        if (FAILED(hr))
            return hr;
        hr = cmd->SetStringValue(WPD_PROPERTY_MTP_EXT_TRANSFER_CONTEXT, context);
        if (FAILED(hr))
            return hr;

        ComPtr<IPortableDeviceValues> results;
        hr = Send(cmd.Get(), results);
        if (FAILED(hr))
            return hr;
        return ReadResponse(results.Get(), response);
    }

    HRESULT WpdTransport::GetSupportedVendorOps(std::vector<uint16_t>& ops)
    {
        ops.clear();
        ComPtr<IPortableDeviceValues> cmd;
        HRESULT hr = CreateCommand(WPD_COMMAND_MTP_EXT_GET_SUPPORTED_VENDOR_OPCODES, cmd);
        if (FAILED(hr))
            return hr;

        ComPtr<IPortableDeviceValues> results;
        hr = Send(cmd.Get(), results);
        if (FAILED(hr))
            return hr;

        ComPtr<IPortableDevicePropVariantCollection> codes;
        hr = results->GetIPortableDevicePropVariantCollectionValue(WPD_PROPERTY_MTP_EXT_VENDOR_OPERATION_CODES, &codes);
        if (FAILED(hr) || !codes)
            return hr;

        DWORD count = 0;
        codes->GetCount(&count);
        for (DWORD i = 0; i < count; i++)
        {
            PROPVARIANT pv;
            PropVariantInit(&pv);
            if (SUCCEEDED(codes->GetAt(i, &pv)))
            {
                if (pv.vt == VT_UI4)
                    ops.push_back(static_cast<uint16_t>(pv.ulVal));
                PropVariantClear(&pv);
            }
        }
        return S_OK;
    }

    HRESULT WpdTransport::Execute(uint16_t op, std::initializer_list<uint32_t> params, PtpResponse& response)
    {
        ComPtr<IPortableDeviceValues> cmd;
        HRESULT hr = CreateCommand(WPD_COMMAND_MTP_EXT_EXECUTE_COMMAND_WITHOUT_DATA_PHASE, cmd);
        if (SUCCEEDED(hr))
            hr = SetOperation(cmd.Get(), op, params);
        if (FAILED(hr))
            return hr;

        ComPtr<IPortableDeviceValues> results;
        hr = Send(cmd.Get(), results);
        if (FAILED(hr))
            return hr;
        return ReadResponse(results.Get(), response);
    }

    HRESULT WpdTransport::ExecuteRead(uint16_t op, std::initializer_list<uint32_t> params, std::vector<uint8_t>& data, PtpResponse& response)
    {
        data.clear();
        ComPtr<IPortableDeviceValues> cmd;
        HRESULT hr = CreateCommand(WPD_COMMAND_MTP_EXT_EXECUTE_COMMAND_WITH_DATA_TO_READ, cmd);
        if (SUCCEEDED(hr))
            hr = SetOperation(cmd.Get(), op, params);
        if (FAILED(hr))
            return hr;

        ComPtr<IPortableDeviceValues> results;
        hr = Send(cmd.Get(), results);
        if (FAILED(hr))
            return hr;

        CoTaskMemString context;
        hr = results->GetStringValue(WPD_PROPERTY_MTP_EXT_TRANSFER_CONTEXT, &context.p);
        if (FAILED(hr))
        {
            // Some failures (e.g. the device answered with an error response before the data phase)
            // come back without a context; report the PTP response if there is one.
            HRESULT rhr = ReadResponse(results.Get(), response);
            return SUCCEEDED(rhr) ? S_OK : hr;
        }

        ULONGLONG total = 0;
        results->GetUnsignedLargeIntegerValue(WPD_PROPERTY_MTP_EXT_TRANSFER_TOTAL_DATA_SIZE, &total);
        if (total > 64ull * 1024 * 1024)
            total = 0; // implausible; fall back to reading until short read

        data.reserve(static_cast<size_t>(total));
        std::unique_ptr<BYTE[]> buffer(new BYTE[kReadChunk]);
        HRESULT readHr = S_OK;
        for (;;)
        {
            if (total && data.size() >= total)
                break;
            DWORD toRead = kReadChunk;
            if (total)
                toRead = static_cast<DWORD>(std::min<ULONGLONG>(kReadChunk, total - data.size()));

            ComPtr<IPortableDeviceValues> readCmd;
            readHr = CreateCommand(WPD_COMMAND_MTP_EXT_READ_DATA, readCmd);
            if (SUCCEEDED(readHr))
                readHr = readCmd->SetStringValue(WPD_PROPERTY_MTP_EXT_TRANSFER_CONTEXT, context.p);
            if (SUCCEEDED(readHr))
                readHr = readCmd->SetUnsignedIntegerValue(WPD_PROPERTY_MTP_EXT_TRANSFER_NUM_BYTES_TO_READ, toRead);
            if (SUCCEEDED(readHr))
                readHr = readCmd->SetBufferValue(WPD_PROPERTY_MTP_EXT_TRANSFER_DATA, buffer.get(), toRead);
            if (FAILED(readHr))
                break;

            ComPtr<IPortableDeviceValues> readResults;
            readHr = Send(readCmd.Get(), readResults);
            if (FAILED(readHr))
                break;

            ULONG read = 0;
            readResults->GetUnsignedIntegerValue(WPD_PROPERTY_MTP_EXT_TRANSFER_NUM_BYTES_READ, &read);
            BYTE* out = nullptr;
            DWORD outSize = 0;
            if (read && SUCCEEDED(readResults->GetBufferValue(WPD_PROPERTY_MTP_EXT_TRANSFER_DATA, &out, &outSize)) && out)
            {
                data.insert(data.end(), out, out + std::min<DWORD>(read, outSize));
                CoTaskMemFree(out);
            }
            if (read == 0 || (!total && read < toRead))
                break;
        }

        HRESULT endHr = EndTransfer(context.p, response);
        return FAILED(readHr) ? readHr : endHr;
    }

    HRESULT WpdTransport::ExecuteWrite(uint16_t op, std::initializer_list<uint32_t> params, const std::vector<uint8_t>& data, PtpResponse& response)
    {
        ComPtr<IPortableDeviceValues> cmd;
        HRESULT hr = CreateCommand(WPD_COMMAND_MTP_EXT_EXECUTE_COMMAND_WITH_DATA_TO_WRITE, cmd);
        if (SUCCEEDED(hr))
            hr = SetOperation(cmd.Get(), op, params);
        if (SUCCEEDED(hr))
            hr = cmd->SetUnsignedLargeIntegerValue(WPD_PROPERTY_MTP_EXT_TRANSFER_TOTAL_DATA_SIZE, data.size());
        if (FAILED(hr))
            return hr;

        ComPtr<IPortableDeviceValues> results;
        hr = Send(cmd.Get(), results);
        if (FAILED(hr))
            return hr;

        CoTaskMemString context;
        hr = results->GetStringValue(WPD_PROPERTY_MTP_EXT_TRANSFER_CONTEXT, &context.p);
        if (FAILED(hr))
        {
            HRESULT rhr = ReadResponse(results.Get(), response);
            return SUCCEEDED(rhr) ? S_OK : hr;
        }

        HRESULT writeHr = S_OK;
        if (!data.empty())
        {
            ComPtr<IPortableDeviceValues> writeCmd;
            writeHr = CreateCommand(WPD_COMMAND_MTP_EXT_WRITE_DATA, writeCmd);
            if (SUCCEEDED(writeHr))
                writeHr = writeCmd->SetStringValue(WPD_PROPERTY_MTP_EXT_TRANSFER_CONTEXT, context.p);
            if (SUCCEEDED(writeHr))
                writeHr = writeCmd->SetUnsignedIntegerValue(WPD_PROPERTY_MTP_EXT_TRANSFER_NUM_BYTES_TO_WRITE, static_cast<ULONG>(data.size()));
            if (SUCCEEDED(writeHr))
                writeHr = writeCmd->SetBufferValue(WPD_PROPERTY_MTP_EXT_TRANSFER_DATA, const_cast<BYTE*>(data.data()), static_cast<DWORD>(data.size()));
            if (SUCCEEDED(writeHr))
            {
                ComPtr<IPortableDeviceValues> writeResults;
                writeHr = Send(writeCmd.Get(), writeResults);
            }
        }

        HRESULT endHr = EndTransfer(context.p, response);
        return FAILED(writeHr) ? writeHr : endHr;
    }
}
