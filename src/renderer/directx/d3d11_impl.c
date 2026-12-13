// D3D11 implementation wrapper
// Provides a flat C API over the COM-based D3D11 interfaces for Zig consumption.

#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#define INITGUID
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <d3d11.h>
#include <dxgi.h>
#include <dxgi1_2.h>
#include <dxgi1_3.h>
#include <dxgi1_4.h>
#include <d3d11_4.h>
// dcomp.h is C++-only; declare the minimal DirectComposition interfaces in C.
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dcomp.lib")

DEFINE_GUID(IID_IDCompositionDevice,  0xC37EA93A, 0xE7AA, 0x450D, 0xB1, 0x6F, 0x97, 0x46, 0xCB, 0x04, 0x07, 0xF3);
DEFINE_GUID(IID_IDXGIFactoryMedia_local, 0x41e7d1f2, 0xa591, 0x4f7b, 0xa2, 0xe5, 0xfa, 0x9c, 0x84, 0x3e, 0x1c, 0x12);

// Minimal IDCompositionVisual vtable (only SetContent + Release needed).
// Each C++ overload occupies its own vtable slot.
typedef struct IDCompositionVisual IDCompositionVisual;
typedef struct IDCompositionVisualVtbl {
    // IUnknown (slots 0-2)
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDCompositionVisual*, REFIID, void**);
    ULONG   (STDMETHODCALLTYPE *AddRef)(IDCompositionVisual*);
    ULONG   (STDMETHODCALLTYPE *Release)(IDCompositionVisual*);
    // SetOffsetX: 2 overloads (animation, float) — slots 3-4
    void* _SetOffsetX_anim;
    void* _SetOffsetX_float;
    // SetOffsetY: 2 overloads — slots 5-6
    void* _SetOffsetY_anim;
    void* _SetOffsetY_float;
    // SetTransform: 2 overloads — slots 7-8
    void* _SetTransform_obj;
    void* _SetTransform_matrix;
    // SetTransformParent — slot 9
    void* _SetTransformParent;
    // SetEffect — slot 10
    void* _SetEffect;
    // SetBitmapInterpolationMode — slot 11
    void* _SetBitmapInterpolationMode;
    // SetBorderMode — slot 12
    void* _SetBorderMode;
    // SetClip: 2 overloads — slots 13-14
    void* _SetClip_obj;
    void* _SetClip_rect;
    // SetContent — slot 15
    HRESULT (STDMETHODCALLTYPE *SetContent)(IDCompositionVisual*, IUnknown*);
} IDCompositionVisualVtbl;
struct IDCompositionVisual { IDCompositionVisualVtbl* lpVtbl; };

// Minimal IDCompositionTarget vtable (only SetRoot + Release needed)
typedef struct IDCompositionTarget IDCompositionTarget;
typedef struct IDCompositionTargetVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDCompositionTarget*, REFIID, void**);
    ULONG   (STDMETHODCALLTYPE *AddRef)(IDCompositionTarget*);
    ULONG   (STDMETHODCALLTYPE *Release)(IDCompositionTarget*);
    HRESULT (STDMETHODCALLTYPE *SetRoot)(IDCompositionTarget*, IDCompositionVisual*);
} IDCompositionTargetVtbl;
struct IDCompositionTarget { IDCompositionTargetVtbl* lpVtbl; };

// Minimal IDCompositionDevice vtable
typedef struct IDCompositionDevice IDCompositionDevice;
typedef struct IDCompositionDeviceVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDCompositionDevice*, REFIID, void**);
    ULONG   (STDMETHODCALLTYPE *AddRef)(IDCompositionDevice*);
    ULONG   (STDMETHODCALLTYPE *Release)(IDCompositionDevice*);
    HRESULT (STDMETHODCALLTYPE *Commit)(IDCompositionDevice*);
    HRESULT (STDMETHODCALLTYPE *WaitForCommitCompletion)(IDCompositionDevice*);
    HRESULT (STDMETHODCALLTYPE *GetFrameStatistics)(IDCompositionDevice*, void*);
    HRESULT (STDMETHODCALLTYPE *CreateTargetForHwnd)(IDCompositionDevice*, HWND, BOOL, IDCompositionTarget**);
    HRESULT (STDMETHODCALLTYPE *CreateVisual)(IDCompositionDevice*, IDCompositionVisual**);
} IDCompositionDeviceVtbl;
struct IDCompositionDevice { IDCompositionDeviceVtbl* lpVtbl; };

// DCompositionCreateDevice is a flat C export from dcomp.dll
HRESULT WINAPI DCompositionCreateDevice(IDXGIDevice*, REFIID, void**);

#define IDCompositionDevice_CreateTargetForHwnd(p,a,b,c) (p)->lpVtbl->CreateTargetForHwnd(p,a,b,c)
#define IDCompositionDevice_CreateVisual(p,a)            (p)->lpVtbl->CreateVisual(p,a)
#define IDCompositionDevice_Commit(p)                    (p)->lpVtbl->Commit(p)
#define IDCompositionDevice_Release(p)                   (p)->lpVtbl->Release(p)
#define IDCompositionTarget_SetRoot(p,a)                 (p)->lpVtbl->SetRoot(p,a)
#define IDCompositionTarget_Release(p)                   (p)->lpVtbl->Release(p)
#define IDCompositionVisual_SetContent(p,a)              (p)->lpVtbl->SetContent(p,a)
#define IDCompositionVisual_Release(p)                   (p)->lpVtbl->Release(p)

#include "d3d11_impl.h"

// GHOSTTY_D3D_DEBUG turns on the D3D11 debug layer and the verbose
// device/present traces. The build defines it for -Ddirectx-debug-layer
// only (see src/build/SharedDeps.zig); it is deliberately not tied to
// NDEBUG, which Zig leaves undefined in ReleaseSafe.

// --- Device ---

// The app-wide device that every surface renders with (see
// dx_shared_create). The immediate context is not thread-safe, so every
// context and DXGI call made for any surface holds `lock`.
struct DxShared {
    ID3D11Device* device;
    ID3D11DeviceContext* context;
    D3D_FEATURE_LEVEL feature_level;
    CRITICAL_SECTION lock;
    // Pipelines compiled against the shared device, used under `lock`.
    DxPipeline* pipelines[DX_MAX_PIPELINES];
    // Set once when a Present reports the device removed.
    volatile LONG removed;
};

struct DxDevice {
    // The shared device this surface renders with, or NULL when the
    // surface owns its device (the per-surface fallback).
    DxShared* shared;
    ID3D11Device* device;
    ID3D11DeviceContext* context;
    IDXGISwapChain* swap_chain;
    ID3D11RenderTargetView* backbuffer_rtv;
    ID3D11BlendState* blend_on;
    ID3D11BlendState* blend_off;
    ID3D11RasterizerState* rasterizer_state;
    ID3D11SamplerState* default_sampler;
    IDCompositionDevice* dcomp_device;
    IDCompositionTarget* dcomp_target;
    IDCompositionVisual* dcomp_visual;
    D3D_FEATURE_LEVEL feature_level;
    HWND hwnd;
    uint32_t bb_width;
    uint32_t bb_height;
    // Frame latency waitable object handle (NULL if not used).
    // Owned by the swap chain — do NOT CloseHandle on this.
    HANDLE frame_latency_waitable;
    // Guard against double-waiting on the auto-reset event.
    // Set true after Present, cleared after wait.
    volatile bool wait_for_presentation;
    // Pipelines compiled against this device (see dx_cache_pipeline).
    DxPipeline* pipelines[DX_MAX_PIPELINES];
};

static void dx_create_backbuffer_rtv(DxDevice* dev) {
    ID3D11Texture2D* back_buffer = NULL;
    IDXGISwapChain_GetBuffer(dev->swap_chain, 0, &IID_ID3D11Texture2D, (void**)&back_buffer);
    if (back_buffer) {
        ID3D11Device_CreateRenderTargetView(dev->device, (ID3D11Resource*)back_buffer, NULL, &dev->backbuffer_rtv);
        ID3D11Texture2D_Release(back_buffer);
    }
}

// Live device counter — incremented at the end of every successful dx_create_*,
// decremented at the start of dx_destroy. Tracks NVIDIA driver pressure across
// tab create/destroy cycles. Cross-thread (creators run on UI thread, destroyer
// on renderer thread), so use Interlocked*.
static volatile LONG g_device_count = 0;

