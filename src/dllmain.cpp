// Vela - DLL entry point, COM plumbing and registration.
// Explorer loads Vela by itself through two registrations: a Browser Helper
// Object (loaded with File Explorer windows) and a Drive folder extension
// (loaded when Explorer enumerates drives, usually at sign-in). Either one is
// enough; both are registered so Vela starts as early as possible. Any process
// other than explorer.exe gets no object and unloads the DLL right away.
// Copyright (C) 2026 ashes-remain. Licensed under the GNU GPL v3 (see LICENSE).
#include "vela.h"

#include <ocidl.h>
#include <olectl.h>
#include <atomic>
#include <cwchar>
#include <new>

namespace vela {
HMODULE g_module = nullptr;
}

namespace {

// {6F1D5C2A-8E4B-4A57-9C3E-7B2D1A9E5F40}
constexpr CLSID CLSID_Vela = {0x6f1d5c2a, 0x8e4b, 0x4a57, {0x9c, 0x3e, 0x7b, 0x2d, 0x1a, 0x9e, 0x5f, 0x40}};
constexpr wchar_t kClsidString[] = L"{6F1D5C2A-8E4B-4A57-9C3E-7B2D1A9E5F40}";

constexpr wchar_t kBhoKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Browser Helper Objects\\"
    L"{6F1D5C2A-8E4B-4A57-9C3E-7B2D1A9E5F40}";
constexpr wchar_t kFolderExtKey[] =
    L"Software\\Classes\\Drive\\shellex\\FolderExtensions\\{6F1D5C2A-8E4B-4A57-9C3E-7B2D1A9E5F40}";
constexpr wchar_t kClsidKey[] = L"Software\\Classes\\CLSID\\{6F1D5C2A-8E4B-4A57-9C3E-7B2D1A9E5F40}";
constexpr wchar_t kApprovedKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Approved";

std::atomic<long> g_objects{0};
std::atomic<long> g_locks{0};

// A do-nothing object: its only job is to get Vela loaded into Explorer.
class VelaObject final : public IObjectWithSite {
public:
    VelaObject() { ++g_objects; }
    ~VelaObject() { --g_objects; }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IObjectWithSite) {
            *ppv = static_cast<IObjectWithSite*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(++refs_); }
    IFACEMETHODIMP_(ULONG) Release() override {
        long r = --refs_;
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }

    IFACEMETHODIMP SetSite(IUnknown* site) override {
        if (site_) site_->Release();
        site_ = site;
        if (site_) site_->AddRef();
        return S_OK;
    }
    IFACEMETHODIMP GetSite(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        return site_ ? site_->QueryInterface(riid, ppv) : E_FAIL;
    }

private:
    std::atomic<long> refs_{1};
    IUnknown* site_ = nullptr;
};

class VelaFactory final : public IClassFactory {
public:
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IClassFactory) {
            *ppv = static_cast<IClassFactory*>(this);
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return 2; }   // static instance
    IFACEMETHODIMP_(ULONG) Release() override { return 1; }  // static instance

    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;

        // Start the engine here rather than in DllMain: this runs on an
        // Explorer thread, outside the loader lock.
        vela::EnsureStarted();

        auto* obj = new (std::nothrow) VelaObject();
        if (!obj) return E_OUTOFMEMORY;
        HRESULT hr = obj->QueryInterface(riid, ppv);
        obj->Release();
        return hr;
    }
    IFACEMETHODIMP LockServer(BOOL lock) override {
        if (lock)
            ++g_locks;
        else
            --g_locks;
        return S_OK;
    }
};

VelaFactory g_factory;

// ---------------------------------------------------------------------------
// Registry helpers.
// ---------------------------------------------------------------------------
bool SetString(HKEY root, const wchar_t* path, const wchar_t* name, const wchar_t* value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, path, 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return false;
    LSTATUS s = RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value),
                               static_cast<DWORD>((wcslen(value) + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return s == ERROR_SUCCESS;
}

bool SetDword(HKEY root, const wchar_t* path, const wchar_t* name, DWORD value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, path, 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return false;
    LSTATUS s = RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
    return s == ERROR_SUCCESS;
}

void DeleteValue(HKEY root, const wchar_t* path, const wchar_t* name) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, path, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &key) == ERROR_SUCCESS) {
        RegDeleteValueW(key, name);
        RegCloseKey(key);
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Exports.
// ---------------------------------------------------------------------------
BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        vela::g_module = module;
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, LPVOID* ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (clsid != CLSID_Vela) return CLASS_E_CLASSNOTAVAILABLE;
    // Vela only ever runs inside Explorer. Everywhere else, refuse politely so
    // COM unloads the DLL again.
    if (!vela::IsExplorerProcess()) return CLASS_E_CLASSNOTAVAILABLE;
    return g_factory.QueryInterface(riid, ppv);
}

STDAPI DllCanUnloadNow() {
    if (vela::EngineStarted()) return S_FALSE;  // pinned anyway once hooks are in
    return (g_objects.load() == 0 && g_locks.load() == 0) ? S_OK : S_FALSE;
}

STDAPI DllRegisterServer() {
    wchar_t path[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(vela::g_module, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return SELFREG_E_CLASS;

    wchar_t inproc[200];
    swprintf_s(inproc, L"%s\\InprocServer32", kClsidKey);

    bool ok = SetString(HKEY_LOCAL_MACHINE, kClsidKey, nullptr, L"Vela") &&
              SetString(HKEY_LOCAL_MACHINE, inproc, nullptr, path) &&
              SetString(HKEY_LOCAL_MACHINE, inproc, L"ThreadingModel", L"Apartment") &&
              SetDword(HKEY_LOCAL_MACHINE, kBhoKey, L"NoInternetExplorer", 1) &&
              SetDword(HKEY_LOCAL_MACHINE, kFolderExtKey, L"DriveMask", 0xFF) &&
              SetString(HKEY_LOCAL_MACHINE, kApprovedKey, kClsidString, L"Vela");
    if (!ok) {
        DllUnregisterServer();
        return SELFREG_E_CLASS;
    }
    return S_OK;
}

STDAPI DllUnregisterServer() {
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, kBhoKey, KEY_WOW64_64KEY, 0);
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, kFolderExtKey, KEY_WOW64_64KEY, 0);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kClsidKey);
    DeleteValue(HKEY_LOCAL_MACHINE, kApprovedKey, kClsidString);
    return S_OK;
}
