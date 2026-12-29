// The core names the game's vertex and pixel shaders, not its compute shaders. This names those too (their checksum as
// private data) and writes each one's bytecode once to <logs>\captures\shaders, beside the core's own dump, for the
// analysis. A hook on D3D11's CreateComputeShader, nothing else.
#pragma once
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace dr2 {

// {5D0C3A54-7E0B-4C55-9B1F-2F1B6E5A9D21}: the first 8 bytes of a compute shader's checksum
inline constexpr GUID kComputeName = {0x5d0c3a54, 0x7e0b, 0x4c55, {0x9b, 0x1f, 0x2f, 0x1b, 0x6e, 0x5a, 0x9d, 0x21}};

class ComputeNames {
public:
    static inline std::atomic<unsigned> seen{0}, written{0};

    // Before the game makes its device. Returns what was done, for the log.
    static std::string install(const std::wstring& folder) {
        // Once: a second look would make a device the core has hooked by then and keeps in its list after it is gone.
        if (original)
            return "already on";
        dir = folder;
        Microsoft::WRL::ComPtr<ID3D11Device> d;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, nullptr)))
            return "no device to look at";
        // The devices share d3d11.dll's own table; the core gives the game's device a copy of it.
        void** const entry = *reinterpret_cast<void***>(d.Get()) + kEntry;
        HMODULE owner = nullptr, runtime = GetModuleHandleW(L"d3d11.dll"), self = nullptr;
        constexpr DWORD kFrom = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS;
        GetModuleHandleExW(kFrom | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(entry), &owner);
        if (!owner || owner != runtime)
            return "the device's table is not d3d11.dll's";
        // Copies of the table keep the address, so this DLL has to stay.
        if (!GetModuleHandleExW(kFrom | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&create), &self))
            return "this DLL can't be kept loaded";
        DWORD was = 0;
        if (!VirtualProtect(entry, sizeof(void*), PAGE_READWRITE, &was))
            return "the table can't be changed";
        original = reinterpret_cast<Create>(*entry);
        InterlockedExchangePointer(entry, reinterpret_cast<void*>(&create));
        VirtualProtect(entry, sizeof(void*), was, &was);
        return "on";
    }

private:
    using Create = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11ComputeShader**);
    static constexpr int kEntry = 18;  // ID3D11Device::CreateComputeShader
    static inline Create original = nullptr;
    static inline std::wstring dir;

    static HRESULT STDMETHODCALLTYPE create(ID3D11Device* d, const void* code, SIZE_T size, ID3D11ClassLinkage* l, ID3D11ComputeShader** s) {
        const HRESULT hr = original(d, code, size, l, s);
        if (FAILED(hr) || !s || !*s || !code || size < 20)
            return hr;
        std::uint64_t name = 0;
        std::memcpy(&name, static_cast<const char*>(code) + 4, sizeof name);
        (*s)->SetPrivateData(kComputeName, sizeof name, &name);
        ++seen;
        wchar_t file[40];
        swprintf_s(file, L"\\cs-%016llx.dxbc", static_cast<unsigned long long>(name));
        const HANDLE h = CreateFileW((dir + file).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD n = 0;
            if (WriteFile(h, code, static_cast<DWORD>(size), &n, nullptr) && n == size)
                ++written;
            CloseHandle(h);
        }
        return hr;
    }
};

}  // namespace dr2
