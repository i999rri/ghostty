const std = @import("std");
const global = @import("../../global.zig");
const DirectX = @import("../DirectX.zig");
const dx = DirectX.dx;

const Self = @This();

pub const Options = struct {
    vertex_fn: [:0]const u8,
    fragment_fn: [:0]const u8,
    vertex_attributes: ?type = null,
    step_fn: StepFunction = .per_vertex,
    blending_enabled: bool = true,

    pub const StepFunction = enum {
        constant,
        per_vertex,
        per_instance,
    };
};

handle: ?*dx.DxPipeline = null,
blending_enabled: bool = true,
id: u8 = 0,
layout_type: LayoutType = .none,

const LayoutType = enum { none, cell_text, bg_image, image };

// --- Global source registry (comptime HLSL, deduplicated by pointer) ---

const MAX_SOURCES = 16;

const SourceEntry = struct {
    vs: ?[*]const u8 = null,
    vs_len: u32 = 0,
    ps: ?[*]const u8 = null,
    ps_len: u32 = 0,
};

var sources: [MAX_SOURCES]SourceEntry = @splat(.{});
var next_id: u8 = 1;

// --- Pipeline handles ---
// Each device owns the pipelines compiled against it (see
// dx_cached_pipeline in d3d11_impl.h), so a handle can never outlive its
// device and there is no limit on how many surfaces exist at once.
//
// `sources`, `next_id` and `blob_cache` are shared by every renderer
// thread (one per surface), so all access to them must hold
// `pipeline_mutex`. The per-device cache needs no lock of its own: a
// surface's own device is only used by its render thread, and the shared
// device's cache is only used inside a frame, under the shared lock.

comptime {
    if (MAX_SOURCES != dx.DX_MAX_PIPELINES) @compileError("MAX_SOURCES must match DX_MAX_PIPELINES");
}

var pipeline_mutex: std.Io.Mutex = .init;

// --- Compiled shader blob cache (device-independent) ---
// D3DCompile output is the same regardless of device, so we cache it
// per source ID to avoid recompilation when creating new tabs/surfaces.

const BlobCache = struct {
    vs_bytecode: ?[*]const u8 = null,
    vs_size: u32 = 0,
    ps_bytecode: ?[*]const u8 = null,
    ps_size: u32 = 0,
};

var blob_cache: [MAX_SOURCES]BlobCache = @splat(.{});

/// Seed the blob cache with precompiled CSO data.
/// This must be called after storeSource so self.id is set.
pub fn seedBlobCache(self: *const Self, vs_cso: []const u8, ps_cso: []const u8) void {
    if (self.id == 0 or self.id >= MAX_SOURCES) return;
    pipeline_mutex.lockUncancelable(global.io());
    defer pipeline_mutex.unlock(global.io());
    const cache = &blob_cache[self.id];
    cache.vs_bytecode = vs_cso.ptr;
    cache.vs_size = @intCast(vs_cso.len);
    cache.ps_bytecode = ps_cso.ptr;
    cache.ps_size = @intCast(ps_cso.len);
}

pub fn init(comptime VertexAttributes: ?type, opts: Options) !Self {
    const shaders_mod = @import("shaders.zig");
    const lt: LayoutType = if (VertexAttributes) |VA| blk: {
        if (VA == shaders_mod.CellText) break :blk .cell_text;
        if (VA == shaders_mod.BgImage) break :blk .bg_image;
        if (VA == shaders_mod.Image) break :blk .image;
        break :blk .none;
    } else .none;
    return .{
        .blending_enabled = opts.blending_enabled,
        .layout_type = lt,
    };
}

/// Register HLSL source. Deduplicates by pointer identity.
pub fn storeSource(self: *Self, vs_source: []const u8, ps_source: []const u8) void {
    pipeline_mutex.lockUncancelable(global.io());
    defer pipeline_mutex.unlock(global.io());
    // Check if already registered (comptime pointers are stable).
    var i: u8 = 1;
    while (i < next_id) : (i += 1) {
        if (sources[i].vs == vs_source.ptr and sources[i].ps == ps_source.ptr) {
            self.id = i;
            return;
        }
    }
    const id = next_id;
    next_id += 1;
    self.id = id;
    sources[id] = .{
        .vs = vs_source.ptr,
        .vs_len = @intCast(vs_source.len),
        .ps = ps_source.ptr,
        .ps_len = @intCast(ps_source.len),
    };
}

/// Get or create the pipeline for the given device. The device caches
/// it and destroys it in dx_destroy.
pub fn getHandle(self: Self, device: ?*dx.DxDevice) ?*dx.DxPipeline {
    if (self.id == 0 or self.id >= MAX_SOURCES) return null;
    const dev = device orelse return null;

    if (dx.dx_cached_pipeline(dev, self.id)) |h| return h;

    // Use precompiled shader blobs (CSO). No runtime D3DCompile.
    const cache: BlobCache = cache: {
        pipeline_mutex.lockUncancelable(global.io());
        defer pipeline_mutex.unlock(global.io());
        break :cache blob_cache[self.id];
    };
    const vs_bytecode = cache.vs_bytecode orelse return null;
    const vs_size = cache.vs_size;
    const ps_bytecode = cache.ps_bytecode orelse return null;
    const ps_size = cache.ps_size;

    const h = switch (self.layout_type) {
        .cell_text => dx.dx_create_cell_text_pipeline(dev, @ptrCast(@constCast(vs_bytecode)), vs_size, @ptrCast(@constCast(ps_bytecode)), ps_size),
        .bg_image => dx.dx_create_bg_image_pipeline(dev, @ptrCast(@constCast(vs_bytecode)), vs_size, @ptrCast(@constCast(ps_bytecode)), ps_size),
        .image => dx.dx_create_image_pipeline(dev, @ptrCast(@constCast(vs_bytecode)), vs_size, @ptrCast(@constCast(ps_bytecode)), ps_size),
        .none => dx.dx_create_pipeline(dev, @ptrCast(@constCast(vs_bytecode)), vs_size, @ptrCast(@constCast(ps_bytecode)), ps_size, null, 0),
    };
    dx.dx_cache_pipeline(dev, self.id, h);
    return h;
}

pub fn deinit(self: *const Self) void {
    // No-op: the device owns the pipelines compiled against it and
    // frees them in dx_destroy. Shaders.deinit still calls this
    // generically across backends.
    _ = self;
}
