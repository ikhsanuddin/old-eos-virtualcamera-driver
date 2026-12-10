#include "Activator.h"
#include <string>

using namespace Microsoft::WRL;

CoCreatableClass(Activator);

static HMODULE g_module = nullptr;

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        g_module = module;
        DisableThreadLibraryCalls(module);
        logging::Init(L"source");
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, LPVOID* object)
{
    CLSID target = clsid;
    wchar_t text[40] = {};
    StringFromGUID2(clsid, text, 40);
    for (const wchar_t* alias : kClsidAliasStrings)
        if (_wcsicmp(alias, text) == 0)
            target = CLSID_CanonOldEosCameraSource;
    HRESULT hr = Module<InProc>::GetModule().GetClassObject(target, riid, object);
    LOG(L"DllGetClassObject: 0x%08X", hr);
    return hr;
}

STDAPI DllCanUnloadNow()
{
    return Module<InProc>::GetModule().Terminate() ? S_OK : S_FALSE;
}

static LSTATUS SetValue(HKEY root, const std::wstring& subkey, const wchar_t* name, const std::wstring& value)
{
    HKEY key = nullptr;
    LSTATUS st = RegCreateKeyExW(root, subkey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr);
    if (st != ERROR_SUCCESS)
        return st;
    st = RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
        static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return st;
}

STDAPI DllRegisterServer()
{
    wchar_t path[MAX_PATH];
    if (!GetModuleFileNameW(g_module, path, MAX_PATH))
        return HRESULT_FROM_WIN32(GetLastError());
    LSTATUS st = ERROR_SUCCESS;
    auto reg = [&](const wchar_t* clsid) {
        std::wstring key = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + clsid;
        if (st == ERROR_SUCCESS)
            st = SetValue(HKEY_LOCAL_MACHINE, key, nullptr, L"Canon Old EOS Camera Driver media source");
        if (st == ERROR_SUCCESS)
            st = SetValue(HKEY_LOCAL_MACHINE, key + L"\\InprocServer32", nullptr, path);
        if (st == ERROR_SUCCESS)
            st = SetValue(HKEY_LOCAL_MACHINE, key + L"\\InprocServer32", L"ThreadingModel", L"Both");
    };
    reg(kClsidString);
    for (const wchar_t* alias : kClsidAliasStrings)
        reg(alias);
    return HRESULT_FROM_WIN32(st);
}

STDAPI DllUnregisterServer()
{
    LSTATUS result = ERROR_SUCCESS;
    auto unreg = [&](const wchar_t* clsid) {
        std::wstring key = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + clsid;
        LSTATUS st = RegDeleteTreeW(HKEY_LOCAL_MACHINE, key.c_str());
        if (st != ERROR_SUCCESS && st != ERROR_FILE_NOT_FOUND)
            result = st;
    };
    unreg(kClsidString);
    for (const wchar_t* alias : kClsidAliasStrings)
        unreg(alias);
    return HRESULT_FROM_WIN32(result);
}
