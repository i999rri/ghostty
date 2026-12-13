// D3D11 implementation wrapper - C API for Zig consumption
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>

typedef struct DxDevice DxDevice;

// The adapter the app renders on. It is named by LUID rather than held
// as an IDXGIAdapter so that each render thread can open it again from
// its own DXGI factory.
typedef struct DxAdapter {
    uint32_t luid_low;
    int32_t luid_high;
    uint32_t vendor_id;
    uint32_t device_id;
    uint64_t dedicated_video_memory;
    char description[256]; // UTF-8, NUL-terminated
} DxAdapter;

// Describe the adapter D3D11 uses by default, the first one DXGI
// enumerates. Returns false when DXGI reports no adapter.
bool dx_query_default_adapter(DxAdapter* out);

// The app-wide D3D11 device shared by every surface. It is created
// without SINGLETHREADED and with multithread protection, and it owns
// the lock that every immediate-context and DXGI call takes. Returns NULL
// on failure; callers then fall back to per-surface devices.
typedef struct DxShared DxShared;
DxShared* dx_shared_create(const DxAdapter* adapter);
// Call only after every surface created on it is destroyed.
void dx_shared_destroy(DxShared* shared);
// True when GHOSTTY_D3D11_DEVICE=per-surface asks for the fallback.
bool dx_shared_disabled(void);

// Per-surface creation. With `shared` the surface renders with the shared
// device; with NULL it creates its own device on `adapter` (NULL, or an
// adapter that is gone, falls back to the default adapter).
DxDevice* dx_create(void* hwnd, const DxAdapter* adapter, DxShared* shared,
                    uint32_t width, uint32_t height);
// Create device from externally-owned swap chain (for SwapChainPanel).
// The device/swap_chain are borrowed — caller retains ownership.
DxDevice* dx_create_from_swap_chain(void* d3d_device, void* swap_chain, uint32_t width, uint32_t height);
// Create device + swap chain bound to a DComposition surface handle
// (Windows Terminal pattern). MUST be called from the thread that will own
// the device (typically the renderer thread). Uses SINGLETHREADED so the
// driver skips internal locking — matches WT's tested code path.
// The caller must have already bound the handle to a SwapChainPanel via
// ISwapChainPanelNative2::SetSwapChainHandle on the UI thread.
// Surface handle ownership: the caller still owns it; we don't CloseHandle.
DxDevice* dx_create_for_composition_surface(void* surface_handle, const DxAdapter* adapter,
                                            DxShared* shared, uint32_t width, uint32_t height);
// Destroy the device, its swap chain and every pipeline cached on it.
// Call it on the render thread that created the device, after the
// renderer has released its buffers and textures.
void dx_destroy(DxDevice* dev);

// Swap chain
void dx_resize(DxDevice* dev, uint32_t width, uint32_t height);
// Bracket one frame. dx_frame_begin takes the shared device's lock (wait
// on the frame latency waitable before it, not inside); every context
// call of the frame happens between the two. dx_frame_end presents when
// `present` is set, clears the context state and releases the lock.
void dx_frame_begin(DxDevice* dev);
// Take the shared device's lock outside a frame, around a callback that
// makes DXGI calls on the surface's swap chain. No-op without sharing.
void dx_surface_lock(DxDevice* dev);
void dx_surface_unlock(DxDevice* dev);
void dx_frame_end(DxDevice* dev, bool present, bool vsync);
// Returns the IDXGISwapChain1* for SwapChainPanel integration.
// Caller must NOT release — ownership stays with DxDevice.
void* dx_get_swap_chain(DxDevice* dev);

// Frame operations
void dx_clear(DxDevice* dev, float r, float g, float b, float a);
void dx_set_viewport(DxDevice* dev, uint32_t width, uint32_t height);

// Buffer operations
typedef struct DxBuffer DxBuffer;
// Create a GPU buffer of `byte_size` bytes with no initial data. Callers
// fill the buffer separately via `dx_update_buffer`. The previous variant
// of this function accepted an `initial_data` pointer that the driver
// memcpy'd `byte_size` bytes from — trivial to misuse when the caller's
// data was shorter than the requested buffer (the driver then OOB-read
// into an unmapped page, AVing inside nvwgf2umx.dll). Removing the
// parameter makes that bug class impossible to express.
DxBuffer* dx_create_buffer(DxDevice* dev, uint32_t bind_flags, uint32_t byte_size);
void dx_destroy_buffer(DxBuffer* buf);
void dx_update_buffer(DxDevice* dev, DxBuffer* buf, const void* data, uint32_t byte_size);
void dx_bind_vertex_buffer(DxDevice* dev, DxBuffer* buf, uint32_t stride, uint32_t slot);
void dx_bind_constant_buffer(DxDevice* dev, DxBuffer* buf, uint32_t slot, bool vs, bool ps);
void dx_bind_srv_buffer(DxDevice* dev, DxBuffer* buf, uint32_t slot, uint32_t element_size);

