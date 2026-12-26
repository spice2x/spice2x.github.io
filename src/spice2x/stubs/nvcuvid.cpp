#include <cstdint>

#define EXPORT __declspec(dllexport)
#define IMPORT

typedef uint32_t CUresult;
typedef void *CUcontext;
typedef void *CUstream;
typedef uint64_t CUdeviceptr;

#define CUDA_ERROR_NOT_SUPPORTED 801

typedef void *CUvideodecoder;
typedef void *CUvideoparser;
typedef void *CUvideosource;
typedef void *CUvideoctxlock;

// decoder and output surfaces
extern "C" CUresult EXPORT __cdecl cuvidGetDecoderCaps(void *pdc) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidCreateDecoder(CUvideodecoder *phDecoder, void *pdci) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidDestroyDecoder(CUvideodecoder hDecoder) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidRegisterDecodeSurfaces(
    CUvideodecoder hDecoder, void *pDecSurfInfo) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidDecodePicture(CUvideodecoder hDecoder, void *pPicParams) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidDecodePictureAsync(
    CUvideodecoder hDecoder, void *pPicParams, CUstream stream) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidGetDecodeStatus(
    CUvideodecoder hDecoder, int32_t nPicIdx, void *pDecodeStatus) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidReconfigureDecoder(
    CUvideodecoder hDecoder, void *pDecReconfigParams) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidMapVideoFrame(
    CUvideodecoder hDecoder, int32_t nPicIdx, uint32_t *pDevPtr, uint32_t *pPitch,
    void *pVPP) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidUnmapVideoFrame(CUvideodecoder hDecoder, uint32_t devPtr) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidMapVideoFrame64(
    CUvideodecoder hDecoder, int32_t nPicIdx, CUdeviceptr *pDevPtr, uint32_t *pPitch,
    void *pVPP) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidUnmapVideoFrame64(
    CUvideodecoder hDecoder, CUdeviceptr devPtr) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

// context locking
extern "C" CUresult EXPORT __cdecl cuvidCtxLockCreate(CUvideoctxlock *pLock, CUcontext ctx) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidCtxLockDestroy(CUvideoctxlock lck) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidCtxLock(CUvideoctxlock lck, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidCtxUnlock(CUvideoctxlock lck, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

// parser and video sources
extern "C" CUresult EXPORT __cdecl cuvidCreateVideoParser(CUvideoparser *pObj, void *pParams) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidParseVideoData(CUvideoparser obj, void *pPacket) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidDestroyVideoParser(CUvideoparser obj) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidCreateVideoSource(
    CUvideosource *pObj, const char *fileName, void *pParams) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidCreateVideoSourceW(
    CUvideosource *pObj, const wchar_t *fileName, void *pParams) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidDestroyVideoSource(CUvideosource obj) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidSetVideoSourceState(CUvideosource obj, int32_t state) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidGetSourceVideoFormat(
    CUvideosource obj, void *format, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" CUresult EXPORT __cdecl cuvidGetSourceAudioFormat(
    CUvideosource obj, void *format, uint32_t flags) {
    return CUDA_ERROR_NOT_SUPPORTED;
}

extern "C" int32_t EXPORT __cdecl cuvidGetVideoSourceState(CUvideosource obj) {
    return -1; // cudaVideoState_Error, not a CUresult
}
