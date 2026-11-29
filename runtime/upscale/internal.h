// gdl::upscale internals shared by the back-ends. Not for callers.
#pragma once

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#include <string>

#include "upscaler.h"

namespace gdl::upscale::detail {

void logMsg(int level, const char* fmt, ...);

// Full path of a file in the DLL folder.
std::wstring dllPath(const wchar_t* name);
bool fileExists(const std::wstring& path);
std::string fileVersion(const std::wstring& path);

// Authenticode check: the file must carry a valid embedded signature whose signer name contains
// signerContains. Honours setAllowUnsignedDlls.
bool verifySigner(const std::wstring& path, const wchar_t* signerContains, std::string* reason);
// Streamline: the vendor-provided check from sl_security.h (implemented in sl_device.cpp).
bool verifyStreamlineSignature(const std::wstring& path, std::string* reason);
bool allowUnsigned();

// Loads a DLL from the DLL folder after the signature check. Null and a reason on failure.
HMODULE loadVendorDll(const wchar_t* name, const wchar_t* signerContains, std::string* reason);

// 4x4 helpers on row-major float[16].
void transpose4(const float* m, float* out);
bool inverse4(const float* m, float* out);

std::unique_ptr<Upscaler> createNull(const CreateParams& p, std::string* error);
std::unique_ptr<Upscaler> createDlss(const CreateParams& p, std::string* error);
std::unique_ptr<Upscaler> createFsr(const CreateParams& p, std::string* error);
std::unique_ptr<Upscaler> createXess(const CreateParams& p, std::string* error);

// Availability checks that need the back-end (implemented next to it).
void dlssAvailability(const LUID& luid, uint32_t vendorId, Availability& a);

} // namespace gdl::upscale::detail
