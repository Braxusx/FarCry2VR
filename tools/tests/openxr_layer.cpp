// A forwarding layer used by the loader compatibility test, built for x86 and x64.
#include <windows.h>
#include <openxr/openxr_loader_negotiation.h>

static PFN_xrGetInstanceProcAddr nextProc;
static XrResult XRAPI_CALL GetProc(XrInstance instance, const char* name, PFN_xrVoidFunction* function) {
    return nextProc(instance, name, function);
}
static XrResult XRAPI_CALL Create(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* chain, XrInstance* instance) {
    XrApiLayerCreateInfo next = *chain;
    next.nextInfo = chain->nextInfo->next;
    nextProc = chain->nextInfo->nextGetInstanceProcAddr;
    const auto result = chain->nextInfo->nextCreateApiLayerInstance(info, &next, instance);
    if (XR_SUCCEEDED(result)) SetEnvironmentVariableW(L"FC2VR_TEST_LAYER_CREATED", L"1");
    return result;
}
extern "C" __declspec(dllexport) XrResult XRAPI_CALL xrNegotiateLoaderApiLayerInterface(
    const XrNegotiateLoaderInfo*, const char*, XrNegotiateApiLayerRequest* request) {
    request->layerInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
    request->layerApiVersion = XR_API_VERSION_1_0;
    request->getInstanceProcAddr = GetProc;
    request->createApiLayerInstance = Create;
    return XR_SUCCESS;
}
