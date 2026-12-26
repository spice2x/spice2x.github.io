#include <cstddef>
#include <cstdint>

#define EXPORT __declspec(dllexport)
#define IMPORT

typedef uint32_t CUresult;
typedef void *CUcontext;
typedef void *CUstream;
typedef uint64_t CUdeviceptr;

// https://docs.nvidia.com/cuda/cuda-driver-api/index.html
#define CUDA_ERROR_NOT_SUPPORTED 801

typedef int32_t CUdevice;
typedef void *CUarray;
typedef void *CUmipmappedArray;
typedef void *CUevent;
typedef void *CUgraphicsResource;
typedef void *CUexternalMemory;
typedef void *CUexternalSemaphore;
typedef void *CUmodule;
typedef void *CUfunction;
typedef void *CUlinkState;
typedef void (__stdcall *CUstreamCallback)(CUstream, CUresult, void *);
typedef void (__stdcall *CUhostFn)(void *);

// initialization and device discovery
extern "C" CUresult EXPORT __cdecl cuInit(uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDriverGetVersion(int32_t *version) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDeviceGetCount(int32_t *count) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDeviceGet(CUdevice *device, int32_t ordinal) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuGetErrorName(CUresult error, const char **name) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuGetErrorString(CUresult error, const char **description) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuGetProcAddress(
    const char *symbol, void **address, int32_t version, uint64_t flags
) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuGetProcAddress_v2(
    const char *symbol, void **address, int32_t version, uint64_t flags, int32_t *status
) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

// device properties and primary contexts
extern "C" CUresult EXPORT __cdecl cuDeviceGetAttribute(
    int32_t *value, int32_t attribute, CUdevice dev) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDeviceGetName(char *name, int32_t len, CUdevice dev) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDeviceComputeCapability(
    int32_t *major, int32_t *minor, CUdevice dev) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDeviceTotalMem_v2(size_t *bytes, CUdevice dev) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDeviceGetUuid(void *uuid, CUdevice dev) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDeviceGetUuid_v2(void *uuid, CUdevice dev) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDeviceGetLuid(char *luid, uint32_t *nodeMask, CUdevice dev) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDeviceGetByPCIBusId(CUdevice *device, const char *pciBusId) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDeviceGetPCIBusId(char *pciBusId, int32_t len, CUdevice dev) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDevicePrimaryCtxRetain(CUcontext *pctx, CUdevice dev) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDevicePrimaryCtxRelease(CUdevice dev) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDevicePrimaryCtxRelease_v2(CUdevice dev) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDevicePrimaryCtxSetFlags(CUdevice dev, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDevicePrimaryCtxSetFlags_v2(CUdevice dev, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDevicePrimaryCtxGetState(
    CUdevice dev, uint32_t *flags, int32_t *active) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDevicePrimaryCtxReset(CUdevice dev) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDevicePrimaryCtxReset_v2(CUdevice dev) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

// context management
extern "C" CUresult EXPORT __cdecl cuCtxCreate_v2(CUcontext *pctx, uint32_t flags, CUdevice dev) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuCtxCreate_v3(
    CUcontext *pctx, void *params, int32_t numParams, uint32_t flags, CUdevice dev) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuCtxCreate_v4(
    CUcontext *pctx, void *params, uint32_t flags, CUdevice dev) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuCtxDestroy_v2(CUcontext ctx) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuCtxSynchronize() {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuCtxSynchronize_v2(CUcontext ctx) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuCtxGetStreamPriorityRange(
    int32_t *leastPriority, int32_t *greatestPriority) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuCtxGetCurrent(CUcontext *pctx) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuCtxSetCurrent(CUcontext ctx) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuCtxGetDevice(CUdevice *device) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuCtxGetDevice_v2(CUdevice *device, CUcontext ctx) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuCtxSetLimit(int32_t limit, size_t value) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuCtxPushCurrent_v2(CUcontext ctx) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuCtxPopCurrent_v2(CUcontext *pctx) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

// memory and transfers
extern "C" CUresult EXPORT __cdecl cuMemGetInfo_v2(size_t *freeBytes, size_t *totalBytes) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemAlloc_v2(CUdeviceptr *dptr, size_t bytesize) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemAllocPitch_v2(
    CUdeviceptr *dptr, size_t *pPitch, size_t widthInBytes, size_t height,
    uint32_t elementSizeBytes) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemAllocManaged(
    CUdeviceptr *dptr, size_t bytesize, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemFree_v2(CUdeviceptr dptr) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemAllocHost_v2(void **pp, size_t bytesize) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemHostAlloc(void **pp, size_t bytesize, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemFreeHost(void *p) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemHostRegister_v2(void *p, size_t bytesize, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemHostUnregister(void *p) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemHostGetDevicePointer_v2(
    CUdeviceptr *dptr, void *p, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemAllocAsync(
    CUdeviceptr *dptr, size_t bytesize, CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemFreeAsync(CUdeviceptr dptr, CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemsetD8Async(
    CUdeviceptr dst, uint8_t value, size_t count, CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemsetD16Async(
    CUdeviceptr dst, uint16_t value, size_t count, CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemsetD32Async(
    CUdeviceptr dst, uint32_t value, size_t count, CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemsetD2D8Async(
    CUdeviceptr dst, size_t pitch, uint8_t value, size_t width, size_t height, CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemsetD2D16Async(
    CUdeviceptr dst, size_t pitch, uint16_t value, size_t width, size_t height, CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemsetD2D32Async(
    CUdeviceptr dst, size_t pitch, uint32_t value, size_t width, size_t height, CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemcpy(CUdeviceptr dst, CUdeviceptr src, size_t byteCount) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemcpyAsync(
    CUdeviceptr dst, CUdeviceptr src, size_t byteCount, CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemcpy2D_v2(const void *pCopy) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemcpy2DAsync_v2(const void *pCopy, CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemcpyHtoD_v2(
    CUdeviceptr dst, const void *src, size_t byteCount) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemcpyHtoDAsync_v2(
    CUdeviceptr dst, const void *src, size_t byteCount, CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemcpyDtoH_v2(void *dst, CUdeviceptr src, size_t byteCount) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemcpyDtoHAsync_v2(
    void *dst, CUdeviceptr src, size_t byteCount, CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemcpyDtoD_v2(
    CUdeviceptr dst, CUdeviceptr src, size_t byteCount) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMemcpyDtoDAsync_v2(
    CUdeviceptr dst, CUdeviceptr src, size_t byteCount, CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

// streams and events
extern "C" CUresult EXPORT __cdecl cuStreamCreate(CUstream *phStream, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuStreamCreateWithPriority(
    CUstream *phStream, uint32_t flags, int32_t priority) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuStreamQuery(CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuStreamSynchronize(CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuStreamDestroy_v2(CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuStreamAddCallback(
    CUstream hStream, CUstreamCallback callback, void *userData, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuStreamWaitEvent(
    CUstream hStream, CUevent event, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuEventCreate(CUevent *phEvent, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuEventDestroy_v2(CUevent hEvent) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuEventSynchronize(CUevent hEvent) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuEventQuery(CUevent hEvent) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuEventRecord(CUevent hEvent, CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuEventElapsedTime(float *ms, CUevent start, CUevent end) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuEventElapsedTime_v2(float *ms, CUevent start, CUevent end) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

// kernel loading and execution
extern "C" CUresult EXPORT __cdecl cuLaunchKernel(
    CUfunction function, uint32_t gridX, uint32_t gridY, uint32_t gridZ, uint32_t blockX,
    uint32_t blockY, uint32_t blockZ, uint32_t sharedMemBytes, CUstream hStream,
    void **kernelParams, void **extra) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuLaunchHostFunc(CUstream hStream, CUhostFn fn, void *userData) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuLaunchHostFunc_v2(
    CUstream hStream, CUhostFn fn, void *userData, uint32_t syncMode) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuLinkCreate(
    uint32_t numOptions, int32_t *options, void **optionValues, CUlinkState *state) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuLinkCreate_v2(
    uint32_t numOptions, int32_t *options, void **optionValues, CUlinkState *state) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuLinkAddData(
    CUlinkState state, int32_t type, void *data, size_t size, const char *name,
    uint32_t numOptions, int32_t *options, void **optionValues) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuLinkAddData_v2(
    CUlinkState state, int32_t type, void *data, size_t size, const char *name,
    uint32_t numOptions, int32_t *options, void **optionValues) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuLinkComplete(CUlinkState state, void **cubin, size_t *size) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuLinkDestroy(CUlinkState state) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuModuleLoadData(CUmodule *module, const void *image) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuModuleUnload(CUmodule module) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuModuleGetFunction(
    CUfunction *function, CUmodule module, const char *name) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuModuleGetGlobal(
    uint32_t *dptr, uint32_t *bytes, CUmodule module, const char *name) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuModuleGetGlobal_v2(
    CUdeviceptr *dptr, size_t *bytes, CUmodule module, const char *name) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuTexObjectCreate(
    uint64_t *object, const void *resourceDesc,
    const void *textureDesc, const void *viewDesc) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuTexObjectDestroy(uint64_t object) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

// graphics interop
extern "C" CUresult EXPORT __cdecl cuGLGetDevices_v2(
    uint32_t *count, CUdevice *devices, uint32_t capacity, int32_t deviceList) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuGraphicsGLRegisterBuffer(
    CUgraphicsResource *resource, uint32_t buffer, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuGraphicsGLRegisterImage(
    CUgraphicsResource *resource, uint32_t image, uint32_t target, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuD3D9GetDevice(CUdevice *device, const char *adapterName) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuD3D9GetDevices(
    uint32_t *count, CUdevice *devices, uint32_t capacity, void *d3dDevice,
    int32_t deviceList) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuD3D9CtxCreate_v2(
    CUcontext *pctx, CUdevice *device, uint32_t flags, void *d3dDevice) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuD3D9CtxCreateOnDevice(
    CUcontext *pctx, uint32_t flags, void *d3dDevice, CUdevice dev) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuD3D9GetDirect3DDevice(void **d3dDevice) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuGraphicsD3D9RegisterResource(
    CUgraphicsResource *pCudaResource, void *pD3DResource, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuD3D10GetDevice(CUdevice *device, void *adapter) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuD3D10GetDevices(
    uint32_t *count, CUdevice *devices, uint32_t capacity, void *d3dDevice,
    int32_t deviceList) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuGraphicsD3D10RegisterResource(
    CUgraphicsResource *pCudaResource, void *pD3DResource, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuD3D11GetDevice(CUdevice *device, void *adapter) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuD3D11GetDevices(
    uint32_t *count, CUdevice *devices, uint32_t capacity, void *d3dDevice,
    int32_t deviceList) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuD3D11CtxCreate_v2(
    CUcontext *pctx, CUdevice *device, uint32_t flags, void *d3dDevice) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuD3D11CtxCreateOnDevice(
    CUcontext *pctx, uint32_t flags, void *d3dDevice, CUdevice dev) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuD3D11GetDirect3DDevice(void **d3dDevice) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuGraphicsD3D11RegisterResource(
    CUgraphicsResource *pCudaResource, void *pD3DResource, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuGraphicsUnregisterResource(CUgraphicsResource resource) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuGraphicsResourceSetMapFlags_v2(
    CUgraphicsResource resource, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuGraphicsMapResources(
    uint32_t count, CUgraphicsResource *resources, CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuGraphicsUnmapResources(
    uint32_t count, CUgraphicsResource *resources, CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuGraphicsSubResourceGetMappedArray(
    CUarray *pArray, CUgraphicsResource resource, uint32_t arrayIndex, uint32_t mipLevel) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuGraphicsResourceGetMappedPointer_v2(
    CUdeviceptr *dptr, size_t *size, CUgraphicsResource resource) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuGraphicsResourceGetMappedMipmappedArray(
    CUmipmappedArray *pArray, CUgraphicsResource resource) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

// shared memory, semaphores and arrays
extern "C" CUresult EXPORT __cdecl cuImportExternalMemory(
    CUexternalMemory *memory, const void *handleDesc) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDestroyExternalMemory(CUexternalMemory memory) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuExternalMemoryGetMappedBuffer(
    CUdeviceptr *dptr, CUexternalMemory memory,
    const void *bufferDesc) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuExternalMemoryGetMappedMipmappedArray(
    CUmipmappedArray *pArray, CUexternalMemory memory,
    const void *arrayDesc) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuImportExternalSemaphore(
    CUexternalSemaphore *semaphore, const void *handleDesc) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuDestroyExternalSemaphore(CUexternalSemaphore semaphore) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuSignalExternalSemaphoresAsync(
    const CUexternalSemaphore *semaphores, const void *params,
    uint32_t count, CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuWaitExternalSemaphoresAsync(
    const CUexternalSemaphore *semaphores, const void *params,
    uint32_t count, CUstream hStream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMipmappedArrayGetLevel(
    CUarray *pArray, CUmipmappedArray mipmappedArray, uint32_t level) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuMipmappedArrayDestroy(CUmipmappedArray mipmappedArray) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuArrayCreate_v2(CUarray *pArray, const void *desc) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuArray3DCreate_v2(CUarray *pArray, const void *desc) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuArrayDestroy(CUarray array) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuArray3DGetDescriptor_v2(void *desc, CUarray array) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuArrayGetPlane(CUarray *pArray, CUarray array, uint32_t plane) {
    return CUDA_ERROR_NOT_SUPPORTED;
}