// Milliseconds since `start`, for the dx_destroy trace.
static double dx_ms_since(LARGE_INTEGER start) {
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    return (double)(now.QuadPart - start.QuadPart) * 1000.0 / (double)freq.QuadPart;
}

// Whether `device` was created with the debug layer, asked of the
// device rather than inferred from the build: the layer needs the SDK
// layers installed, so a build that requests it must say so in its
// "device created" trace.
static int dx_debug_layer_on(ID3D11Device* device) {
    return (ID3D11Device_GetCreationFlags(device) & D3D11_CREATE_DEVICE_DEBUG) != 0;
}

// Create the device with `flags`, retrying without the debug layer when
// the SDK layers it needs are not installed: a debug-layer build would
// otherwise get no device at all on a machine without the Graphics
// Tools feature, instead of just losing validation.
static HRESULT dx_create_device(IDXGIAdapter* adapter, D3D_DRIVER_TYPE driver_type, UINT flags,
                                DxDevice* dev) {
    D3D_FEATURE_LEVEL feature_levels[] = { D3D_FEATURE_LEVEL_11_0 };
    HRESULT hr = D3D11CreateDevice(
        adapter, driver_type, NULL, flags, feature_levels, 1, D3D11_SDK_VERSION,
        &dev->device, &dev->feature_level, &dev->context);
    if (hr == DXGI_ERROR_SDK_COMPONENT_MISSING && (flags & D3D11_CREATE_DEVICE_DEBUG)) {
        OutputDebugStringA("D3D11: debug layer unavailable (Graphics Tools not installed), "
                           "creating the device without it\n");
        hr = D3D11CreateDevice(
            adapter, driver_type, NULL, flags & ~D3D11_CREATE_DEVICE_DEBUG, feature_levels, 1,
            D3D11_SDK_VERSION, &dev->device, &dev->feature_level, &dev->context);
    }
    return hr;
}

bool dx_query_default_adapter(DxAdapter* out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));

    IDXGIFactory1* factory = NULL;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void**)&factory)) || !factory) return false;
    IDXGIAdapter1* adapter = NULL;
    HRESULT hr = IDXGIFactory1_EnumAdapters1(factory, 0, &adapter);
    IDXGIFactory1_Release(factory);
    if (FAILED(hr) || !adapter) return false;

    DXGI_ADAPTER_DESC1 desc;
    hr = IDXGIAdapter1_GetDesc1(adapter, &desc);
    IDXGIAdapter1_Release(adapter);
    if (FAILED(hr)) return false;

    out->luid_low = desc.AdapterLuid.LowPart;
    out->luid_high = desc.AdapterLuid.HighPart;
    out->vendor_id = desc.VendorId;
    out->device_id = desc.DeviceId;
    out->dedicated_video_memory = desc.DedicatedVideoMemory;
    WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, out->description,
                        (int)sizeof(out->description), NULL, NULL);
    out->description[sizeof(out->description) - 1] = '\0';
    return true;
}

// Open the adapter `want` names from `factory`. Falls back to the
// default adapter when `want` is NULL or the adapter is gone, so a
// changed GPU setup still gets a device. Returns NULL only when DXGI
// has no adapter at all.
static IDXGIAdapter* dx_open_adapter(IDXGIFactory2* factory, const DxAdapter* want) {
    IDXGIAdapter* adapter = NULL;
    if (want) {
        IDXGIFactory4* factory4 = NULL;
        if (SUCCEEDED(IDXGIFactory2_QueryInterface(factory, &IID_IDXGIFactory4, (void**)&factory4)) && factory4) {
            LUID luid = { want->luid_low, want->luid_high };
            if (FAILED(IDXGIFactory4_EnumAdapterByLuid(factory4, luid, &IID_IDXGIAdapter, (void**)&adapter))) {
                adapter = NULL;
            }
            IDXGIFactory4_Release(factory4);
        }
        if (!adapter) {
            OutputDebugStringA("D3D11: chosen adapter not found, using the default adapter\n");
        }
    }
    if (!adapter) IDXGIFactory2_EnumAdapters(factory, 0, &adapter);
    return adapter;
}

// Create dev->device and dev->context on the adapter `want` names.
static HRESULT dx_create_device_on(const DxAdapter* want, UINT flags, DxDevice* dev) {
    IDXGIFactory2* factory = NULL;
    IDXGIAdapter* adapter = NULL;
    if (SUCCEEDED(CreateDXGIFactory2(0, &IID_IDXGIFactory2, (void**)&factory)) && factory) {
        adapter = dx_open_adapter(factory, want);
    }
    HRESULT hr = dx_create_device(adapter, adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
                                  flags, dev);
    if (adapter) IDXGIAdapter_Release(adapter);
    if (factory) IDXGIFactory2_Release(factory);
    return hr;
}

// The DXGI factory that created `device`'s adapter. Swap chains are
// created from it so they match the device. Caller releases it.
static IDXGIFactory2* dx_device_factory(ID3D11Device* device) {
    IDXGIDevice* dxgi_device = NULL;
    IDXGIAdapter* adapter = NULL;
    IDXGIFactory2* factory = NULL;
    if (SUCCEEDED(ID3D11Device_QueryInterface(device, &IID_IDXGIDevice, (void**)&dxgi_device))) {
        if (SUCCEEDED(IDXGIDevice_GetAdapter(dxgi_device, &adapter))) {
            IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void**)&factory);
            IDXGIAdapter_Release(adapter);
        }
        IDXGIDevice_Release(dxgi_device);
    }
    return factory;
}

// Point `dev` at the shared device. The references are its own, so the
// rest of the code releases them the same way in both modes.
static void dx_borrow_shared(DxDevice* dev, DxShared* shared) {
    dev->shared = shared;
    dev->device = shared->device;
    ID3D11Device_AddRef(dev->device);
    dev->context = shared->context;
    ID3D11DeviceContext_AddRef(dev->context);
    dev->feature_level = shared->feature_level;
}

// Take and release the shared device's lock. No-ops for a surface that
// owns its device. The lock is a CRITICAL_SECTION, so nesting is fine.
static void dx_lock(DxDevice* dev) {
    if (dev && dev->shared) EnterCriticalSection(&dev->shared->lock);
}

static void dx_unlock(DxDevice* dev) {
    if (dev && dev->shared) LeaveCriticalSection(&dev->shared->lock);
}

void dx_surface_lock(DxDevice* dev) { dx_lock(dev); }
void dx_surface_unlock(DxDevice* dev) { dx_unlock(dev); }

bool dx_shared_disabled(void) {
    char value[32];
    DWORD n = GetEnvironmentVariableA("GHOSTTY_D3D11_DEVICE", value, sizeof(value));
    return n > 0 && n < sizeof(value) && _stricmp(value, "per-surface") == 0;
}

DxShared* dx_shared_create(const DxAdapter* want_adapter) {
    DxShared* shared = (DxShared*)calloc(1, sizeof(DxShared));
    if (!shared) return NULL;

    // No SINGLETHREADED: every surface's render thread uses this device.
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#ifdef GHOSTTY_D3D_DEBUG
    flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
    DxDevice tmp = {0};
    HRESULT hr = dx_create_device_on(want_adapter, flags, &tmp);
    if (FAILED(hr) || !tmp.device) {
        char b[128];
        sprintf(b, "D3D11: shared D3D11CreateDevice FAILED hr=0x%08X\n", (unsigned)hr);
        OutputDebugStringA(b);
        free(shared);
        return NULL;
    }
    shared->device = tmp.device;
    shared->context = tmp.context;
    shared->feature_level = tmp.feature_level;
    InitializeCriticalSection(&shared->lock);

    // The runtime's own lock around context calls, on top of ours.
    ID3D11Multithread* mt = NULL;
    if (SUCCEEDED(ID3D11DeviceContext_QueryInterface(shared->context, &IID_ID3D11Multithread, (void**)&mt))) {
        ID3D11Multithread_SetMultithreadProtected(mt, TRUE);
        ID3D11Multithread_Release(mt);
    }

    char b[160];
    sprintf(b, "D3D11: shared device created debug=%d this=%p\n",
            dx_debug_layer_on(shared->device), (void*)shared);
    OutputDebugStringA(b);
    return shared;
}

