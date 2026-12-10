#pragma once

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mfobjects.h>
#include <mfvirtualcamera.h>
#include <ks.h>
#include <ksmedia.h>
#include <ksproxy.h>
#include <wrl/client.h>
#include <wrl/implements.h>
#include <wrl/module.h>

#include "../common/Ipc.h"
#include "../common/Log.h"

#define RETURN_IF_FAILED(expr)                 \
    do                                         \
    {                                          \
        HRESULT hr_ = (expr);                  \
        if (FAILED(hr_))                       \
        {                                      \
            LOG(L"%hs(%d): 0x%08X", __FUNCTION__, __LINE__, hr_); \
            return hr_;                        \
        }                                      \
    } while (0)

// {316485B9-EB6B-461C-A377-E4FF2971FB70}
inline constexpr GUID CLSID_CanonOldEosCameraSource = { 0x316485b9, 0xeb6b, 0x461c, { 0xa3, 0x77, 0xe4, 0xff, 0x29, 0x71, 0xfb, 0x70 } };
inline constexpr wchar_t kClsidString[] = L"{316485B9-EB6B-461C-A377-E4FF2971FB70}";
inline constexpr const wchar_t* kClsidAliasStrings[] = { L"{9EEBC4EB-9BF8-416D-951F-11A6BA8C619F}", L"{89B2AADD-FAC5-4050-BED1-7C3CD1D05CF7}", L"{9096A3BA-6F0A-44D2-989D-A8DE865657DC}" };

// Video formats offered by the virtual camera, first = default.
struct VideoFormat
{
    GUID subtype;
    UINT32 width;
    UINT32 height;
};

inline constexpr UINT32 kFps = 30;
