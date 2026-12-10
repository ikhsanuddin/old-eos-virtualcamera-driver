// Maps Windows camera-control KS properties onto the app's controls through the shared channel:
//  - PROPSETID_VIDCAP_CAMERACONTROL / PROPSETID_VIDCAP_VIDEOPROCAMP (legacy, DirectShow-era controls)
//  - KSPROPERTYSETID_ExtendedCameraControl (WinRT ExposureControl, IsoSpeedControl, FocusControl, ...)
#pragma once
#include "Common.h"

HRESULT HandleKsProperty(PKSPROPERTY property, ULONG propertyLength, LPVOID data, ULONG dataLength, ULONG* bytesReturned);

bool IsExtendedControlSet(const GUID& set);
HRESULT HandleExtendedProperty(PKSPROPERTY property, ULONG propertyLength, LPVOID data, ULONG dataLength, ULONG* bytesReturned);
HRESULT HandleKsEvent(PKSEVENT event, ULONG eventLength, LPVOID data, ULONG dataLength, ULONG* bytesReturned);