void dx_shared_destroy(DxShared* shared) {
    if (!shared) return;
    EnterCriticalSection(&shared->lock);
    ID3D11DeviceContext_ClearState(shared->context);
    ID3D11DeviceContext_Flush(shared->context);
    for (int i = 0; i < DX_MAX_PIPELINES; i++) {
        dx_destroy_pipeline(shared->pipelines[i]);
        shared->pipelines[i] = NULL;
    }
    LeaveCriticalSection(&shared->lock);
    ID3D11DeviceContext_Release(shared->context);
    ID3D11Device_Release(shared->device);
    DeleteCriticalSection(&shared->lock);
    OutputDebugStringA("D3D11: shared device destroyed\n");
    free(shared);
}

DxDevice* dx_create(void* hwnd, const DxAdapter* want_adapter, DxShared* shared,
                    uint32_t width, uint32_t height) {
    DxDevice* dev = (DxDevice*)calloc(1, sizeof(DxDevice));
    if (!dev) return NULL;
    dev->hwnd = (HWND)hwnd;

    UINT flags = 0;
#ifdef GHOSTTY_D3D_DEBUG
    flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif

    // Create device first (without swap chain), or use the shared one.
    HRESULT hr = S_OK;
    if (shared) {
        dx_borrow_shared(dev, shared);
    } else {
        hr = dx_create_device_on(want_adapter, flags, dev);
    }

    if (FAILED(hr)) {
        OutputDebugStringA("D3D11: CreateDevice FAILED\n");
        free(dev);
        return NULL;
    }

    // Swap chain creation and context setup touch the immediate context.
    dx_lock(dev);

    // Create swap chain for composition (not bound to HWND directly).
    // This allows DirectComposition to control visibility without crashing
    // the D3D driver when a surface is hidden during tab switching.
    IDXGIDevice* dxgi_device = NULL;
    IDXGIAdapter* adapter = NULL;
    IDXGIFactory2* factory = NULL;
    ID3D11Device_QueryInterface(dev->device, &IID_IDXGIDevice, (void**)&dxgi_device);
    IDXGIDevice_GetAdapter(dxgi_device, &adapter);
    IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void**)&factory);

    DXGI_SWAP_CHAIN_DESC1 scd = {0};
    scd.Width = width;
    scd.Height = height;
    // R16G16B16A16_FLOAT: DWM treats a floating-point swap chain as
    // scRGB (linear, sRGB primaries) by default and color-manages it
    // to the display, so the chain carries no SetColorSpace1 tag. The
    // shaders write linear values to match (DirectX.zig,
    // force_linear_blending).
    scd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    scd.SampleDesc.Count = 1;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount = 2;
    scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scd.Scaling = DXGI_SCALING_STRETCH;
    // PREMULTIPLIED so DComp honours the alpha the shaders already
    // produce (load_color premultiplies; the frame clears to
    // transparent black; blending is ONE / INV_SRC_ALPHA). With
    // IGNORE, background-opacity was computed all the way through
    // the pipeline and then discarded at composition.
    scd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

    IDXGISwapChain1* swap_chain1 = NULL;
    hr = IDXGIFactory2_CreateSwapChainForComposition(factory, (IUnknown*)dev->device, &scd, NULL, &swap_chain1);

    IDXGIFactory2_Release(factory);
    IDXGIAdapter_Release(adapter);

    if (FAILED(hr) || !swap_chain1) {
        OutputDebugStringA("D3D11: CreateSwapChainForComposition FAILED\n");
        IDXGIDevice_Release(dxgi_device);
        ID3D11DeviceContext_Release(dev->context);
        ID3D11Device_Release(dev->device);
        dx_unlock(dev);
        free(dev);
        return NULL;
    }

    // Set up DirectComposition: visual tree routes the swap chain to the HWND.
    // Visibility is controlled by attaching/detaching the visual root.
    hr = DCompositionCreateDevice((IDXGIDevice*)dxgi_device, &IID_IDCompositionDevice, (void**)&dev->dcomp_device);
    IDXGIDevice_Release(dxgi_device);
    if (FAILED(hr)) {
        OutputDebugStringA("D3D11: DCompositionCreateDevice FAILED\n");
        IDXGISwapChain1_Release(swap_chain1);
        ID3D11DeviceContext_Release(dev->context);
        ID3D11Device_Release(dev->device);
        dx_unlock(dev);
        free(dev);
        return NULL;
    }

    IDCompositionDevice_CreateTargetForHwnd(dev->dcomp_device, dev->hwnd, TRUE, &dev->dcomp_target);
    IDCompositionDevice_CreateVisual(dev->dcomp_device, &dev->dcomp_visual);
    IDCompositionVisual_SetContent(dev->dcomp_visual, (IUnknown*)swap_chain1);
    IDCompositionTarget_SetRoot(dev->dcomp_target, dev->dcomp_visual);
    IDCompositionDevice_Commit(dev->dcomp_device);

    // Get IDXGISwapChain from IDXGISwapChain1
    IDXGISwapChain1_QueryInterface(swap_chain1, &IID_IDXGISwapChain, (void**)&dev->swap_chain);
    IDXGISwapChain1_Release(swap_chain1);
#ifdef GHOSTTY_D3D_DEBUG
    OutputDebugStringA("D3D11: Device created successfully\n");
#endif

    dx_create_backbuffer_rtv(dev);
    dev->bb_width = width;
    dev->bb_height = height;

    // Create blend states
    D3D11_BLEND_DESC bd = {0};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ID3D11Device_CreateBlendState(dev->device, &bd, &dev->blend_on);

    bd.RenderTarget[0].BlendEnable = FALSE;
    ID3D11Device_CreateBlendState(dev->device, &bd, &dev->blend_off);

    // Create rasterizer state with no culling (full-screen triangles have CCW winding in screen space)
    D3D11_RASTERIZER_DESC rd = {0};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.FrontCounterClockwise = FALSE;
    rd.DepthClipEnable = TRUE;
    rd.ScissorEnable = FALSE;
    rd.MultisampleEnable = FALSE;
    rd.AntialiasedLineEnable = FALSE;
    ID3D11Device_CreateRasterizerState(dev->device, &rd, &dev->rasterizer_state);
    if (dev->rasterizer_state) {
        ID3D11DeviceContext_RSSetState(dev->context, dev->rasterizer_state);
    }

    // Create default sampler immediately so it's ready for the first draw
    {
        D3D11_SAMPLER_DESC sd = {0};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        ID3D11Device_CreateSamplerState(dev->device, &sd, &dev->default_sampler);
        if (dev->default_sampler) {
            ID3D11DeviceContext_PSSetSamplers(dev->context, 0, 1, &dev->default_sampler);
        }
    }

    dx_unlock(dev);

    {
        LONG live = InterlockedIncrement(&g_device_count);
        int debug_layer = dx_debug_layer_on(dev->device);
        char b[160];
        sprintf(b, "D3D11: device created (hwnd) live=%ld debug=%d shared=%d this=%p\n",
                live, debug_layer, dev->shared != NULL, (void*)dev);
        OutputDebugStringA(b);
    }
    return dev;
}

static int present_count = 0;

