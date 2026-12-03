// Arguments: loader DLL, runtime manifest, explicitly requested layer name (or "-"),
// followed by zero or more implicit layer manifests. Only process-private registry views are used.
#include <windows.h>
#include <openxr/openxr.h>
#include <cstdio>
#include <cstring>
#include <string>
#include "../../mod/src/common/xr_runtime_probe.h"

int wmain(int argc, wchar_t** argv) {
    if (argc < 4) return 2;
    const auto keyName = L"Software\\FC2VR-Layer-Test-" + std::to_wstring(GetCurrentProcessId());
    HKEY root = nullptr, layers = nullptr;
    DWORD disposition = 0;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, keyName.c_str(), 0, nullptr, REG_OPTION_VOLATILE, KEY_ALL_ACCESS,
                        nullptr, &root, &disposition) != ERROR_SUCCESS || disposition != REG_CREATED_NEW_KEY) return 3;
    int status = 4;
    if (RegCreateKeyExW(root, L"SOFTWARE\\Khronos\\OpenXR\\1\\ApiLayers\\Implicit", 0, nullptr, REG_OPTION_VOLATILE,
                        KEY_ALL_ACCESS, nullptr, &layers, nullptr) == ERROR_SUCCESS) {
        bool ready = true;
        DWORD active = 0;
        for (int i = 4; i < argc; ++i)
            ready &= RegSetValueExW(layers, argv[i], 0, REG_DWORD, reinterpret_cast<const BYTE*>(&active), sizeof(active)) == ERROR_SUCCESS;
        RegCloseKey(layers);
        if (ready && RegOverridePredefKey(HKEY_LOCAL_MACHINE, root) == ERROR_SUCCESS &&
            RegOverridePredefKey(HKEY_CURRENT_USER, root) == ERROR_SUCCESS) {
            SetEnvironmentVariableW(L"XR_RUNTIME_JSON", argv[2]);
            SetEnvironmentVariableW(L"FC2VR_TEST_LAYER_CREATED", nullptr);
            for (const auto& line : xrprobe::RegisteredLayers32()) std::puts(line.c_str());
            auto library = LoadLibraryW(argv[1]);
            auto get = library ? reinterpret_cast<PFN_xrGetInstanceProcAddr>(GetProcAddress(library, "xrGetInstanceProcAddr")) : nullptr;
            PFN_xrCreateInstance create = nullptr;
            if (get && XR_SUCCEEDED(get(XR_NULL_HANDLE, "xrCreateInstance", reinterpret_cast<PFN_xrVoidFunction*>(&create))) && create) {
                XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
                std::strcpy(info.applicationInfo.applicationName, "FC2VR compatibility test");
                info.applicationInfo.apiVersion = XR_API_VERSION_1_0;
                const auto explicitName = xrprobe::N(argv[3]);
                const char* requested = explicitName.c_str();
                if (explicitName != "-") { info.enabledApiLayerCount = 1; info.enabledApiLayerNames = &requested; }
                XrInstance instance = XR_NULL_HANDLE;
                XrResult result = create(&info, &instance);
                std::printf("result=%d healthy=%d\n", int(result), int(GetEnvironmentVariableW(L"FC2VR_TEST_LAYER_CREATED", nullptr, 0) != 0));
                PFN_xrDestroyInstance destroy = nullptr;
                if (XR_SUCCEEDED(result) && XR_SUCCEEDED(get(instance, "xrDestroyInstance", reinterpret_cast<PFN_xrVoidFunction*>(&destroy))) && destroy)
                    destroy(instance);
                status = 0;
            }
            if (library) FreeLibrary(library);
        }
        RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
        RegOverridePredefKey(HKEY_LOCAL_MACHINE, nullptr);
    }
    RegCloseKey(root);
    RegDeleteTreeW(HKEY_CURRENT_USER, keyName.c_str());
    return status;
}