// Texture operations
//
// `data_len` is the length of the buffer pointed to by `data` in bytes.
// The C side asserts `data_len >= height * width * bpp(format)` before
// passing the pointer to D3D11; the same check happens (with typed errors)
// in `Texture.planTextureUpload`. Without it D3D11 walks past the end of
// the buffer when uploading and can AV in `nvwgf2umx.dll` — same bug
// class as the buffer over-read fixed in 85e6e936b.
typedef struct DxTexture DxTexture;
DxTexture* dx_create_texture(DxDevice* dev, uint32_t width, uint32_t height,
                              uint32_t format, const void* data, uint32_t data_len);
void dx_destroy_texture(DxTexture* tex);
void dx_update_texture_region(DxDevice* dev, DxTexture* tex,
                               uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                               const void* data, uint32_t data_len);
void dx_bind_texture(DxDevice* dev, DxTexture* tex, uint32_t slot);

// Sampler
typedef struct DxSampler DxSampler;
DxSampler* dx_create_sampler(DxDevice* dev, uint32_t filter, uint32_t address_mode);
void dx_destroy_sampler(DxSampler* samp);
void dx_bind_sampler(DxDevice* dev, DxSampler* samp, uint32_t slot);

// Shader / Pipeline
typedef struct DxPipeline DxPipeline;
DxPipeline* dx_create_pipeline(DxDevice* dev, const void* vs_bytecode, uint32_t vs_size,
                                const void* ps_bytecode, uint32_t ps_size,
                                const void* input_desc, uint32_t input_count);
void dx_destroy_pipeline(DxPipeline* pipe);
void dx_bind_pipeline(DxDevice* dev, DxPipeline* pipe);

// Per-device pipeline cache, indexed by the pipeline's source id. A
// pipeline's shaders belong to the device that compiled them, so the
// device owns its pipelines and dx_destroy frees them with it.
#define DX_MAX_PIPELINES 16
DxPipeline* dx_cached_pipeline(DxDevice* dev, uint32_t id);
void dx_cache_pipeline(DxDevice* dev, uint32_t id, DxPipeline* pipe);

// Draw
void dx_draw(DxDevice* dev, uint32_t vertex_count, uint32_t start, uint32_t topology);
void dx_draw_instanced(DxDevice* dev, uint32_t vertex_count, uint32_t instance_count, uint32_t start_vertex, uint32_t start_instance, uint32_t topology);

// Render target
typedef struct DxRenderTarget DxRenderTarget;
DxRenderTarget* dx_create_render_target(DxDevice* dev, uint32_t width, uint32_t height, uint32_t format);
void dx_destroy_render_target(DxRenderTarget* rt);
void dx_bind_render_target(DxDevice* dev, DxRenderTarget* rt);
void dx_bind_backbuffer(DxDevice* dev);

// Blend state
void dx_set_blend_enabled(DxDevice* dev, bool enabled);

// State management
void dx_clear_shader_resources(DxDevice* dev);
void dx_ensure_default_sampler(DxDevice* dev);

// Query
void dx_get_backbuffer_size(DxDevice* dev, uint32_t* width, uint32_t* height);

// Specialized pipeline creation with input layouts
DxPipeline* dx_create_bg_image_pipeline(DxDevice* dev, const void* vs_bytecode, uint32_t vs_size,
                                         const void* ps_bytecode, uint32_t ps_size);
DxPipeline* dx_create_image_pipeline(DxDevice* dev, const void* vs_bytecode, uint32_t vs_size,
                                      const void* ps_bytecode, uint32_t ps_size);
DxPipeline* dx_create_cell_text_pipeline(DxDevice* dev, const void* vs_bytecode, uint32_t vs_size,
                                          const void* ps_bytecode, uint32_t ps_size);

// DirectComposition visibility control (safe to call while renderer is active)
void dx_set_visible(DxDevice* dev, bool visible);

// Block until DXGI is ready for the next frame. Called at frame start to
// throttle CPU based on GPU/composition pace. No-op if the swap chain was
// not created with DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT.
void dx_wait_frame_latency(DxDevice* dev);

#ifdef __cplusplus
}
#endif