DxDevice* dx_create_from_swap_chain(void* d3d_device, void* swap_chain_ptr, uint32_t width, uint32_t height) {
    if (!d3d_device || !swap_chain_ptr) return NULL;

    DxDevice* dev = (DxDevice*)calloc(1, sizeof(DxDevice));
    if (!dev) return NULL;

    // Borrow device and swap chain — AddRef since DxDevice will Release on destroy
    dev->device = (ID3D11Device*)d3d_device;
    ID3D11Device_AddRef(dev->device);
    ID3D11Device_GetImmediateContext(dev->device, &dev->context);

    IDXGISwapChain1* sc1 = (IDXGISwapChain1*)swap_chain_ptr;
    IDXGISwapChain1_QueryInterface(sc1, &IID_IDXGISwapChain, (void**)&dev->swap_chain);

    // Try to get IDXGISwapChain2 for frame latency waitable.
    // Only works if the swap chain was created with
    // DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT.
    {
        IDXGISwapChain2* sc2 = NULL;
        if (SUCCEEDED(IDXGISwapChain1_QueryInterface(sc1, &IID_IDXGISwapChain2, (void**)&sc2))) {
            // Don't call SetMaximumFrameLatency — default is 1 (minimum latency).
            // MS sample explicitly comments out this call as redundant.
            dev->frame_latency_waitable = IDXGISwapChain2_GetFrameLatencyWaitableObject(sc2);
            // Initial state is signaled — first wait passes through immediately.
            dev->wait_for_presentation = true;
            IDXGISwapChain2_Release(sc2);
#ifdef GHOSTTY_D3D_DEBUG
            if (dev->frame_latency_waitable) {
                OutputDebugStringA("D3D11: Frame latency waitable enabled\n");
            }
#endif
        }
    }

    dev->feature_level = ID3D11Device_GetFeatureLevel(dev->device);
    // No DirectComposition — SwapChainPanel manages composition

#ifdef GHOSTTY_D3D_DEBUG
    {
        DXGI_SWAP_CHAIN_DESC desc = {0};
        IDXGISwapChain_GetDesc(dev->swap_chain, &desc);
        char buf[256];
        sprintf(buf, "D3D11: External swap chain: %ux%u fmt=%u buffers=%u swap=%u hwnd=%p\n",
            desc.BufferDesc.Width, desc.BufferDesc.Height,
            desc.BufferDesc.Format, desc.BufferCount, desc.SwapEffect,
            (void*)desc.OutputWindow);
        OutputDebugStringA(buf);
    }
#endif
    present_count = 0;

    dx_create_backbuffer_rtv(dev);
    dev->bb_width = width;
    dev->bb_height = height;

#ifdef GHOSTTY_D3D_DEBUG
    {
        char buf[128];
        sprintf(buf, "D3D11: Backbuffer RTV: %p, context: %p\n",
            (void*)dev->backbuffer_rtv, (void*)dev->context);
        OutputDebugStringA(buf);
    }
#endif

    // Blend states
    D3D11_BLEND_DESC bd = {0};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ID3D11Device_CreateBlendState(dev->device, &bd, &dev->blend_on);

    bd.RenderTarget[0].BlendEnable = FALSE;
    ID3D11Device_CreateBlendState(dev->device, &bd, &dev->blend_off);

    // Rasterizer
    D3D11_RASTERIZER_DESC rd = {0};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.FrontCounterClockwise = FALSE;
    rd.DepthClipEnable = TRUE;
    ID3D11Device_CreateRasterizerState(dev->device, &rd, &dev->rasterizer_state);
    if (dev->rasterizer_state) {
        ID3D11DeviceContext_RSSetState(dev->context, dev->rasterizer_state);
    }

    // Default sampler
    {
        D3D11_SAMPLER_DESC sd = {0};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        ID3D11Device_CreateSamplerState(dev->device, &sd, &dev->default_sampler);
        if (dev->default_sampler) {
            ID3D11DeviceContext_PSSetSamplers(dev->context, 0, 1, &dev->default_sampler);
        }
    }

    {
        LONG live = InterlockedIncrement(&g_device_count);
        int debug_layer = dx_debug_layer_on(dev->device);
        char b[160];
        sprintf(b, "D3D11: device created (external swap chain) live=%ld debug=%d this=%p\n",
                live, debug_layer, (void*)dev);
        OutputDebugStringA(b);
    }
    return dev;
}

// Create device + swap chain owned entirely by the calling thread.
// This matches Windows Terminal AtlasEngine: SINGLETHREADED device created
// inside the renderer thread, paired with a swap chain bound to a DComp
// surface handle. The surface handle was created by the host C++ code and
// already attached to the SwapChainPanel via SetSwapChainHandle.
DxDevice* dx_create_for_composition_surface(void* surface_handle_ptr, const DxAdapter* want_adapter,
                                            DxShared* shared, uint32_t width, uint32_t height) {
    if (!surface_handle_ptr) return NULL;
    HANDLE surface_handle = (HANDLE)surface_handle_ptr;

    DxDevice* dev = (DxDevice*)calloc(1, sizeof(DxDevice));
    if (!dev) return NULL;

    // BGRA_SUPPORT is required so the swap chain can present BGRA8 to the
    // composition surface. SINGLETHREADED matches Windows Terminal AtlasEngine.
    // Tested removing it — did not fix (nor make worse) the NVIDIA `rep movsb`
    // AV in nvwgf2umx.dll, so the cross-thread teardown hypothesis was wrong.
    // The shared device is created without it (dx_shared_create).
    HRESULT hr = S_OK;
    if (shared) {
        dx_borrow_shared(dev, shared);
    } else {
        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT
                   | D3D11_CREATE_DEVICE_SINGLETHREADED;
#ifdef GHOSTTY_D3D_DEBUG
        flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
        hr = dx_create_device_on(want_adapter, flags, dev);
    }
    if (FAILED(hr) || !dev->device) {
        OutputDebugStringA("D3D11: D3D11CreateDevice FAILED (composition surface)\n");
        free(dev);
        return NULL;
    }

    // Create the swap chain from the factory that owns the device's
    // adapter.
    IDXGIFactory2* factory = dx_device_factory(dev->device);
    IDXGIAdapter* adapter = NULL;
    if (!factory) {
        OutputDebugStringA("D3D11: no DXGI factory for the device (composition surface)\n");
        ID3D11DeviceContext_Release(dev->context);
        ID3D11Device_Release(dev->device);
        free(dev);
        return NULL;
    }

    // Swap chain creation and context setup touch the immediate context.
    dx_lock(dev);

    // Build the swap chain matching WT AtlasEngine exactly, except for the
    // pixel format: R16G16B16A16_FLOAT, which DWM treats as scRGB by
    // default and color-manages to the display gamut (see dx_create).
    // WT keeps an 8-bit UNORM target and relies on its own gamma
    // handling; we picked float to match the Metal renderer's
    // wide-gamut composition path.
    DXGI_SWAP_CHAIN_DESC1 scd = {0};
    scd.Width = width;
    scd.Height = height;
    scd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    scd.SampleDesc.Count = 1;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount = 3;
    scd.Scaling = DXGI_SCALING_STRETCH;  // SwapChainPanel requires STRETCH
    scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    // PREMULTIPLIED so DComp honours the alpha the shaders already
    // produce (load_color premultiplies; the frame clears to
    // transparent black; blending is ONE / INV_SRC_ALPHA). With
    // IGNORE, background-opacity was computed all the way through
    // the pipeline and then discarded at composition.
    scd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    scd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

    // CreateSwapChainForCompositionSurfaceHandle lives on IDXGIFactoryMedia.
    // We declare a minimal vtable in C; the IID is defined at file scope.
    typedef struct IDXGIFactoryMedia IDXGIFactoryMedia;
    typedef struct IDXGIFactoryMediaVtbl {
        HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDXGIFactoryMedia*, REFIID, void**);
        ULONG   (STDMETHODCALLTYPE *AddRef)(IDXGIFactoryMedia*);
        ULONG   (STDMETHODCALLTYPE *Release)(IDXGIFactoryMedia*);
        // SetPrivateData/GetPrivateData/SetPrivateDataInterface/GetParent — IDXGIObject
        void* _SetPrivateData;
        void* _SetPrivateDataInterface;
        void* _GetPrivateData;
        void* _GetParent;
        // CreateSwapChainForCompositionSurfaceHandle (slot 8)
        HRESULT (STDMETHODCALLTYPE *CreateSwapChainForCompositionSurfaceHandle)(
            IDXGIFactoryMedia*, IUnknown*, HANDLE,
            const DXGI_SWAP_CHAIN_DESC1*, void*, IDXGISwapChain1**);
    } IDXGIFactoryMediaVtbl;
    struct IDXGIFactoryMedia { IDXGIFactoryMediaVtbl* lpVtbl; };

    IDXGIFactoryMedia* factory_media = NULL;
    hr = IDXGIFactory2_QueryInterface(factory, &IID_IDXGIFactoryMedia_local, (void**)&factory_media);
    IDXGIFactory2_Release(factory);
    if (adapter) IDXGIAdapter_Release(adapter);
    if (FAILED(hr) || !factory_media) {
        OutputDebugStringA("D3D11: QueryInterface IDXGIFactoryMedia FAILED\n");
        ID3D11DeviceContext_Release(dev->context);
        ID3D11Device_Release(dev->device);
        dx_unlock(dev);
        free(dev);
        return NULL;
    }

    IDXGISwapChain1* swap_chain1 = NULL;
    hr = factory_media->lpVtbl->CreateSwapChainForCompositionSurfaceHandle(
        factory_media, (IUnknown*)dev->device, surface_handle, &scd, NULL, &swap_chain1);
    factory_media->lpVtbl->Release(factory_media);
    if (FAILED(hr) || !swap_chain1) {
        char buf[128];
        sprintf(buf, "D3D11: CreateSwapChainForCompositionSurfaceHandle FAILED hr=0x%08X\n", (unsigned)hr);
        OutputDebugStringA(buf);
        ID3D11DeviceContext_Release(dev->context);
        ID3D11Device_Release(dev->device);
        dx_unlock(dev);
        free(dev);
        return NULL;
    }

    // Get the waitable handle (matches WT) and explicitly set max latency to 1.
    {
        IDXGISwapChain2* sc2 = NULL;
        if (SUCCEEDED(IDXGISwapChain1_QueryInterface(swap_chain1, &IID_IDXGISwapChain2, (void**)&sc2))) {
            IDXGISwapChain2_SetMaximumFrameLatency(sc2, 1);
            dev->frame_latency_waitable = IDXGISwapChain2_GetFrameLatencyWaitableObject(sc2);
            dev->wait_for_presentation = true;
            IDXGISwapChain2_Release(sc2);
        }
    }

    IDXGISwapChain1_QueryInterface(swap_chain1, &IID_IDXGISwapChain, (void**)&dev->swap_chain);
    IDXGISwapChain1_Release(swap_chain1);

    dx_create_backbuffer_rtv(dev);
    dev->bb_width = width;
    dev->bb_height = height;

    // Standard state objects (same as other paths).
    D3D11_BLEND_DESC bd = {0};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ID3D11Device_CreateBlendState(dev->device, &bd, &dev->blend_on);
    bd.RenderTarget[0].BlendEnable = FALSE;
    ID3D11Device_CreateBlendState(dev->device, &bd, &dev->blend_off);

    D3D11_RASTERIZER_DESC rd = {0};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    ID3D11Device_CreateRasterizerState(dev->device, &rd, &dev->rasterizer_state);
    if (dev->rasterizer_state) {
        ID3D11DeviceContext_RSSetState(dev->context, dev->rasterizer_state);
    }

    D3D11_SAMPLER_DESC sd = {0};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11Device_CreateSamplerState(dev->device, &sd, &dev->default_sampler);
    if (dev->default_sampler) {
        ID3D11DeviceContext_PSSetSamplers(dev->context, 0, 1, &dev->default_sampler);
    }

    dx_unlock(dev);

    {
        LONG live = InterlockedIncrement(&g_device_count);
        int debug_layer = dx_debug_layer_on(dev->device);
        char b[160];
        sprintf(b, "D3D11: device created (composition surface) live=%ld debug=%d shared=%d this=%p\n",
                live, debug_layer, dev->shared != NULL, (void*)dev);
        OutputDebugStringA(b);
    }
    return dev;
}

void dx_destroy(DxDevice* dev) {
    if (!dev) return;

    {
        LONG live = InterlockedDecrement(&g_device_count);
        char b[160];
        sprintf(b, "D3D11: device destroying live=%ld this=%p\n", live, (void*)dev);
        OutputDebugStringA(b);
    }
    uintptr_t dev_id = (uintptr_t)dev;
    // Steps 1-3 use the immediate context.
    dx_lock(dev);
    LARGE_INTEGER t_start;
    QueryPerformanceCounter(&t_start);
    double t_swap_chain = 0;

    // Step 1: unbind the backbuffer's RTV from the context. Without this,
    // the context retains a reference to the backbuffer and Release on the
    // swap chain doesn't drop its last ref.
    if (dev->context) {
        ID3D11DeviceContext_ClearState(dev->context);
    }

    // Step 2: release everything that holds a reference to the backbuffer,
    // then the swap chain itself.
    if (dev->backbuffer_rtv) {
        ID3D11RenderTargetView_Release(dev->backbuffer_rtv);
        dev->backbuffer_rtv = NULL;
    }
    if (dev->swap_chain) {
        IDXGISwapChain_Release(dev->swap_chain);
        dev->swap_chain = NULL;
    }
    t_swap_chain = dx_ms_since(t_start);

    // Step 3: ClearState + Flush AFTER releasing the swap chain to force
    // D3D11's deferred destruction queue to actually run. Without this,
    // the next CreateSwapChainForCompositionSurfaceHandle on a sibling
    // composition surface fails with DXGI ERROR #297.
    //
    // We do not wait for the GPU to go idle. Releasing the device below
    // already tears down everything it owns, and the driver keeps any
    // resource the GPU still uses alive until it is done. The wait used
    // to poll with Sleep(1), which rounds up to the 15.6 ms timer tick,
    // and it ran inside the render thread join that the host's
    // ghostty_surface_free blocks on.
    if (dev->context) {
        ID3D11DeviceContext_ClearState(dev->context);
        ID3D11DeviceContext_Flush(dev->context);
    }
    double t_flush = dx_ms_since(t_start);

    dx_unlock(dev);

    // Step 4: release the rest. The pipelines were unbound by the
    // ClearState above. Pipelines on the shared device stay with it.
    for (int i = 0; i < DX_MAX_PIPELINES; i++) {
        dx_destroy_pipeline(dev->pipelines[i]);
        dev->pipelines[i] = NULL;
    }
    if (dev->dcomp_visual) IDCompositionVisual_Release(dev->dcomp_visual);
    if (dev->dcomp_target) IDCompositionTarget_Release(dev->dcomp_target);
    if (dev->dcomp_device) IDCompositionDevice_Release(dev->dcomp_device);
    if (dev->default_sampler) ID3D11SamplerState_Release(dev->default_sampler);
    if (dev->rasterizer_state) ID3D11RasterizerState_Release(dev->rasterizer_state);
    if (dev->blend_off) ID3D11BlendState_Release(dev->blend_off);
    if (dev->blend_on) ID3D11BlendState_Release(dev->blend_on);
    if (dev->context) ID3D11DeviceContext_Release(dev->context);
    if (dev->device) ID3D11Device_Release(dev->device);
    free(dev);

    {
        double t_total = dx_ms_since(t_start);
        char b[200];
        sprintf(b, "D3D11: device destroyed this=%p total=%.1fms swap_chain=%.1fms flush=%.1fms release=%.1fms\n",
                (void*)dev_id, t_total, t_swap_chain, t_flush - t_swap_chain, t_total - t_flush);
        OutputDebugStringA(b);
    }
}

void dx_resize(DxDevice* dev, uint32_t width, uint32_t height) {
    if (!dev || width == 0 || height == 0) return;
    if (dev->bb_width == width && dev->bb_height == height) return;

    __try {
        // Clear all state that references the backbuffer
        ID3D11ShaderResourceView* nullSRVs[8] = {0};
        ID3D11DeviceContext_PSSetShaderResources(dev->context, 0, 8, nullSRVs);
        ID3D11DeviceContext_VSSetShaderResources(dev->context, 0, 8, nullSRVs);
        ID3D11DeviceContext_OMSetRenderTargets(dev->context, 0, NULL, NULL);

        if (dev->backbuffer_rtv) {
            ID3D11RenderTargetView_Release(dev->backbuffer_rtv);
            dev->backbuffer_rtv = NULL;
        }

        ID3D11DeviceContext_Flush(dev->context);

        // Preserve FRAME_LATENCY_WAITABLE_OBJECT flag if it was set —
        // ResizeBuffers strips flags unless we pass them explicitly.
        UINT flags = dev->frame_latency_waitable ? DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT : 0;
        HRESULT hr = IDXGISwapChain_ResizeBuffers(dev->swap_chain, 0, width, height, DXGI_FORMAT_UNKNOWN, flags);
        if (SUCCEEDED(hr)) {
            dx_create_backbuffer_rtv(dev);
            dev->bb_width = width;
            dev->bb_height = height;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        OutputDebugStringA("D3D11: CRASH in Resize!\n");
    }
}

// Log a removed device once. With the shared device every surface fails
// at the same time, so it is reported once for all of them.
static void dx_report_removed(DxDevice* dev, HRESULT hr) {
    HRESULT reason = ID3D11Device_GetDeviceRemovedReason(dev->device);
    char b[256];
    if (dev->shared) {
        if (InterlockedCompareExchange(&dev->shared->removed, 1, 0) != 0) return;
        sprintf(b, "D3D11: shared device removed hr=0x%08X reason=0x%08X; every surface stops "
                   "drawing until ghostty restarts (recovery is not implemented)\n",
                (unsigned)hr, (unsigned)reason);
    } else {
        sprintf(b, "D3D11: device removed hr=0x%08X reason=0x%08X this=%p\n",
                (unsigned)hr, (unsigned)reason, (void*)dev);
    }
    OutputDebugStringA(b);
}

static HRESULT dx_present_once(DxDevice* dev, bool vsync, UINT flags) {
    present_count++;

#ifdef GHOSTTY_D3D_DEBUG
    if (present_count <= 5) {
        DXGI_SWAP_CHAIN_DESC desc = {0};
        IDXGISwapChain_GetDesc(dev->swap_chain, &desc);
        char buf[256];
        sprintf(buf, "D3D11: Present #%d: %ux%u fmt=%u buffers=%u swap=%u flags=0x%x rtv=%p ctx=%p\n",
            present_count, desc.BufferDesc.Width, desc.BufferDesc.Height,
            desc.BufferDesc.Format, desc.BufferCount, desc.SwapEffect,
            desc.Flags, (void*)dev->backbuffer_rtv, (void*)dev->context);
        OutputDebugStringA(buf);
    }
#endif

    HRESULT hr = E_FAIL;
    __try {
        hr = IDXGISwapChain_Present(dev->swap_chain, vsync ? 1 : 0, flags);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        char buf[128];
        sprintf(buf, "D3D11: CRASH in Present #%d! Exception code: 0x%08lX\n",
            present_count, GetExceptionCode());
        OutputDebugStringA(buf);
        return E_FAIL;
    }
    if (SUCCEEDED(hr)) {
        // Mark that the waitable will be signaled by this Present.
        dev->wait_for_presentation = true;
    } else if (hr != DXGI_ERROR_WAS_STILL_DRAWING) {
#ifdef GHOSTTY_D3D_DEBUG
        char buf[128];
        sprintf(buf, "D3D11: Present #%d failed: hr=0x%08X\n", present_count, (unsigned)hr);
        OutputDebugStringA(buf);
#endif
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
            dx_report_removed(dev, hr);
        }
    }
    return hr;
}

void dx_frame_begin(DxDevice* dev) {
    if (!dev) return;
    dx_lock(dev);
    // Another surface's frame (or our own ClearState) reset the context,
    // so restore the state this surface's draws rely on.
    if (dev->shared && dev->rasterizer_state) {
        ID3D11DeviceContext_RSSetState(dev->context, dev->rasterizer_state);
    }
}

void dx_frame_end(DxDevice* dev, bool present, bool vsync) {
    if (!dev) return;
    if (present && dev->swap_chain) {
        // On the shared device, Present must not sleep while holding the
        // lock: DO_NOT_WAIT returns WAS_STILL_DRAWING instead, and we
        // retry with the lock released so other surfaces can draw.
        // Waiting on the frame latency waitable before the frame (outside
        // the lock) is what normally keeps this from happening.
        UINT flags = dev->shared ? DXGI_PRESENT_DO_NOT_WAIT : 0;
        HRESULT hr = dx_present_once(dev, vsync, flags);
        for (int tries = 0; hr == DXGI_ERROR_WAS_STILL_DRAWING && tries < 250; tries++) {
            dx_unlock(dev);
            if (tries < 16) SwitchToThread(); else Sleep(1);
            dx_lock(dev);
            hr = dx_present_once(dev, vsync, flags);
        }
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
            OutputDebugStringA("D3D11: Present still busy after retries, dropping the frame\n");
        }
    }
    // Leave nothing of this surface bound on the shared context: the next
    // surface to lock it must not keep our resources alive or draw with
    // our state.
    if (dev->shared) ID3D11DeviceContext_ClearState(dev->context);
    dx_unlock(dev);
}

void* dx_get_swap_chain(DxDevice* dev) {
    if (!dev || !dev->swap_chain) return NULL;
    // Return IDXGISwapChain1* via QueryInterface
    IDXGISwapChain1* sc1 = NULL;
    HRESULT hr = IDXGISwapChain_QueryInterface(dev->swap_chain, &IID_IDXGISwapChain1, (void**)&sc1);
    if (FAILED(hr)) return NULL;
    // Release the extra ref — caller borrows, does NOT own
    IDXGISwapChain1_Release(sc1);
    return sc1;
}

void dx_clear(DxDevice* dev, float r, float g, float b, float a) {
    if (!dev || !dev->backbuffer_rtv) return;
    float color[4] = { r, g, b, a };
    __try {
        ID3D11DeviceContext_ClearRenderTargetView(dev->context, dev->backbuffer_rtv, color);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        OutputDebugStringA("D3D11: CRASH in Clear!\n");
    }
}

void dx_set_viewport(DxDevice* dev, uint32_t width, uint32_t height) {
    if (!dev) return;
    D3D11_VIEWPORT vp = { 0, 0, (float)width, (float)height, 0.0f, 1.0f };
    __try {
        ID3D11DeviceContext_RSSetViewports(dev->context, 1, &vp);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        OutputDebugStringA("D3D11: CRASH in SetViewport!\n");
    }
}

void dx_bind_backbuffer(DxDevice* dev) {
    if (!dev) return;
    __try {
        ID3D11DeviceContext_OMSetRenderTargets(dev->context, 1, &dev->backbuffer_rtv, NULL);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        OutputDebugStringA("D3D11: CRASH in BindBackbuffer!\n");
    }
}

void dx_set_blend_enabled(DxDevice* dev, bool enabled) {
    if (!dev) return;
    float blend_factor[4] = { 0, 0, 0, 0 };
    __try {
        ID3D11DeviceContext_OMSetBlendState(dev->context, enabled ? dev->blend_on : dev->blend_off, blend_factor, 0xFFFFFFFF);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        OutputDebugStringA("D3D11: CRASH in SetBlend!\n");
    }
}

void dx_clear_shader_resources(DxDevice* dev) {
    if (!dev) return;
    __try {
        ID3D11ShaderResourceView* nullSRVs[8] = {0};
        ID3D11DeviceContext_VSSetShaderResources(dev->context, 0, 8, nullSRVs);
        ID3D11DeviceContext_PSSetShaderResources(dev->context, 0, 8, nullSRVs);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        OutputDebugStringA("D3D11: CRASH in ClearShaderResources!\n");
    }
}

void dx_ensure_default_sampler(DxDevice* dev) {
    if (!dev) return;
    // Create once per device, but always re-bind — pipeline state changes can unbind it.
    if (!dev->default_sampler) {
        D3D11_SAMPLER_DESC sd = {0};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        ID3D11Device_CreateSamplerState(dev->device, &sd, &dev->default_sampler);
    }
    if (dev->default_sampler) {
        ID3D11DeviceContext_PSSetSamplers(dev->context, 0, 1, &dev->default_sampler);
    }
}

void dx_get_backbuffer_size(DxDevice* dev, uint32_t* width, uint32_t* height) {
    if (!dev) { *width = 0; *height = 0; return; }
    *width = dev->bb_width;
    *height = dev->bb_height;
}

// --- Buffer ---

struct DxBuffer {
    ID3D11Buffer* buffer;
    ID3D11ShaderResourceView* srv;  // For structured buffers
    uint32_t byte_size;
};

DxBuffer* dx_create_buffer(DxDevice* dev, uint32_t bind_flags, uint32_t byte_size) {
    if (!dev) return NULL;
    DxBuffer* buf = (DxBuffer*)calloc(1, sizeof(DxBuffer));
    if (!buf) return NULL;
    buf->byte_size = byte_size;

    D3D11_BUFFER_DESC bd = {0};
    bd.ByteWidth = byte_size;
    bd.BindFlags = bind_flags;
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    // No initial data — caller fills via dx_update_buffer (Map/Unmap).
    // See the header for why we removed the initial_data parameter.
    HRESULT hr = ID3D11Device_CreateBuffer(dev->device, &bd, NULL, &buf->buffer);
    if (FAILED(hr)) { free(buf); return NULL; }

    return buf;
}

void dx_destroy_buffer(DxBuffer* buf) {
    if (!buf) return;
    if (buf->srv) ID3D11ShaderResourceView_Release(buf->srv);
    if (buf->buffer) ID3D11Buffer_Release(buf->buffer);
    free(buf);
}

void dx_update_buffer(DxDevice* dev, DxBuffer* buf, const void* data, uint32_t byte_size) {
    if (!dev || !buf || !data) return;
    __try {
        D3D11_MAPPED_SUBRESOURCE mapped;
        HRESULT hr = ID3D11DeviceContext_Map(dev->context, (ID3D11Resource*)buf->buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
        if (SUCCEEDED(hr)) {
            memcpy(mapped.pData, data, byte_size < buf->byte_size ? byte_size : buf->byte_size);
            ID3D11DeviceContext_Unmap(dev->context, (ID3D11Resource*)buf->buffer, 0);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        OutputDebugStringA("D3D11: CRASH in UpdateBuffer! Caught by SEH.\n");
    }
}

void dx_bind_vertex_buffer(DxDevice* dev, DxBuffer* buf, uint32_t stride, uint32_t slot) {
    if (!dev || !buf) return;
    UINT offset = 0;
    ID3D11DeviceContext_IASetVertexBuffers(dev->context, slot, 1, &buf->buffer, &stride, &offset);
}

void dx_bind_constant_buffer(DxDevice* dev, DxBuffer* buf, uint32_t slot, bool vs, bool ps) {
    if (!dev || !buf) return;
    if (vs) ID3D11DeviceContext_VSSetConstantBuffers(dev->context, slot, 1, &buf->buffer);
    if (ps) ID3D11DeviceContext_PSSetConstantBuffers(dev->context, slot, 1, &buf->buffer);
}

void dx_bind_srv_buffer(DxDevice* dev, DxBuffer* buf, uint32_t slot, uint32_t element_size) {
    if (!dev || !buf) return;
    // Create SRV if not exists
    if (!buf->srv) {
        D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc = {0};
        srv_desc.Format = DXGI_FORMAT_R32_UINT;
        srv_desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        srv_desc.Buffer.FirstElement = 0;
        srv_desc.Buffer.NumElements = buf->byte_size / (element_size ? element_size : 4);
        ID3D11Device_CreateShaderResourceView(dev->device, (ID3D11Resource*)buf->buffer, &srv_desc, &buf->srv);
    }
    if (buf->srv) {
        ID3D11DeviceContext_VSSetShaderResources(dev->context, slot, 1, &buf->srv);
        ID3D11DeviceContext_PSSetShaderResources(dev->context, slot, 1, &buf->srv);
    }
}

// --- Texture ---

struct DxTexture {
    ID3D11Texture2D* texture;
    ID3D11ShaderResourceView* srv;
    uint32_t width;
    uint32_t height;
    DXGI_FORMAT format;
};

DxTexture* dx_create_texture(DxDevice* dev, uint32_t width, uint32_t height, uint32_t format, const void* data, uint32_t data_len) {
    if (!dev) return NULL;

    // Defensive length check that mirrors `Texture.planTextureUpload` on
    // the Zig side. The Zig wrapper validates first and refuses to call
    // us on mismatch, so reaching this branch from in-tree code means a
    // bug; we still bail out instead of letting D3D11 over-read.
    DXGI_FORMAT dxgi_format = (DXGI_FORMAT)format;
    uint32_t bpp = (dxgi_format == DXGI_FORMAT_R8_UNORM) ? 1 : 4;
    if (data) {
        // u64 to avoid the same overflow trap planTextureUpload guards.
        uint64_t required = (uint64_t)width * (uint64_t)height * (uint64_t)bpp;
        if ((uint64_t)data_len < required) {
            char buf[256];
            sprintf(buf, "D3D11: dx_create_texture rejected: %ux%u format=%u needs %llu bytes, got %u\n",
                width, height, format, (unsigned long long)required, data_len);
            OutputDebugStringA(buf);
            return NULL;
        }
    }

    DxTexture* tex = (DxTexture*)calloc(1, sizeof(DxTexture));
    if (!tex) return NULL;
    tex->width = width;
    tex->height = height;
    tex->format = dxgi_format;

    D3D11_TEXTURE2D_DESC td = {0};
    td.Width = width;
    td.Height = height;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = tex->format;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA sd = { .pSysMem = data, .SysMemPitch = width * bpp };
    HRESULT hr = ID3D11Device_CreateTexture2D(dev->device, &td, data ? &sd : NULL, &tex->texture);
    if (FAILED(hr)) { free(tex); return NULL; }

    D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc = {0};
    srv_desc.Format = tex->format;
    srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srv_desc.Texture2D.MipLevels = 1;
    ID3D11Device_CreateShaderResourceView(dev->device, (ID3D11Resource*)tex->texture, &srv_desc, &tex->srv);

    return tex;
}

void dx_destroy_texture(DxTexture* tex) {
    if (!tex) return;
    if (tex->srv) ID3D11ShaderResourceView_Release(tex->srv);
    if (tex->texture) ID3D11Texture2D_Release(tex->texture);
    free(tex);
}

void dx_update_texture_region(DxDevice* dev, DxTexture* tex, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const void* data, uint32_t data_len) {
    if (!dev || !tex || !data) return;
    uint32_t bpp = (tex->format == DXGI_FORMAT_R8_UNORM) ? 1 : 4;

    // Same defensive length check as dx_create_texture. UpdateSubresource
    // reads `h * (w * bpp)` bytes from `data`; a too-short buffer crashes
    // the NVIDIA driver inside Present rather than here.
    uint64_t required = (uint64_t)w * (uint64_t)h * (uint64_t)bpp;
    if ((uint64_t)data_len < required) {
        char buf[256];
        sprintf(buf, "D3D11: dx_update_texture_region rejected: %ux%u bpp=%u needs %llu bytes, got %u\n",
            w, h, bpp, (unsigned long long)required, data_len);
        OutputDebugStringA(buf);
        return;
    }

    D3D11_BOX box = { x, y, 0, x + w, y + h, 1 };
    __try {
        ID3D11DeviceContext_UpdateSubresource(dev->context, (ID3D11Resource*)tex->texture, 0, &box, data, w * bpp, 0);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        char buf[256];
        sprintf(buf, "D3D11: CRASH in UpdateSubresource! tex=%p region=(%u,%u,%u,%u) bpp=%u data=%p\n",
            (void*)tex->texture, x, y, w, h, bpp, data);
        OutputDebugStringA(buf);
    }
}

void dx_bind_texture(DxDevice* dev, DxTexture* tex, uint32_t slot) {
    if (!dev || !tex || !tex->srv) return;
    ID3D11DeviceContext_PSSetShaderResources(dev->context, slot, 1, &tex->srv);
}

// --- Sampler ---

struct DxSampler {
    ID3D11SamplerState* state;
};

DxSampler* dx_create_sampler(DxDevice* dev, uint32_t filter, uint32_t address_mode) {
    if (!dev) return NULL;
    DxSampler* samp = (DxSampler*)calloc(1, sizeof(DxSampler));
    if (!samp) return NULL;

    D3D11_SAMPLER_DESC sd = {0};
    sd.Filter = (D3D11_FILTER)filter;
    sd.AddressU = (D3D11_TEXTURE_ADDRESS_MODE)address_mode;
    sd.AddressV = sd.AddressU;
    sd.AddressW = sd.AddressU;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11Device_CreateSamplerState(dev->device, &sd, &samp->state);

    return samp;
}

void dx_destroy_sampler(DxSampler* samp) {
    if (!samp) return;
    if (samp->state) ID3D11SamplerState_Release(samp->state);
    free(samp);
}

void dx_bind_sampler(DxDevice* dev, DxSampler* samp, uint32_t slot) {
    if (!dev || !samp) return;
    ID3D11DeviceContext_PSSetSamplers(dev->context, slot, 1, &samp->state);
}

// --- Pipeline ---

struct DxPipeline {
    ID3D11VertexShader* vs;
    ID3D11PixelShader* ps;
    ID3D11InputLayout* input_layout;
};

DxPipeline* dx_create_pipeline(DxDevice* dev, const void* vs_bytecode, uint32_t vs_size,
                                const void* ps_bytecode, uint32_t ps_size,
                                const void* input_desc, uint32_t input_count) {
    if (!dev) return NULL;
    DxPipeline* pipe = (DxPipeline*)calloc(1, sizeof(DxPipeline));
    if (!pipe) return NULL;

    ID3D11Device_CreateVertexShader(dev->device, vs_bytecode, vs_size, NULL, &pipe->vs);
    ID3D11Device_CreatePixelShader(dev->device, ps_bytecode, ps_size, NULL, &pipe->ps);

    if (input_desc && input_count > 0) {
        ID3D11Device_CreateInputLayout(dev->device, (const D3D11_INPUT_ELEMENT_DESC*)input_desc,
            input_count, vs_bytecode, vs_size, &pipe->input_layout);
    }

    return pipe;
}

void dx_destroy_pipeline(DxPipeline* pipe) {
    if (!pipe) return;
    if (pipe->input_layout) ID3D11InputLayout_Release(pipe->input_layout);
    if (pipe->ps) ID3D11PixelShader_Release(pipe->ps);
    if (pipe->vs) ID3D11VertexShader_Release(pipe->vs);
    free(pipe);
}

void dx_bind_pipeline(DxDevice* dev, DxPipeline* pipe) {
    if (!dev || !pipe) return;
    ID3D11DeviceContext_VSSetShader(dev->context, pipe->vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(dev->context, pipe->ps, NULL, 0);
    ID3D11DeviceContext_IASetInputLayout(dev->context, pipe->input_layout); // NULL is OK for vertex-less draws
    // Re-bind default sampler — shader switch can invalidate sampler state
    if (dev->default_sampler) {
        ID3D11DeviceContext_PSSetSamplers(dev->context, 0, 1, &dev->default_sampler);
    }
}

// The pipeline slots for `dev`: the shared device's (used under its
// lock, inside a frame) or the surface's own.
static DxPipeline** dx_pipeline_slots(DxDevice* dev) {
    return dev->shared ? dev->shared->pipelines : dev->pipelines;
}

DxPipeline* dx_cached_pipeline(DxDevice* dev, uint32_t id) {
    if (!dev || id >= DX_MAX_PIPELINES) return NULL;
    return dx_pipeline_slots(dev)[id];
}

void dx_cache_pipeline(DxDevice* dev, uint32_t id, DxPipeline* pipe) {
    if (!dev || id >= DX_MAX_PIPELINES) return;
    DxPipeline** slots = dx_pipeline_slots(dev);
    if (slots[id] && slots[id] != pipe) {
        dx_destroy_pipeline(slots[id]);
    }
    slots[id] = pipe;
}

// --- Render Target ---

struct DxRenderTarget {
    ID3D11Texture2D* texture;
    ID3D11RenderTargetView* rtv;
    ID3D11ShaderResourceView* srv;
    uint32_t width;
    uint32_t height;
};

DxRenderTarget* dx_create_render_target(DxDevice* dev, uint32_t width, uint32_t height, uint32_t format) {
    if (!dev) return NULL;
    DxRenderTarget* rt = (DxRenderTarget*)calloc(1, sizeof(DxRenderTarget));
    if (!rt) return NULL;
    rt->width = width;
    rt->height = height;

    D3D11_TEXTURE2D_DESC td = {0};
    td.Width = width;
    td.Height = height;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = (DXGI_FORMAT)format;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ID3D11Device_CreateTexture2D(dev->device, &td, NULL, &rt->texture);

    if (rt->texture) {
        ID3D11Device_CreateRenderTargetView(dev->device, (ID3D11Resource*)rt->texture, NULL, &rt->rtv);

        D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc = {0};
        srv_desc.Format = td.Format;
        srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srv_desc.Texture2D.MipLevels = 1;
        ID3D11Device_CreateShaderResourceView(dev->device, (ID3D11Resource*)rt->texture, &srv_desc, &rt->srv);
    }

    return rt;
}

void dx_destroy_render_target(DxRenderTarget* rt) {
    if (!rt) return;
    if (rt->srv) ID3D11ShaderResourceView_Release(rt->srv);
    if (rt->rtv) ID3D11RenderTargetView_Release(rt->rtv);
    if (rt->texture) ID3D11Texture2D_Release(rt->texture);
    free(rt);
}

void dx_bind_render_target(DxDevice* dev, DxRenderTarget* rt) {
    if (!dev || !rt) return;
    ID3D11DeviceContext_OMSetRenderTargets(dev->context, 1, &rt->rtv, NULL);
}

// --- Draw ---

void dx_draw(DxDevice* dev, uint32_t vertex_count, uint32_t start, uint32_t topology) {
    if (!dev) return;
    __try {
        ID3D11DeviceContext_IASetPrimitiveTopology(dev->context, (D3D11_PRIMITIVE_TOPOLOGY)topology);
        ID3D11DeviceContext_Draw(dev->context, vertex_count, start);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        OutputDebugStringA("D3D11: CRASH in Draw! Caught by SEH.\n");
    }
}

void dx_draw_instanced(DxDevice* dev, uint32_t vertex_count, uint32_t instance_count,
                        uint32_t start_vertex, uint32_t start_instance, uint32_t topology) {
    if (!dev) return;
    __try {
        ID3D11DeviceContext_IASetPrimitiveTopology(dev->context, (D3D11_PRIMITIVE_TOPOLOGY)topology);
        ID3D11DeviceContext_DrawInstanced(dev->context, vertex_count, instance_count, start_vertex, start_instance);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        OutputDebugStringA("D3D11: CRASH in DrawInstanced! Caught by SEH.\n");
    }
}

// Shader compilation removed — using precompiled CSO blobs instead.

// Create pipeline with BgImage vertex input layout
DxPipeline* dx_create_bg_image_pipeline(DxDevice* dev, const void* vs_bytecode, uint32_t vs_size,
                                         const void* ps_bytecode, uint32_t ps_size) {
    if (!dev) return NULL;
    D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"OPACITY", 0, DXGI_FORMAT_R32_FLOAT, 0, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"INFO",    0, DXGI_FORMAT_R8_UINT,   0, 4, D3D11_INPUT_PER_INSTANCE_DATA, 1},
    };
    return dx_create_pipeline(dev, vs_bytecode, vs_size, ps_bytecode, ps_size,
                              layout, sizeof(layout) / sizeof(layout[0]));
}

// Create pipeline with Image vertex input layout
DxPipeline* dx_create_image_pipeline(DxDevice* dev, const void* vs_bytecode, uint32_t vs_size,
                                      const void* ps_bytecode, uint32_t ps_size) {
    if (!dev) return NULL;
    D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"GRID_POS",    0, DXGI_FORMAT_R32G32_FLOAT,       0,  0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"CELL_OFFSET", 0, DXGI_FORMAT_R32G32_FLOAT,       0,  8, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"SOURCE_RECT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"DEST_SIZE",   0, DXGI_FORMAT_R32G32_FLOAT,       0, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1},
    };
    return dx_create_pipeline(dev, vs_bytecode, vs_size, ps_bytecode, ps_size,
                              layout, sizeof(layout) / sizeof(layout[0]));
}

// Create pipeline with CellText vertex input layout
// Matches the VSInput struct in cell_text.hlsl and CellText in shaders.zig
DxPipeline* dx_create_cell_text_pipeline(DxDevice* dev, const void* vs_bytecode, uint32_t vs_size,
                                          const void* ps_bytecode, uint32_t ps_size) {
    if (!dev) return NULL;

    D3D11_INPUT_ELEMENT_DESC layout[] = {
        // glyph_pos: uint2, offset 0
        {"GLYPH_POS",    0, DXGI_FORMAT_R32G32_UINT,    0,  0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        // glyph_size: uint2, offset 8
        {"GLYPH_SIZE",   0, DXGI_FORMAT_R32G32_UINT,    0,  8, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        // bearings: int2 (i16x2), offset 16
        {"BEARINGS",     0, DXGI_FORMAT_R16G16_SINT,    0, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        // grid_pos: uint2 (u16x2), offset 20
        {"GRID_POS",     0, DXGI_FORMAT_R16G16_UINT,    0, 20, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        // color: uint4 (u8x4), offset 24
        {"COLOR",        0, DXGI_FORMAT_R8G8B8A8_UINT,  0, 24, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        // atlas: uint (u8), offset 28
        {"ATLAS",        0, DXGI_FORMAT_R8_UINT,         0, 28, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        // glyph_bools: uint (u8), offset 29
        {"GLYPH_BOOLS",  0, DXGI_FORMAT_R8_UINT,         0, 29, D3D11_INPUT_PER_INSTANCE_DATA, 1},
    };

    return dx_create_pipeline(dev, vs_bytecode, vs_size, ps_bytecode, ps_size,
                              layout, sizeof(layout) / sizeof(layout[0]));
}

// --- DirectComposition visibility ---

void dx_set_visible(DxDevice* dev, bool visible) {
    if (!dev || !dev->dcomp_target) return;
    IDCompositionTarget_SetRoot(dev->dcomp_target, visible ? dev->dcomp_visual : NULL);
    IDCompositionDevice_Commit(dev->dcomp_device);
}

void dx_wait_frame_latency(DxDevice* dev) {
    if (!dev || !dev->frame_latency_waitable) return;
    // Auto-reset event: only wait if a Present has signaled it.
    // Otherwise we'd block until timeout, causing visible stalls.
    if (!dev->wait_for_presentation) return;
    WaitForSingleObjectEx(dev->frame_latency_waitable, 100, TRUE);
    dev->wait_for_presentation = false;
}

