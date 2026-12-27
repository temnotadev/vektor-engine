#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wingdi.h>
#ifdef small
#undef small
#endif
#ifdef near
#undef near
#endif
#ifdef far
#undef far
#endif
#endif

#include <NRD.h>
#include <NRI.h>
#include <Extensions/NRIHelper.h>
#include <Extensions/NRIWrapperVK.h>
#include <NRDIntegration.h>
#include <NRDIntegration.hpp>

#ifdef RTENGINE_HAS_DLSS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <sl.h>
#include <sl_dlss.h>
#include <sl_helpers_vk.h>
#include <sl_matrix_helpers.h>
#include <sl_security.h>
#ifdef small
#undef small
#endif
#ifdef near
#undef near
#endif
#ifdef far
#undef far
#endif
#endif

#include "world.hpp"
#include "rt_proxy.hpp"
#include "shader_compiler.hpp"

#define VK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { \
    std::fprintf(stderr, "Vulkan error %d at %s:%d (%s)\n", (int)r_, __FILE__, __LINE__, #x); std::abort(); } } while (0)


static VkDevice g_dev;
static VkPhysicalDevice g_pd;
static VkPhysicalDeviceMemoryProperties g_mem;
static VkCommandPool g_pool;
static VkQueue g_queue;

static PFN_vkCreateAccelerationStructureKHR pfnCreateAS;
static PFN_vkGetAccelerationStructureBuildSizesKHR pfnGetASSizes;
static PFN_vkCmdBuildAccelerationStructuresKHR pfnCmdBuildAS;
static PFN_vkGetAccelerationStructureDeviceAddressKHR pfnGetASAddr;

struct Buffer { VkBuffer buf = VK_NULL_HANDLE; VkDeviceMemory mem = VK_NULL_HANDLE; VkDeviceAddress addr = 0; void* map = nullptr; };
struct Image  { VkImage img = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; VkDeviceMemory mem = VK_NULL_HANDLE; };

struct UiGpuElement {
    float rect[4];
    float color[4];
    uint32_t meta[4];
    uint32_t chars[MAX_UI_TEXT_CHARS];
    uint32_t advances[MAX_UI_TEXT_CHARS];
};
static_assert(sizeof(UiGpuElement) == 560, "UiGpuElement must match the std430 UiElementGpu struct");
constexpr uint32_t UI_FONT_FIRST_CHAR = 32;
constexpr uint32_t UI_FONT_GLYPH_COUNT = 95;
constexpr uint32_t UI_FONT_WIDTH = 48;
constexpr uint32_t UI_FONT_HEIGHT = 48;
constexpr uint32_t UI_FONT_WORDS_PER_ROW = (UI_FONT_WIDTH + 3) / 4;
constexpr uint32_t UI_FONT_ATLAS_WORDS = UI_FONT_GLYPH_COUNT * UI_FONT_HEIGHT * UI_FONT_WORDS_PER_ROW;
struct WorldTextGpu {
    float origin[4];   // xyz = centre, w = line height (world units)
    float right[4];    // xyz = X axis, w = text width (font units)
    float up[4];       // xyz = Y axis, w = emission
    float color[4];
    uint32_t meta[4];  // x = char count, y = billboard, z = on top
    uint32_t chars[MAX_WORLD_TEXT_CHARS / 4];
};
static_assert(sizeof(WorldTextGpu) == 144, "WorldTextGpu must match the std430 WorldText struct");
struct WorldTextFrameData {
    uint32_t count;
    uint32_t padding[3];
    uint32_t advances[UI_FONT_GLYPH_COUNT + 1];
    WorldTextGpu texts[MAX_WORLD_TEXTS];
};
static_assert(offsetof(WorldTextFrameData, texts) == 400, "WorldTextFrameData must match the std430 UiBuffer tail");
struct UiGpuBuffer {
    uint32_t count;
    uint32_t padding[3];
    UiGpuElement elements[MAX_UI_ELEMENTS];
    uint32_t fontAtlas[UI_FONT_ATLAS_WORDS];
    WorldTextFrameData world;
};
struct UiGpuFrameData {
    uint32_t count;
    uint32_t fontEnabled;
    uint32_t padding[2];
    UiGpuElement elements[MAX_UI_ELEMENTS];
};
static_assert(offsetof(UiGpuFrameData, elements) == offsetof(UiGpuBuffer, elements),
              "UiGpuFrameData must match the GPU UiBuffer header");
static uint32_t g_uiFontAtlas[UI_FONT_ATLAS_WORDS];
static uint32_t g_uiFontAdvances[UI_FONT_GLYPH_COUNT];
static bool g_uiFontAtlasReady = false;

static bool buildUiFontAtlas() {
#ifdef _WIN32
    std::fill(std::begin(g_uiFontAtlas), std::end(g_uiFontAtlas), 0u);
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) {
        std::fprintf(stderr, "Segoe UI font unavailable: CreateCompatibleDC failed (%lu); using built-in font\n",
                     GetLastError());
        return false;
    }

    BITMAPINFO bitmapInfo{};
    bitmapInfo.bmiHeader.biSize = sizeof(bitmapInfo.bmiHeader);
    bitmapInfo.bmiHeader.biWidth = UI_FONT_WIDTH;
    bitmapInfo.bmiHeader.biHeight = -static_cast<LONG>(UI_FONT_HEIGHT);
    bitmapInfo.bmiHeader.biPlanes = 1;
    bitmapInfo.bmiHeader.biBitCount = 32;
    bitmapInfo.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &bitmapInfo, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!bitmap || !pixels) {
        std::fprintf(stderr, "Segoe UI font unavailable: CreateDIBSection failed (%lu); using built-in font\n",
                     GetLastError());
        if (bitmap) DeleteObject(bitmap);
        DeleteDC(dc);
        return false;
    }

    HFONT font = CreateFontA(-38, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                             DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
    if (!font) {
        std::fprintf(stderr, "Segoe UI font unavailable: CreateFontA failed (%lu); using built-in font\n",
                     GetLastError());
        DeleteObject(bitmap);
        DeleteDC(dc);
        return false;
    }

    HGDIOBJ previousBitmap = SelectObject(dc, bitmap);
    HGDIOBJ previousFont = SelectObject(dc, font);
    if (!previousBitmap || previousBitmap == HGDI_ERROR || !previousFont || previousFont == HGDI_ERROR) {
        std::fprintf(stderr, "Segoe UI font unavailable: SelectObject failed (%lu); using built-in font\n",
                     GetLastError());
        if (previousFont && previousFont != HGDI_ERROR) SelectObject(dc, previousFont);
        if (previousBitmap && previousBitmap != HGDI_ERROR) SelectObject(dc, previousBitmap);
        DeleteObject(font);
        DeleteObject(bitmap);
        DeleteDC(dc);
        return false;
    }

    TEXTMETRICA metrics{};
    if (!GetTextMetricsA(dc, &metrics)) {
        std::fprintf(stderr, "Segoe UI font unavailable: GetTextMetricsA failed (%lu); using built-in font\n",
                     GetLastError());
        SelectObject(dc, previousFont);
        SelectObject(dc, previousBitmap);
        DeleteObject(font);
        DeleteObject(bitmap);
        DeleteDC(dc);
        return false;
    }
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, static_cast<COLORREF>(0x00ffffffu));
    const int top = std::max(0, (static_cast<int>(UI_FONT_HEIGHT) - static_cast<int>(metrics.tmHeight)) / 2);
    auto* bitmapPixels = static_cast<uint32_t*>(pixels);
    for (uint32_t glyph = 0; glyph < UI_FONT_GLYPH_COUNT; ++glyph) {
        std::memset(bitmapPixels, 0, UI_FONT_WIDTH * UI_FONT_HEIGHT * sizeof(uint32_t));
        char character = static_cast<char>(UI_FONT_FIRST_CHAR + glyph);
        SIZE extent{};
        if (!GetTextExtentPoint32A(dc, &character, 1, &extent)) {
            std::fprintf(stderr, "Segoe UI font unavailable: failed to measure ASCII glyph %u (%lu); using built-in font\n",
                         UI_FONT_FIRST_CHAR + glyph, GetLastError());
            SelectObject(dc, previousFont);
            SelectObject(dc, previousBitmap);
            DeleteObject(font);
            DeleteObject(bitmap);
            DeleteDC(dc);
            std::fill(std::begin(g_uiFontAtlas), std::end(g_uiFontAtlas), 0u);
            return false;
        }
        g_uiFontAdvances[glyph] = static_cast<uint32_t>(std::max(1L, extent.cx));
        if (!TextOutA(dc, 0, top, &character, 1)) {
            std::fprintf(stderr, "Segoe UI font unavailable: failed to rasterize ASCII glyph %u (%lu); using built-in font\n",
                         UI_FONT_FIRST_CHAR + glyph, GetLastError());
            SelectObject(dc, previousFont);
            SelectObject(dc, previousBitmap);
            DeleteObject(font);
            DeleteObject(bitmap);
            DeleteDC(dc);
            std::fill(std::begin(g_uiFontAtlas), std::end(g_uiFontAtlas), 0u);
            return false;
        }

        for (uint32_t y = 0; y < UI_FONT_HEIGHT; ++y) {
            for (uint32_t x = 0; x < UI_FONT_WIDTH; ++x) {
                uint32_t pixel = bitmapPixels[y * UI_FONT_WIDTH + x];
                uint32_t coverage = std::max(std::max((pixel >> 16) & 0xffu, (pixel >> 8) & 0xffu), pixel & 0xffu);
                uint32_t wordIndex = (glyph * UI_FONT_HEIGHT + y) * UI_FONT_WORDS_PER_ROW + x / 4;
                g_uiFontAtlas[wordIndex] |= coverage << ((x % 4) * 8);
            }
        }
    }

    SelectObject(dc, previousFont);
    SelectObject(dc, previousBitmap);
    DeleteObject(font);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return true;
#else
    std::fprintf(stderr, "Segoe UI font unavailable on this platform; using built-in font\n");
    return false;
#endif
}


static uint32_t findMem(uint32_t bits, VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred = 0) {
    for (int pass = 0; pass < 2; ++pass) {
        VkMemoryPropertyFlags want = pass == 0 ? (required | preferred) : required;
        for (uint32_t i = 0; i < g_mem.memoryTypeCount; ++i)
            if ((bits & (1u << i)) && (g_mem.memoryTypes[i].propertyFlags & want) == want) return i;
    }
    std::fprintf(stderr, "no suitable memory type\n");
    std::abort();
}

static Buffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool hostVisible) {
    Buffer b;
    VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    ci.size = size;
    ci.usage = usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VK(vkCreateBuffer(g_dev, &ci, nullptr, &b.buf));

    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(g_dev, b.buf, &mr);
    VkMemoryAllocateFlagsInfo fi{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    fi.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.pNext = &fi;
    ai.allocationSize = mr.size;
    
    ai.memoryTypeIndex = hostVisible
        ? findMem(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                  VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)
        : findMem(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VK(vkAllocateMemory(g_dev, &ai, nullptr, &b.mem));
    VK(vkBindBufferMemory(g_dev, b.buf, b.mem, 0));

    VkBufferDeviceAddressInfo bi{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    bi.buffer = b.buf;
    b.addr = vkGetBufferDeviceAddress(g_dev, &bi);
    if (hostVisible) VK(vkMapMemory(g_dev, b.mem, 0, VK_WHOLE_SIZE, 0, &b.map));
    return b;
}

static void destroyBuffer(Buffer& b) {
    vkDestroyBuffer(g_dev, b.buf, nullptr);
    vkFreeMemory(g_dev, b.mem, nullptr);
    b = {};
}

static Image createImage(uint32_t w, uint32_t h, VkFormat fmt, VkImageUsageFlags extra = 0) {
    Image im;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = fmt;
    ci.extent = {w, h, 1};
    ci.mipLevels = 1; ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | extra;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VK(vkCreateImage(g_dev, &ci, nullptr, &im.img));

    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements(g_dev, im.img, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex = findMem(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VK(vkAllocateMemory(g_dev, &ai, nullptr, &im.mem));
    VK(vkBindImageMemory(g_dev, im.img, im.mem, 0));

    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = im.img; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = fmt;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VK(vkCreateImageView(g_dev, &vi, nullptr, &im.view));
    return im;
}

static VkCommandBuffer beginOnce() {
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = g_pool; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = 1;
    VkCommandBuffer cb;
    VK(vkAllocateCommandBuffers(g_dev, &ai, &cb));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK(vkBeginCommandBuffer(cb, &bi));
    return cb;
}
static void endOnce(VkCommandBuffer cb) {
    VK(vkEndCommandBuffer(cb));
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1; si.pCommandBuffers = &cb;
    VK(vkQueueSubmit(g_queue, 1, &si, VK_NULL_HANDLE));
    VK(vkQueueWaitIdle(g_queue));
    vkFreeCommandBuffers(g_dev, g_pool, 1, &cb);
}


struct Accel {
    VkAccelerationStructureKHR as = VK_NULL_HANDLE;
    Buffer storage, scratch;
    VkDeviceAddress scratchAddr = 0;
    VkAccelerationStructureTypeKHR type{};
};

static Accel createAccel(VkAccelerationStructureTypeKHR type, const VkAccelerationStructureGeometryKHR& geom,
                         uint32_t maxPrims, uint32_t scratchAlign) {
    Accel a;
    a.type = type;
    VkAccelerationStructureBuildGeometryInfoKHR bi{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    bi.type = type;
    bi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    bi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bi.geometryCount = 1;
    bi.pGeometries = &geom;
    VkAccelerationStructureBuildSizesInfoKHR si{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    pfnGetASSizes(g_dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bi, &maxPrims, &si);

    a.storage = createBuffer(si.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, false);
    VkAccelerationStructureCreateInfoKHR ci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    ci.buffer = a.storage.buf; ci.size = si.accelerationStructureSize; ci.type = type;
    VK(pfnCreateAS(g_dev, &ci, nullptr, &a.as));
    a.scratch = createBuffer(si.buildScratchSize + scratchAlign, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
    a.scratchAddr = (a.scratch.addr + scratchAlign - 1) & ~(VkDeviceAddress)(scratchAlign - 1);
    return a;
}

static void recordBuild(VkCommandBuffer cb, const Accel& a, VkAccelerationStructureGeometryKHR geom, uint32_t primCount) {
    if (a.type == VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR)
        geom.geometry.triangles.maxVertex = std::max(primCount * 3u, 1u) - 1u;
    VkAccelerationStructureBuildGeometryInfoKHR bi{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    bi.type = a.type;
    bi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    bi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bi.geometryCount = 1;
    bi.pGeometries = &geom;
    bi.dstAccelerationStructure = a.as;
    bi.scratchData.deviceAddress = a.scratchAddr;
    VkAccelerationStructureBuildRangeInfoKHR range{};
    range.primitiveCount = primCount;
    const VkAccelerationStructureBuildRangeInfoKHR* pRange = &range;
    pfnCmdBuildAS(cb, 1, &bi, &pRange);
}


struct TexArray { VkImage img = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; VkDeviceMemory mem = VK_NULL_HANDLE; VkSampler sampler = VK_NULL_HANDLE; };

static TexArray createTexArray() {
    TexArray t;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = VK_FORMAT_R8G8B8A8_SRGB;
    ci.extent = {(uint32_t)TEX_SIZE, (uint32_t)TEX_SIZE, 1};
    ci.mipLevels = TEX_MIPS; ci.arrayLayers = MAX_TEX_LAYERS;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VK(vkCreateImage(g_dev, &ci, nullptr, &t.img));
    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements(g_dev, t.img, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex = findMem(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VK(vkAllocateMemory(g_dev, &ai, nullptr, &t.mem));
    VK(vkBindImageMemory(g_dev, t.img, t.mem, 0));

    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = t.img; vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY; vi.format = ci.format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, TEX_MIPS, 0, MAX_TEX_LAYERS};
    VK(vkCreateImageView(g_dev, &vi, nullptr, &t.view));

    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.maxLod = float(TEX_MIPS);
    VK(vkCreateSampler(g_dev, &si, nullptr, &t.sampler));

    VkCommandBuffer cb = beginOnce();
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = t.img; b.subresourceRange = vi.subresourceRange;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    endOnce(cb);
    return t;
}

static void uploadTexture(const TexArray& t, const TexUpload& up) {
    Buffer st = createBuffer(up.data.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
    std::memcpy(st.map, up.data.data(), up.data.size());
    VkCommandBuffer cb = beginOnce();
    VkImageSubresourceRange rng{VK_IMAGE_ASPECT_COLOR_BIT, 0, TEX_MIPS, up.layer, 1};
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = t.img; b.subresourceRange = rng;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    std::vector<VkBufferImageCopy> regions(TEX_MIPS);
    for (int l = 0; l < TEX_MIPS; ++l) {
        regions[l] = {};
        regions[l].bufferOffset = texLevelOffset(l);
        regions[l].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)l, up.layer, 1};
        regions[l].imageExtent = {(uint32_t)(TEX_SIZE >> l), (uint32_t)(TEX_SIZE >> l), 1};
    }
    vkCmdCopyBufferToImage(cb, st.buf, t.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, (uint32_t)regions.size(), regions.data());
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    endOnce(cb);
    destroyBuffer(st);
}

static VkShaderModule loadShader(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    if (!f) { std::fprintf(stderr, "cannot open shader %s\n", p.string().c_str()); std::abort(); }
    size_t sz = (size_t)f.tellg();
    std::vector<uint32_t> code((sz + 3) / 4);
    f.seekg(0);
    f.read((char*)code.data(), (std::streamsize)sz);
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = sz; ci.pCode = code.data();
    VkShaderModule m;
    VK(vkCreateShaderModule(g_dev, &ci, nullptr, &m));
    return m;
}

static VkPipeline makeComputePipeline(VkPipelineLayout layout, const std::vector<uint32_t>& spv) {
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = spv.size() * 4; ci.pCode = spv.data();
    VkShaderModule m;
    if (vkCreateShaderModule(g_dev, &ci, nullptr, &m) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", nullptr};
    cpci.layout = layout;
    VkPipeline p = VK_NULL_HANDLE;
    if (vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &cpci, nullptr, &p) != VK_SUCCESS) p = VK_NULL_HANDLE;
    vkDestroyShaderModule(g_dev, m, nullptr);
    return p;
}


static VkPipeline makeComputePipelineFromModule(VkPipelineLayout layout, VkShaderModule m) {
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", nullptr};
    ci.layout = layout;
    VkPipeline p = VK_NULL_HANDLE;
    VK(vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &ci, nullptr, &p));
    vkDestroyShaderModule(g_dev, m, nullptr);
    return p;
}

struct FrameUBO {
    float camPos[4], camFwd[4], camRight[4], camUp[4];
    float prevPos[4], prevFwd[4], prevRight[4], prevUp[4];
    uint32_t misc0[4];
    uint32_t misc1[4];
    float params[4];
    uint32_t misc2[4];
    float params2[4];
    float gridMin[4];
    float gridInvCell[4];
    uint32_t gridDim[4];
    uint32_t misc3[4];
    uint32_t misc4[4];
    float params3[4];
    float skyZenith[4];
    float skyHorizon[4];
    float jitter[4];
    float ssrParams[4];   
    float motionBlurParams[4];
    float fogColor[4];
    float fogParams[4];
    float fogParams2[4];
    float fogParams3[4];
};

struct Camera { V3 pos{0, 2.5f, 8.5f}; float yaw = 0, pitch = 0; };   
struct Basis  { V3 fwd, right, up; };
static Basis basisOf(const Camera& c) {
    V3 fwd = {std::sin(c.yaw) * std::cos(c.pitch), std::sin(c.pitch), -std::cos(c.yaw) * std::cos(c.pitch)};
    V3 right = normalize(cross(fwd, V3{0, 1, 0}));
    return {fwd, right, cross(right, fwd)};
}
static void setV(float* d, V3 v) { d[0] = v.x; d[1] = v.y; d[2] = v.z; d[3] = 0; }
static void setWorldToView(float* m, const Camera& c) {
    Basis b = basisOf(c);
    std::fill(m, m + 16, 0.0f);
    m[0] = b.right.x; m[1] = b.up.x; m[2] = b.fwd.x;
    m[4] = b.right.y; m[5] = b.up.y; m[6] = b.fwd.y;
    m[8] = b.right.z; m[9] = b.up.z; m[10] = b.fwd.z;
    m[12] = -dot(b.right, c.pos); m[13] = -dot(b.up, c.pos); m[14] = -dot(b.fwd, c.pos);
    m[15] = 1.0f;
}
static void setViewToClip(float* m, float tanHalfFov, float aspect) {
    constexpr float nearZ = 0.01f, farZ = 100000.0f;
    std::fill(m, m + 16, 0.0f);
    m[0] = 1.0f / (tanHalfFov * aspect);
    m[5] = 1.0f / tanHalfFov;
    m[10] = farZ / (farZ - nearZ);
    m[11] = 1.0f;
    m[14] = -(nearZ * farZ) / (farZ - nearZ);
}

#ifdef RTENGINE_HAS_DLSS
static sl::Constants makeDLSSConstants(const Camera& camera, float tanHalfFov, float aspect, sl::float2 jitter, bool reset) {
    Basis basis = basisOf(camera);
    sl::Constants constants{};
    constants.cameraPos = {camera.pos.x, camera.pos.y, camera.pos.z};
    constants.cameraFwd = {basis.fwd.x, basis.fwd.y, basis.fwd.z};
    constants.cameraRight = {basis.right.x, basis.right.y, basis.right.z};
    constants.cameraUp = {basis.up.x, basis.up.y, basis.up.z};
    constants.cameraNear = 0.01f;
    constants.cameraFar = 100000.0f;
    constants.cameraFOV = 2.0f * std::atan(tanHalfFov);
    constants.cameraAspectRatio = aspect;
    constants.depthInverted = sl::Boolean::eFalse;
    constants.cameraMotionIncluded = sl::Boolean::eTrue;
    constants.motionVectors3D = sl::Boolean::eFalse;
    constants.motionVectorsJittered = sl::Boolean::eTrue;
    constants.reset = reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    constants.mvecScale = {1.0f, 1.0f};
    constants.jitterOffset = jitter;
    float projection[16];
    setViewToClip(projection, tanHalfFov, aspect);
    for (int row = 0; row < 4; ++row)
        constants.cameraViewToClip[row] = sl::float4(projection[row * 4], projection[row * 4 + 1],
                                                     projection[row * 4 + 2], projection[row * 4 + 3]);
    sl::recalculateCameraMatrices(constants);
    return constants;
}

#define RTENGINE_VK12_FEATURES(X) \
    X(samplerMirrorClampToEdge) X(drawIndirectCount) X(storageBuffer8BitAccess) X(uniformAndStorageBuffer8BitAccess) \
    X(storagePushConstant8) X(shaderBufferInt64Atomics) X(shaderSharedInt64Atomics) X(shaderFloat16) X(shaderInt8) \
    X(descriptorIndexing) X(shaderInputAttachmentArrayDynamicIndexing) X(shaderUniformTexelBufferArrayDynamicIndexing) \
    X(shaderStorageTexelBufferArrayDynamicIndexing) X(shaderUniformBufferArrayNonUniformIndexing) \
    X(shaderSampledImageArrayNonUniformIndexing) X(shaderStorageBufferArrayNonUniformIndexing) \
    X(shaderStorageImageArrayNonUniformIndexing) X(shaderInputAttachmentArrayNonUniformIndexing) \
    X(shaderUniformTexelBufferArrayNonUniformIndexing) X(shaderStorageTexelBufferArrayNonUniformIndexing) \
    X(descriptorBindingUniformBufferUpdateAfterBind) X(descriptorBindingSampledImageUpdateAfterBind) \
    X(descriptorBindingStorageImageUpdateAfterBind) X(descriptorBindingStorageBufferUpdateAfterBind) \
    X(descriptorBindingUniformTexelBufferUpdateAfterBind) X(descriptorBindingStorageTexelBufferUpdateAfterBind) \
    X(descriptorBindingUpdateUnusedWhilePending) X(descriptorBindingPartiallyBound) X(descriptorBindingVariableDescriptorCount) \
    X(runtimeDescriptorArray) X(samplerFilterMinmax) X(scalarBlockLayout) X(imagelessFramebuffer) \
    X(uniformBufferStandardLayout) X(shaderSubgroupExtendedTypes) X(separateDepthStencilLayouts) X(hostQueryReset) \
    X(timelineSemaphore) X(bufferDeviceAddress) X(bufferDeviceAddressCaptureReplay) X(bufferDeviceAddressMultiDevice) \
    X(vulkanMemoryModel) X(vulkanMemoryModelDeviceScope) X(vulkanMemoryModelAvailabilityVisibilityChains) \
    X(shaderOutputViewportIndex) X(shaderOutputLayer) X(subgroupBroadcastDynamicId)
#define RTENGINE_VK13_FEATURES(X) \
    X(robustImageAccess) X(inlineUniformBlock) X(descriptorBindingInlineUniformBlockUpdateAfterBind) \
    X(pipelineCreationCacheControl) X(privateData) X(shaderDemoteToHelperInvocation) X(shaderTerminateInvocation) \
    X(subgroupSizeControl) X(computeFullSubgroups) X(synchronization2) X(textureCompressionASTC_HDR) \
    X(shaderZeroInitializeWorkgroupMemory) X(dynamicRendering) X(shaderIntegerDotProduct) X(maintenance4)

static bool hasRequiredVulkanFeatures(const VkPhysicalDeviceVulkan12Features& requested,
                                      const VkPhysicalDeviceVulkan12Features& supported,
                                      const VkPhysicalDeviceVulkan13Features& requested13,
                                      const VkPhysicalDeviceVulkan13Features& supported13) {
#define CHECK12(name) if (requested.name && !supported.name) return false;
    RTENGINE_VK12_FEATURES(CHECK12)
#undef CHECK12
#define CHECK13(name) if (requested13.name && !supported13.name) return false;
    RTENGINE_VK13_FEATURES(CHECK13)
#undef CHECK13
    return true;
}

static void enableRequiredVulkanFeatures(VkPhysicalDeviceVulkan12Features& enabled,
                                         const VkPhysicalDeviceVulkan12Features& requested,
                                         VkPhysicalDeviceVulkan13Features& enabled13,
                                         const VkPhysicalDeviceVulkan13Features& requested13) {
#define ENABLE12(name) if (requested.name) enabled.name = VK_TRUE;
    RTENGINE_VK12_FEATURES(ENABLE12)
#undef ENABLE12
#define ENABLE13(name) if (requested13.name) enabled13.name = VK_TRUE;
    RTENGINE_VK13_FEATURES(ENABLE13)
#undef ENABLE13
}
#undef RTENGINE_VK12_FEATURES
#undef RTENGINE_VK13_FEATURES
#endif

static const char* kDefaultScript =
    "# built-in fallback scene (no scene.scr found)\n"
    "builtin cornell\n"
    "builtin pointlights 512\n"
    "builtin spots\n";


int main(int argc, char** argv) {
    g_uiFontAtlasReady = buildUiFontAtlas();
    if (g_uiFontAtlasReady) std::printf("Scribe font: Segoe UI raster atlas initialized\n");
    uint32_t W = 1920, H = 1080;
    constexpr int NP = 10;   
    constexpr int NSTAT = NP + 1;
    bool vsync = true, validate = false;
    float tileCutoff = 0.002f;
    std::string scriptArg;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--w" && i + 1 < argc) W = (uint32_t)std::atoi(argv[++i]);
        else if (a == "--h" && i + 1 < argc) H = (uint32_t)std::atoi(argv[++i]);
        else if (a == "--novsync") vsync = false;
        else if (a == "--validate") validate = true;
        else if (a == "--cutoff" && i + 1 < argc) tileCutoff = (float)std::atof(argv[++i]);
        else if (a == "--script" && i + 1 < argc) scriptArg = argv[++i];
    }
    std::filesystem::path exeDir = std::filesystem::absolute(argv[0]).parent_path();
    std::filesystem::path shaderDir = exeDir / "shaders";
    if (!std::filesystem::exists(shaderDir)) shaderDir = exeDir.parent_path() / "shaders";

    World world;
    if (!world.audio.init())
        std::fprintf(stderr, "audio: continuing without sound\n");
    Script script(world);
    world.assetDirs.push_back(exeDir.string());
    {
        std::vector<std::filesystem::path> candidates;
        if (!scriptArg.empty()) candidates.push_back(scriptArg);
        candidates.push_back("scene.scr");
        candidates.push_back(exeDir / "scene.scr");
        candidates.push_back(exeDir.parent_path() / "scene.scr");
        candidates.push_back(exeDir.parent_path().parent_path() / "scene.scr");
        bool loaded = false;
        for (auto& c : candidates)
            if (std::filesystem::exists(c)) { std::printf("script: %s\n", c.string().c_str()); loaded = script.loadFile(c.string()); break; }
        if (!loaded) { std::printf("script: no scene.scr found, using the built-in default scene\n"); script.loadText(kDefaultScript, "<built-in>"); }
    }
    script.runStart();

int activeDlssMode = 0;
#ifdef RTENGINE_HAS_DLSS
    bool streamlineInitialized = false;
    bool dlssActive = false;
    sl::FeatureRequirements dlssRequirements{};
    if (world.dlssMode > 0) {
        std::filesystem::path interposerPath = exeDir / "sl.interposer.dll";
        if (!sl::security::verifyEmbeddedSignature(interposerPath.wstring().c_str())) {
            std::fprintf(stderr, "DLSS disabled: Streamline interposer signature verification failed (%s)\n",
                         interposerPath.string().c_str());
        } else {
            sl::Feature feature = sl::kFeatureDLSS;
            const std::wstring pluginPath = exeDir.wstring();
            const wchar_t* pluginDirs[] = {pluginPath.c_str()};
            sl::Preferences preferences{};
            preferences.renderAPI = sl::RenderAPI::eVulkan;
            preferences.flags = sl::PreferenceFlags::eUseManualHooking | sl::PreferenceFlags::eUseFrameBasedResourceTagging;
            preferences.featuresToLoad = &feature;
            preferences.numFeaturesToLoad = 1;
            preferences.pathsToPlugins = pluginDirs;
            preferences.numPathsToPlugins = 1;
            preferences.engineVersion = "0.1.0";
            if (slInit(preferences) != sl::Result::eOk) {
                std::fprintf(stderr, "DLSS disabled: Streamline initialization failed\n");
            } else {
                streamlineInitialized = true;
                if (slGetFeatureRequirements(sl::kFeatureDLSS, dlssRequirements) != sl::Result::eOk ||
                    !(dlssRequirements.flags & sl::FeatureRequirementFlags::eVulkanSupported)) {
                    std::fprintf(stderr, "DLSS disabled: Streamline DLSS Vulkan requirements are unavailable\n");
                    slShutdown();
                    streamlineInitialized = false;
                }
            }
        }
    }
#else
    if (world.dlssMode > 0) {
        std::fprintf(stderr, "DLSS disabled: configure with RTENGINE_ENABLE_DLSS and a Streamline SDK\n");
        world.dlssMode = 0;
    }
#endif

    
    if (!glfwInit()) { std::fprintf(stderr, "glfwInit failed\n"); return 1; }
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
    GLFWwindow* window = glfwCreateWindow((int)W, (int)H, "rt_renderer", nullptr, nullptr);
    glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
    if (glfwRawMouseMotionSupported()) glfwSetInputMode(window, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);

    
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "rt_renderer"; app.apiVersion = VK_API_VERSION_1_2;
    uint32_t glfwExtCount = 0;
    const char** glfwExts = glfwGetRequiredInstanceExtensions(&glfwExtCount);
    std::vector<const char*> instExts(glfwExts, glfwExts + glfwExtCount);
#ifdef RTENGINE_HAS_DLSS
    auto addUniqueExtension = [](std::vector<const char*>& extensions, const char* name) {
        if (std::none_of(extensions.begin(), extensions.end(), [&](const char* existing) { return std::strcmp(existing, name) == 0; }))
            extensions.push_back(name);
    };
    if (streamlineInitialized)
        for (uint32_t i = 0; i < dlssRequirements.vkNumInstanceExtensions; ++i)
            addUniqueExtension(instExts, dlssRequirements.vkInstanceExtensions[i]);
#endif
    std::vector<const char*> layers;
    if (validate) layers.push_back("VK_LAYER_KHRONOS_validation");
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = (uint32_t)instExts.size(); ici.ppEnabledExtensionNames = instExts.data();
    ici.enabledLayerCount = (uint32_t)layers.size(); ici.ppEnabledLayerNames = layers.data();
    VkInstance instance;
    VK(vkCreateInstance(&ici, nullptr, &instance));
    VkSurfaceKHR surface;
    VK(glfwCreateWindowSurface(instance, window, nullptr, &surface));

    
    std::vector<const char*> devExts = {
        VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
        VK_KHR_RAY_QUERY_EXTENSION_NAME, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
        VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME, VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME};
#ifdef RTENGINE_HAS_DLSS
    if (streamlineInitialized)
        for (uint32_t i = 0; i < dlssRequirements.vkNumDeviceExtensions; ++i)
            addUniqueExtension(devExts, dlssRequirements.vkDeviceExtensions[i]);
    VkPhysicalDeviceVulkan12Features dlssRequested12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceVulkan13Features dlssRequested13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    if (streamlineInitialized) {
        dlssRequested12 = sl::getVkPhysicalDeviceVulkan12Features(dlssRequirements.vkNumFeatures12, dlssRequirements.vkFeatures12);
        dlssRequested13 = sl::getVkPhysicalDeviceVulkan13Features(dlssRequirements.vkNumFeatures13, dlssRequirements.vkFeatures13);
    }
#endif
    uint32_t pdCount = 0;
    vkEnumeratePhysicalDevices(instance, &pdCount, nullptr);
    std::vector<VkPhysicalDevice> pds(pdCount);
    vkEnumeratePhysicalDevices(instance, &pdCount, pds.data());

    uint32_t qf = 0;
    int bestScore = -1;
    for (VkPhysicalDevice pd : pds) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(pd, &props);
        if (props.apiVersion < VK_API_VERSION_1_2) continue;

        uint32_t ec = 0;
        vkEnumerateDeviceExtensionProperties(pd, nullptr, &ec, nullptr);
        std::vector<VkExtensionProperties> have(ec);
        vkEnumerateDeviceExtensionProperties(pd, nullptr, &ec, have.data());
        bool ok = true;
        for (const char* need : devExts) {
            bool found = false;
            for (auto& e : have) if (!std::strcmp(e.extensionName, need)) found = true;
            ok = ok && found;
        }
        if (!ok) continue;

        VkPhysicalDeviceRayQueryFeaturesKHR rq{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
        VkPhysicalDeviceAccelerationStructureFeaturesKHR as{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
        VkPhysicalDeviceSynchronization2Features sync2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES};
        VkPhysicalDeviceVulkan12Features f12Query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceVulkan13Features f13Query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        const bool supportsVulkan13 = props.apiVersion >= VK_API_VERSION_1_3;
        rq.pNext = &as;
        as.pNext = &sync2;
        sync2.pNext = &f12Query;
        f12Query.pNext = supportsVulkan13 ? &f13Query : nullptr;
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        f2.pNext = &rq;
        vkGetPhysicalDeviceFeatures2(pd, &f2);
        if (!rq.rayQuery || !as.accelerationStructure || !sync2.synchronization2 ||
            !f12Query.descriptorIndexing || !f12Query.descriptorBindingPartiallyBound ||
            !f2.features.shaderStorageImageReadWithoutFormat ||
            !f2.features.shaderStorageImageWriteWithoutFormat ||
            !f2.features.shaderStorageImageExtendedFormats) continue;
#ifdef RTENGINE_HAS_DLSS
        if (streamlineInitialized &&
            ((!supportsVulkan13 && dlssRequirements.vkNumFeatures13 != 0) ||
             !hasRequiredVulkanFeatures(dlssRequested12, f12Query, dlssRequested13, f13Query))) continue;
#endif

        uint32_t qc = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(pd, &qc, nullptr);
        std::vector<VkQueueFamilyProperties> qfp(qc);
        vkGetPhysicalDeviceQueueFamilyProperties(pd, &qc, qfp.data());
        for (uint32_t i = 0; i < qc; ++i) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(pd, i, surface, &present);
#ifdef RTENGINE_HAS_DLSS
            const uint32_t neededQueues = 1 + (streamlineInitialized
                ? dlssRequirements.vkNumGraphicsQueuesRequired + dlssRequirements.vkNumComputeQueuesRequired : 0);
#else
            const uint32_t neededQueues = 1;
#endif
            if (present && qfp[i].queueCount >= neededQueues &&
                (qfp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && (qfp[i].queueFlags & VK_QUEUE_COMPUTE_BIT)) {
                int score = (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 1000 : 0) +
                            (props.vendorID == 0x10DE ? 500 : 0);
                if (score > bestScore) { bestScore = score; g_pd = pd; qf = i; }
                break;
            }
        }
    }
    if (!g_pd) { std::fprintf(stderr, "No Vulkan GPU with VK_KHR_ray_query found.\n"); return 1; }

    VkPhysicalDeviceAccelerationStructurePropertiesKHR asProps{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
    VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    p2.pNext = &asProps;
    vkGetPhysicalDeviceProperties2(g_pd, &p2);
    vkGetPhysicalDeviceMemoryProperties(g_pd, &g_mem);
    std::printf("GPU: %s\n", p2.properties.deviceName);
    const float tsPeriod = p2.properties.limits.timestampPeriod;

    uint32_t qc = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &qc, nullptr);
    std::vector<VkQueueFamilyProperties> qfp(qc);
    vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &qc, qfp.data());
    const uint32_t tsBits = qfp[qf].timestampValidBits;
    const uint64_t tsMask = tsBits >= 64 ? ~0ull : ((1ull << tsBits) - 1);

    
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    f12.bufferDeviceAddress = VK_TRUE;
    f12.descriptorIndexing = VK_TRUE;
    f12.descriptorBindingPartiallyBound = VK_TRUE;
    VkPhysicalDeviceSynchronization2Features fsync2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES};
    fsync2.synchronization2 = VK_TRUE;
    f12.pNext = &fsync2;
    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    fsync2.pNext = p2.properties.apiVersion >= VK_API_VERSION_1_3 ? &f13 : nullptr;
#ifdef RTENGINE_HAS_DLSS
    if (streamlineInitialized) enableRequiredVulkanFeatures(f12, dlssRequested12, f13, dlssRequested13);
#endif
    VkPhysicalDeviceFeatures enabledFeatures{};
    enabledFeatures.shaderStorageImageExtendedFormats = VK_TRUE;
    enabledFeatures.shaderStorageImageReadWithoutFormat = VK_TRUE;
    enabledFeatures.shaderStorageImageWriteWithoutFormat = VK_TRUE;
    VkPhysicalDeviceAccelerationStructureFeaturesKHR fas{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
    fas.accelerationStructure = VK_TRUE; fas.pNext = &f12;
    VkPhysicalDeviceRayQueryFeaturesKHR frq{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    frq.rayQuery = VK_TRUE; frq.pNext = &fas;

    const uint32_t appQueueIndex = 0;
#ifdef RTENGINE_HAS_DLSS
    const uint32_t slGraphicsQueueIndex = streamlineInitialized && dlssRequirements.vkNumGraphicsQueuesRequired ? 1u : 0u;
    const uint32_t slComputeQueueIndex = streamlineInitialized && dlssRequirements.vkNumComputeQueuesRequired
        ? 1u + dlssRequirements.vkNumGraphicsQueuesRequired : 0u;
    const uint32_t queueCount = 1u + (streamlineInitialized
        ? dlssRequirements.vkNumGraphicsQueuesRequired + dlssRequirements.vkNumComputeQueuesRequired : 0u);
#else
    const uint32_t queueCount = 1;
#endif
    std::vector<float> queuePriorities(queueCount, 1.0f);
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = qf; qci.queueCount = queueCount; qci.pQueuePriorities = queuePriorities.data();
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.pNext = &frq;
    dci.pEnabledFeatures = &enabledFeatures;
    dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = (uint32_t)devExts.size(); dci.ppEnabledExtensionNames = devExts.data();
    VK(vkCreateDevice(g_pd, &dci, nullptr, &g_dev));
    vkGetDeviceQueue(g_dev, qf, appQueueIndex, &g_queue);
#ifdef RTENGINE_HAS_DLSS
    if (streamlineInitialized) {
        sl::VulkanInfo streamlineVulkan{};
        streamlineVulkan.device = g_dev;
        streamlineVulkan.instance = instance;
        streamlineVulkan.physicalDevice = g_pd;
        streamlineVulkan.graphicsQueueFamily = qf;
        streamlineVulkan.computeQueueFamily = qf;
        streamlineVulkan.graphicsQueueIndex = slGraphicsQueueIndex;
        streamlineVulkan.computeQueueIndex = slComputeQueueIndex;
        if (slSetVulkanInfo(streamlineVulkan) != sl::Result::eOk) {
            std::fprintf(stderr, "DLSS disabled: Streamline rejected Vulkan device information\n");
            slShutdown();
            streamlineInitialized = false;
        }
    }
#endif

    pfnCreateAS   = (PFN_vkCreateAccelerationStructureKHR)vkGetDeviceProcAddr(g_dev, "vkCreateAccelerationStructureKHR");
    pfnGetASSizes = (PFN_vkGetAccelerationStructureBuildSizesKHR)vkGetDeviceProcAddr(g_dev, "vkGetAccelerationStructureBuildSizesKHR");
    pfnCmdBuildAS = (PFN_vkCmdBuildAccelerationStructuresKHR)vkGetDeviceProcAddr(g_dev, "vkCmdBuildAccelerationStructuresKHR");
    pfnGetASAddr  = (PFN_vkGetAccelerationStructureDeviceAddressKHR)vkGetDeviceProcAddr(g_dev, "vkGetAccelerationStructureDeviceAddressKHR");

    VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; cpi.queueFamilyIndex = qf;
    VK(vkCreateCommandPool(g_dev, &cpi, nullptr, &g_pool));

    
    VkSurfaceCapabilitiesKHR caps;
    VK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_pd, surface, &caps));
    uint32_t fc = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(g_pd, surface, &fc, nullptr);
    std::vector<VkSurfaceFormatKHR> fmts(fc);
    vkGetPhysicalDeviceSurfaceFormatsKHR(g_pd, surface, &fc, fmts.data());
    VkSurfaceFormatKHR sf = fmts[0];
    for (auto& f : fmts)   
        if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { sf = f; break; }

    uint32_t pmc = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(g_pd, surface, &pmc, nullptr);
    std::vector<VkPresentModeKHR> pms(pmc);
    vkGetPhysicalDeviceSurfacePresentModesKHR(g_pd, surface, &pmc, pms.data());
    VkPresentModeKHR pm = VK_PRESENT_MODE_FIFO_KHR;
    if (!vsync) for (auto m : pms) if (m == VK_PRESENT_MODE_IMMEDIATE_KHR) pm = m;

    VkExtent2D ext = caps.currentExtent;
    if (ext.width == 0xFFFFFFFFu) { int fw, fh; glfwGetFramebufferSize(window, &fw, &fh); ext = {(uint32_t)fw, (uint32_t)fh}; }
    std::printf("Screen resolution: %ux%u\n", ext.width, ext.height);
    VkSwapchainCreateInfoKHR sci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sci.surface = surface;
    sci.minImageCount = std::min(caps.minImageCount + 1, caps.maxImageCount ? caps.maxImageCount : 8u);
    sci.imageFormat = sf.format; sci.imageColorSpace = sf.colorSpace; sci.imageExtent = ext;
    sci.imageArrayLayers = 1; sci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sci.preTransform = caps.currentTransform; sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sci.presentMode = pm; sci.clipped = VK_TRUE;
    VkSwapchainKHR swapchain;
    VK(vkCreateSwapchainKHR(g_dev, &sci, nullptr, &swapchain));
    uint32_t scCount = 0;
    vkGetSwapchainImagesKHR(g_dev, swapchain, &scCount, nullptr);
    std::vector<VkImage> scImages(scCount);
    vkGetSwapchainImagesKHR(g_dev, swapchain, &scCount, scImages.data());

#ifdef RTENGINE_HAS_DLSS
    sl::ViewportHandle dlssViewport(0);
    sl::DLSSOptions dlssOptions{};
    uint32_t renderW = W, renderH = H;
    if (streamlineInitialized && world.dlssMode > 0) {
        sl::AdapterInfo adapter{};
        adapter.vkPhysicalDevice = g_pd;
        sl::Result support = slIsFeatureSupported(sl::kFeatureDLSS, adapter);
        if (support != sl::Result::eOk) {
            std::fprintf(stderr, "DLSS disabled: Streamline reports this GPU/driver is unsupported (%u)\n",
                         static_cast<uint32_t>(support));
        } else {
            switch (world.dlssMode) {
            case 1: dlssOptions.mode = sl::DLSSMode::eMaxQuality; break;
            case 2: dlssOptions.mode = sl::DLSSMode::eBalanced; break;
            case 3: dlssOptions.mode = sl::DLSSMode::eMaxPerformance; break;
            case 4: dlssOptions.mode = sl::DLSSMode::eUltraPerformance; break;
            case 5: dlssOptions.mode = sl::DLSSMode::eUltraQuality; break;
            default: dlssOptions.mode = sl::DLSSMode::eOff; break;
            }
            dlssOptions.outputWidth = W;
            dlssOptions.outputHeight = H;
            dlssOptions.colorBuffersHDR = sl::Boolean::eFalse;
            dlssOptions.useAutoExposure = sl::Boolean::eTrue;
            sl::DLSSOptimalSettings optimal{};
            if (slDLSSGetOptimalSettings(dlssOptions, optimal) == sl::Result::eOk &&
                optimal.optimalRenderWidth > 0 && optimal.optimalRenderHeight > 0 &&
                slDLSSSetOptions(dlssViewport, dlssOptions) == sl::Result::eOk) {
                renderW = optimal.optimalRenderWidth;
                renderH = optimal.optimalRenderHeight;
                dlssActive = true;
                activeDlssMode = world.dlssMode;
                std::printf("DLSS Super Resolution active: render %ux%u -> output %ux%u\n", renderW, renderH, W, H);
            } else {
                std::fprintf(stderr, "DLSS disabled: Streamline could not configure the requested mode\n");
            }
        }
    }
    if (!dlssActive) world.dlssMode = 0;
#else
    uint32_t renderW = W, renderH = H;
#endif

    
    Buffer vbuf = createBuffer(size_t(MAX_TRIS) * 9 * sizeof(float), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, true);
    
    Buffer vbufRT = createBuffer(size_t(MAX_TRIS) * 9 * sizeof(float), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, true);
    Buffer triBuf = createBuffer(size_t(MAX_TRIS) * 2 * sizeof(GpuTri), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
    Buffer lightBuf = createBuffer(size_t(MAX_LIGHTS) * sizeof(GpuLight), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
    Buffer aliasBuf = createBuffer(size_t(MAX_LIGHTS) * 8, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
    
    Buffer lightBvhBuf = createBuffer(size_t(2 * MAX_LIGHTS - 1) * sizeof(GpuBVHNode), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
    Buffer uboBuf = createBuffer(sizeof(FrameUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true);
    Buffer uiBuf = createBuffer(sizeof(UiGpuBuffer), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
    if (g_uiFontAtlasReady) {
        auto* uiBytes = static_cast<uint8_t*>(uiBuf.map);
        std::memcpy(uiBytes + offsetof(UiGpuBuffer, fontAtlas), g_uiFontAtlas, sizeof(g_uiFontAtlas));
    }
    const uint32_t tilesX = (renderW + 15) / 16, tilesY = (renderH + 15) / 16;
    const VkDeviceSize tileBytes = 16 + 256 * 4 * 2;     
    Buffer tileBuf = createBuffer(tilesX * tilesY * tileBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);

    
    const uint32_t GRID = 24;                           
    const VkDeviceSize cellBytes = 16 + 64 * 4 * 2;
    Buffer cellBuf = createBuffer(VkDeviceSize(GRID) * GRID * GRID * cellBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
    
    const VkBufferUsageFlags cacheUsage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    Buffer cacheIrr = createBuffer(VkDeviceSize(CACHE_MAX_TEXELS) * 2 * 16, cacheUsage, false);
    Buffer cacheRes = createBuffer(VkDeviceSize(CACHE_MAX_TEXELS) * 2 * 16, cacheUsage, false);
    Buffer cacheOffBuf = createBuffer((VkDeviceSize(MAX_TRIS) * 2 + 1) * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);

    VkAccelerationStructureGeometryKHR blasGeom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    blasGeom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    blasGeom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;                       
    auto& tr = blasGeom.geometry.triangles;
    tr.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    tr.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    tr.vertexData.deviceAddress = vbuf.addr;
    tr.vertexStride = 3 * sizeof(float);
    tr.maxVertex = MAX_TRIS * 3 - 1;
    tr.indexType = VK_INDEX_TYPE_NONE_KHR;
    Accel blas = createAccel(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, blasGeom, MAX_TRIS,
                             asProps.minAccelerationStructureScratchOffsetAlignment);

    
    VkAccelerationStructureGeometryKHR blasGeomRT = blasGeom;
    blasGeomRT.geometry.triangles.vertexData.deviceAddress = vbufRT.addr;
    Accel blasRT = createAccel(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, blasGeomRT, MAX_TRIS,
                               asProps.minAccelerationStructureScratchOffsetAlignment);

    VkAccelerationStructureDeviceAddressInfoKHR dai{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    dai.accelerationStructure = blas.as;
    VkAccelerationStructureDeviceAddressInfoKHR daiRT{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    daiRT.accelerationStructure = blasRT.as;
    VkAccelerationStructureInstanceKHR inst[2]{};
    inst[0].transform.matrix[0][0] = inst[0].transform.matrix[1][1] = inst[0].transform.matrix[2][2] = 1.0f;
    inst[0].mask = 0x01;                         
    inst[0].flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    inst[0].accelerationStructureReference = pfnGetASAddr(g_dev, &dai);
    inst[1] = inst[0];
    inst[1].mask = 0x02;                         
    inst[1].instanceCustomIndex = 0;             
    inst[1].accelerationStructureReference = pfnGetASAddr(g_dev, &daiRT);
    Buffer instBuf = createBuffer(sizeof(inst), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, true);
    std::memcpy(instBuf.map, inst, sizeof(inst));

    VkAccelerationStructureGeometryKHR tlasGeom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    tlasGeom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    tlasGeom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    tlasGeom.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    tlasGeom.geometry.instances.data.deviceAddress = instBuf.addr;
    Accel tlas = createAccel(VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, tlasGeom, 2,
                             asProps.minAccelerationStructureScratchOffsetAlignment);

    TexArray texArray = createTexArray();

    
    const VkFormat F32 = VK_FORMAT_R32G32B32A32_SFLOAT, F16 = VK_FORMAT_R16G16B16A16_SFLOAT,
                   U32 = VK_FORMAT_R32G32B32A32_UINT, R8 = VK_FORMAT_R8G8B8A8_UNORM;
    const uint32_t diW = (renderW + 1) / 2, diH = (renderH + 1) / 2;
    Image gND[2] = {createImage(renderW, renderH, F32), createImage(renderW, renderH, F32)};
    Image gAlbedo = createImage(renderW, renderH, F16);
    Image gMaterial = createImage(renderW, renderH, F16);
    Image directSpec = createImage(renderW, renderH, F16, VK_IMAGE_USAGE_SAMPLED_BIT);
    Image resInit = createImage(renderW, renderH, U32, VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    Image resT[2] = {createImage(renderW, renderH, U32), createImage(renderW, renderH, U32)};
    Image resSpatial = createImage(renderW, renderH, U32);
    Image resInitS = createImage(renderW, renderH, U32, VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    Image resTS[2] = {createImage(renderW, renderH, U32), createImage(renderW, renderH, U32)};
    Image resSpatialS = createImage(renderW, renderH, U32);
    Image gi[2] = {createImage(renderW, renderH, F16), createImage(renderW, renderH, F16)};
    Image dirAcc[2] = {createImage(renderW, renderH, F16), createImage(renderW, renderH, F16)};
    Image lit[2] = {createImage(renderW, renderH, F16), createImage(renderW, renderH, F16)};
    Image nrdRawDI = createImage(renderW, renderH, F16);
    Image nrdRawGI = createImage(renderW, renderH, F16);
    Image nrdDIInput = createImage(renderW, renderH, F16, VK_IMAGE_USAGE_SAMPLED_BIT);
    Image nrdGIInput = createImage(renderW, renderH, F16, VK_IMAGE_USAGE_SAMPLED_BIT);
    Image nrdMotion = createImage(renderW, renderH, VK_FORMAT_R16G16_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT);
    Image nrdNormalRoughness = createImage(renderW, renderH, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_IMAGE_USAGE_SAMPLED_BIT);
    Image nrdViewZ = createImage(renderW, renderH, VK_FORMAT_R32_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT);
    Image nrdDIOutput = createImage(renderW, renderH, F16, VK_IMAGE_USAGE_SAMPLED_BIT);
    Image nrdGIOutput = createImage(renderW, renderH, F16, VK_IMAGE_USAGE_SAMPLED_BIT);
    Image nrdSpecOutput = createImage(renderW, renderH, F16, VK_IMAGE_USAGE_SAMPLED_BIT);
    Image nrdDIHalfInput = createImage(diW, diH, F16);
    Image nrdDIHalfSpecInput = createImage(diW, diH, F16);
    Image nrdDIHalfMotion = createImage(diW, diH, VK_FORMAT_R16G16_SFLOAT);
    Image nrdDIHalfNormalRoughness = createImage(diW, diH, VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    Image nrdDIHalfViewZ = createImage(diW, diH, VK_FORMAT_R32_SFLOAT);
    Image nrdDIHalfOutput = createImage(diW, diH, F16);
    Image nrdDIHalfSpecOutput = createImage(diW, diH, F16);
    Image ssrHalf = createImage(diW, diH, F16);   
    Image ssrRaw  = createImage(diW, diH, F16);   
    Image ssrTmp  = createImage(diW, diH, F16);   
    Image ssrHist[2] = {createImage(diW, diH, F16), createImage(diW, diH, F16)};   
    Image fogHist[2] = {createImage(diW, diH, F16), createImage(diW, diH, F16)};
    Image finalImg = createImage(renderW, renderH, R8, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    Image motionBlurImg = createImage(renderW, renderH, R8, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    Image dlssOutput{};
#ifdef RTENGINE_HAS_DLSS
    if (dlssActive) dlssOutput = createImage(W, H, R8, VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
#endif
    std::vector<VkImage> allImages = {gND[0].img, gND[1].img, gAlbedo.img, gMaterial.img, directSpec.img, resInit.img, resT[0].img, resT[1].img,
                                      resSpatial.img, resInitS.img, resTS[0].img, resTS[1].img, resSpatialS.img,
                                      gi[0].img, gi[1].img, dirAcc[0].img, dirAcc[1].img, lit[0].img, lit[1].img,
                                      nrdRawDI.img, nrdRawGI.img, nrdDIInput.img, nrdGIInput.img, nrdMotion.img,
                                      nrdNormalRoughness.img, nrdViewZ.img, nrdDIOutput.img, nrdGIOutput.img, nrdSpecOutput.img,
                                      nrdDIHalfInput.img, nrdDIHalfSpecInput.img, nrdDIHalfMotion.img, nrdDIHalfNormalRoughness.img,
                                      nrdDIHalfViewZ.img, nrdDIHalfOutput.img, nrdDIHalfSpecOutput.img, ssrHalf.img, ssrRaw.img, ssrTmp.img, ssrHist[0].img, ssrHist[1].img, fogHist[0].img, fogHist[1].img, finalImg.img, motionBlurImg.img};
#ifdef RTENGINE_HAS_DLSS
    if (dlssActive) allImages.push_back(dlssOutput.img);
#endif
    {
        VkCommandBuffer cb = beginOnce();
        std::vector<VkImageMemoryBarrier> bars;
        for (VkImage im : allImages) {
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = im;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            bars.push_back(b);
        }
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                             (uint32_t)bars.size(), bars.data());
        VkClearColorValue zero{};
        VkImageSubresourceRange rng{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        for (VkImage im : allImages) vkCmdClearColorImage(cb, im, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &rng);
        endOnce(cb);
    }

    
    const uint32_t NB = 58;
    auto isStorageBuf = [](uint32_t i) { return i == 2 || i == 3 || i == 14 || i == 15 || (i >= 19 && i <= 22) || i == 25 || i == 54; };
    std::array<VkDescriptorSetLayoutBinding, NB> lb{};
    for (uint32_t i = 0; i < NB; ++i) {
        lb[i].binding = i; lb[i].descriptorCount = 1; lb[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        lb[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR
                             : i == 1 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                             : i == 18 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                             : isStorageBuf(i) ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    }
    VkDescriptorSetLayoutCreateInfo dli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dli.bindingCount = (uint32_t)lb.size(); dli.pBindings = lb.data();
    VkDescriptorSetLayout dsl;
    VK(vkCreateDescriptorSetLayout(g_dev, &dli, nullptr, &dsl));

    std::array<VkDescriptorPoolSize, 5> dps = {{{VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 4}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4},
                                                {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 40}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 192},
                                                {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4}}};
    VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.maxSets = 4; dpi.poolSizeCount = (uint32_t)dps.size(); dpi.pPoolSizes = dps.data();
    VkDescriptorPool dpool;
    VK(vkCreateDescriptorPool(g_dev, &dpi, nullptr, &dpool));
    VkDescriptorSet sets[2], compositeSets[2];
    VkDescriptorSetLayout dsls[4] = {dsl, dsl, dsl, dsl};
    VkDescriptorSetAllocateInfo dai2{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dai2.descriptorPool = dpool; dai2.descriptorSetCount = 4; dai2.pSetLayouts = dsls;
    VkDescriptorSet allSets[4];
    VK(vkAllocateDescriptorSets(g_dev, &dai2, allSets));
    for (int cur = 0; cur < 2; ++cur) {
        sets[cur] = allSets[cur * 2];
        compositeSets[cur] = allSets[cur * 2 + 1];
    }

    for (int cur = 0; cur < 2; ++cur) {
        int prev = 1 - cur;
        VkWriteDescriptorSetAccelerationStructureKHR asw{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
        asw.accelerationStructureCount = 1; asw.pAccelerationStructures = &tlas.as;
        VkDescriptorBufferInfo bufInfo[NB] = {};
        bufInfo[1] = {uboBuf.buf, 0, sizeof(FrameUBO)};
        bufInfo[2] = {triBuf.buf, 0, VK_WHOLE_SIZE};
        bufInfo[3] = {lightBuf.buf, 0, VK_WHOLE_SIZE};
        bufInfo[14] = {aliasBuf.buf, 0, VK_WHOLE_SIZE};
        bufInfo[15] = {tileBuf.buf, 0, VK_WHOLE_SIZE};
        bufInfo[19] = {cacheIrr.buf, 0, VK_WHOLE_SIZE};
        bufInfo[20] = {cacheRes.buf, 0, VK_WHOLE_SIZE};
        bufInfo[21] = {cacheOffBuf.buf, 0, VK_WHOLE_SIZE};
        bufInfo[22] = {cellBuf.buf, 0, VK_WHOLE_SIZE};
        bufInfo[25] = {lightBvhBuf.buf, 0, VK_WHOLE_SIZE};
        bufInfo[54] = {uiBuf.buf, 0, VK_WHOLE_SIZE};
        VkImageView views[14] = {gND[cur].view, gND[prev].view, gAlbedo.view, resInit.view, resT[cur].view, resT[prev].view,
                                 resSpatial.view, gi[cur].view, gi[prev].view, finalImg.view, dirAcc[cur].view, dirAcc[prev].view, lit[cur].view, lit[prev].view};
        VkDescriptorImageInfo imgInfo[14];
        for (int i = 0; i < 14; ++i) imgInfo[i] = {VK_NULL_HANDLE, views[i], VK_IMAGE_LAYOUT_GENERAL};
        VkImageView specViews[4] = {resInitS.view, resTS[cur].view, resTS[prev].view, resSpatialS.view};
        VkDescriptorImageInfo specImgInfo[4];
        for (int i = 0; i < 4; ++i) specImgInfo[i] = {VK_NULL_HANDLE, specViews[i], VK_IMAGE_LAYOUT_GENERAL};
        VkImageView nrdViews[9] = {nrdRawDI.view, nrdRawGI.view, nrdDIInput.view, nrdGIInput.view, nrdMotion.view,
                                   nrdNormalRoughness.view, nrdViewZ.view, nrdDIOutput.view, nrdGIOutput.view};
        VkDescriptorImageInfo nrdImgInfo[9];
        for (int i = 0; i < 9; ++i) nrdImgInfo[i] = {VK_NULL_HANDLE, nrdViews[i], VK_IMAGE_LAYOUT_GENERAL};
        VkImageView nrdDIHalfViews[7] = {nrdDIHalfInput.view, nrdDIHalfSpecInput.view, nrdDIHalfMotion.view,
                                         nrdDIHalfNormalRoughness.view, nrdDIHalfViewZ.view, nrdDIHalfOutput.view,
                                         nrdDIHalfSpecOutput.view};
        VkDescriptorImageInfo nrdDIHalfImgInfo[7];
        for (int i = 0; i < 7; ++i) nrdDIHalfImgInfo[i] = {VK_NULL_HANDLE, nrdDIHalfViews[i], VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo texInfo{texArray.sampler, texArray.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo materialInfo{VK_NULL_HANDLE, gMaterial.view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo directSpecInfo{VK_NULL_HANDLE, directSpec.view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo ssrHalfInfo{VK_NULL_HANDLE, ssrHalf.view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo ssrRawInfo{VK_NULL_HANDLE, ssrRaw.view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo ssrTmpInfo{VK_NULL_HANDLE, ssrTmp.view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo ssrHistCurInfo{VK_NULL_HANDLE, ssrHist[cur].view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo ssrHistPrevInfo{VK_NULL_HANDLE, ssrHist[prev].view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo motionBlurInfo{VK_NULL_HANDLE, motionBlurImg.view, VK_IMAGE_LAYOUT_GENERAL};

        VkDescriptorImageInfo fogCurInfo{VK_NULL_HANDLE, fogHist[cur].view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo fogPrevInfo{VK_NULL_HANDLE, fogHist[prev].view, VK_IMAGE_LAYOUT_GENERAL};

        for (int variant = 0; variant < 2; ++variant) {
            if (variant == 1) {
                imgInfo[7].imageView = nrdGIOutput.view;
                imgInfo[10].imageView = nrdDIOutput.view;
                directSpecInfo.imageView = nrdSpecOutput.view;
            }
            std::vector<VkWriteDescriptorSet> w(NB);
            for (uint32_t i = 0; i < NB; ++i) {
                w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                w[i].dstSet = variant == 0 ? sets[cur] : compositeSets[cur];
                w[i].dstBinding = i; w[i].descriptorCount = 1; w[i].descriptorType = lb[i].descriptorType;
                if (i == 0) w[i].pNext = &asw;
                else if (i == 1 || isStorageBuf(i)) w[i].pBufferInfo = &bufInfo[i];
                else if (i == 18) w[i].pImageInfo = &texInfo;
                else if (i == 35) w[i].pImageInfo = &materialInfo;
                else if (i == 36) w[i].pImageInfo = &directSpecInfo;
                else if (i >= 50 && i <= 53) w[i].pImageInfo = &specImgInfo[i - 50];
                else if (i == 44 || i == 45) w[i].pImageInfo = &ssrHalfInfo;   
                else if (i == 46) w[i].pImageInfo = &ssrRawInfo;
                else if (i == 47) w[i].pImageInfo = &ssrTmpInfo;
                else if (i == 48) w[i].pImageInfo = &ssrHistCurInfo;
                else if (i == 49) w[i].pImageInfo = &ssrHistPrevInfo;
                else if (i == 55) w[i].pImageInfo = &motionBlurInfo;
                else if (i == 56) w[i].pImageInfo = &fogCurInfo;
                else if (i == 57) w[i].pImageInfo = &fogPrevInfo;
                else if (i >= 37) w[i].pImageInfo = &nrdDIHalfImgInfo[i - 37];
                else if (i >= 26) w[i].pImageInfo = &nrdImgInfo[i - 26];
                else w[i].pImageInfo = &imgInfo[i <= 13 ? i - 4 : (i <= 17 ? i - 6 : i - 11)];
            }
            vkUpdateDescriptorSets(g_dev, (uint32_t)w.size(), w.data(), 0, nullptr);
        }
    }

    
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1; pli.pSetLayouts = &dsl;
    VkPipelineLayout playout;
    VK(vkCreatePipelineLayout(g_dev, &pli, nullptr, &playout));

    const char* passNames[NSTAT] = {"gbuffer+AS", "light_grid", "tile_lights", "di_initial", "di_temporal", "di_spatial",
                                    "cache_update", "direct", "gi", "NRD", "composite"};
    const char* shaderFiles[NP] = {"gbuffer.comp.spv", "light_grid.comp.spv", "tile_lights.comp.spv", "di_initial.comp.spv", "di_temporal.comp.spv",
                                   "di_spatial.comp.spv", "cache_update.comp.spv", "direct.comp.spv", "gi.comp.spv", "composite.comp.spv"};
    VkPipeline pipes[NP];
    for (int i = 0; i < NP; ++i) {
        VkShaderModule m = loadShader(shaderDir / shaderFiles[i]);
        VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cpci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", nullptr};
        cpci.layout = playout;
        VK(vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &cpci, nullptr, &pipes[i]));
        vkDestroyShaderModule(g_dev, m, nullptr);
    }
    const char* specShaderFiles[1] = {"di_spatial_spec.comp.spv"};
    VkPipeline specPipes[1];
    for (int i = 0; i < 1; ++i) {
        VkShaderModule m = loadShader(shaderDir / specShaderFiles[i]);
        VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cpci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
                      VK_SHADER_STAGE_COMPUTE_BIT, m, "main", nullptr};
        cpci.layout = playout;
        VK(vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &cpci, nullptr, &specPipes[i]));
        vkDestroyShaderModule(g_dev, m, nullptr);
    }
    VkShaderModule nrdPrepModule = loadShader(shaderDir / "nrd_prep.comp.spv");
    VkComputePipelineCreateInfo nrdPrepPipelineInfo{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    nrdPrepPipelineInfo.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT,
                                 nrdPrepModule, "main", nullptr};
    nrdPrepPipelineInfo.layout = playout;
    VkPipeline nrdPrepPipe;
    VK(vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &nrdPrepPipelineInfo, nullptr, &nrdPrepPipe));
    vkDestroyShaderModule(g_dev, nrdPrepModule, nullptr);
    VkShaderModule nrdDIUpsampleModule = loadShader(shaderDir / "nrd_di_upsample.comp.spv");
    VkComputePipelineCreateInfo nrdDIUpsamplePipelineInfo{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    nrdDIUpsamplePipelineInfo.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT,
                                       nrdDIUpsampleModule, "main", nullptr};
    nrdDIUpsamplePipelineInfo.layout = playout;
    VkPipeline nrdDIUpsamplePipe;
    VK(vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &nrdDIUpsamplePipelineInfo, nullptr, &nrdDIUpsamplePipe));
    vkDestroyShaderModule(g_dev, nrdDIUpsampleModule, nullptr);
    VkShaderModule ssrModule = loadShader(shaderDir / "ssr_half.comp.spv");
    VkComputePipelineCreateInfo ssrPipelineInfo{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ssrPipelineInfo.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT,
                             ssrModule, "main", nullptr};
    ssrPipelineInfo.layout = playout;
    VkPipeline ssrPipe;
    VK(vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &ssrPipelineInfo, nullptr, &ssrPipe));
    vkDestroyShaderModule(g_dev, ssrModule, nullptr);
    
    VkShaderModule ssrBlurModule = loadShader(shaderDir / "ssr_blur.comp.spv");
    
    VkPipeline ssrBlurPipe[3];
    for (uint32_t dir = 0; dir < 3; ++dir) {
        VkSpecializationMapEntry specEntry{0, 0, sizeof(uint32_t)};
        VkSpecializationInfo specInfo{1, &specEntry, sizeof(uint32_t), &dir};
        VkComputePipelineCreateInfo blurInfo{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        blurInfo.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT,
                          ssrBlurModule, "main", &specInfo};
        blurInfo.layout = playout;
        VK(vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &blurInfo, nullptr, &ssrBlurPipe[dir]));
    }
    vkDestroyShaderModule(g_dev, ssrBlurModule, nullptr);

    VkShaderModule motionBlurModule = loadShader(shaderDir / "motion_blur.comp.spv");
    VkComputePipelineCreateInfo motionBlurPipelineInfo{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    motionBlurPipelineInfo.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT,
                                    motionBlurModule, "main", nullptr};
    motionBlurPipelineInfo.layout = playout;
    VkPipeline motionBlurPipe;
    VK(vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &motionBlurPipelineInfo, nullptr, &motionBlurPipe));
    vkDestroyShaderModule(g_dev, motionBlurModule, nullptr);

    VkShaderModule fogModule = loadShader(shaderDir / "fog.comp.spv");
    VkPipeline fogPipe = makeComputePipelineFromModule(playout, fogModule);

    constexpr nrd::Identifier nrdDIId = 1, nrdGIId = 2;
    const nrd::DenoiserDesc nrdDIDenoiser{nrdDIId, nrd::Denoiser::RELAX_DIFFUSE_SPECULAR}; // RELAX Denoiser
    const nrd::DenoiserDesc nrdGIDenoiser{nrdGIId, nrd::Denoiser::REBLUR_DIFFUSE};
    nrd::InstanceCreationDesc nrdDIInstanceDesc{};
    nrdDIInstanceDesc.denoisers = &nrdDIDenoiser;
    nrdDIInstanceDesc.denoisersNum = 1;
    nrd::InstanceCreationDesc nrdGIInstanceDesc{};
    nrdGIInstanceDesc.denoisers = &nrdGIDenoiser;
    nrdGIInstanceDesc.denoisersNum = 1;
    const nrd::LibraryDesc* nrdLibrary = nrd::GetLibraryDesc();
    nrd::IntegrationCreationDesc nrdIntegrationDesc{};
    std::snprintf(nrdIntegrationDesc.name, sizeof(nrdIntegrationDesc.name), "rtengine");
    nrdIntegrationDesc.resourceWidth = static_cast<uint16_t>(renderW);
    nrdIntegrationDesc.resourceHeight = static_cast<uint16_t>(renderH);
    nrdIntegrationDesc.queuedFrameNum = 1;
    nrdIntegrationDesc.autoWaitForIdle = false;
    nri::QueueFamilyVKDesc nrdQueueFamily{1, nri::QueueType::GRAPHICS, qf};
    nri::DeviceCreationVKDesc nrdDeviceDesc{};
    nrdDeviceDesc.vkBindingOffsets = {
        nrdLibrary->spirvBindingOffsets.samplerOffset,
        nrdLibrary->spirvBindingOffsets.textureOffset,
        nrdLibrary->spirvBindingOffsets.constantBufferOffset,
        nrdLibrary->spirvBindingOffsets.storageTextureAndBufferOffset
    };
    nrdDeviceDesc.vkExtensions.deviceExtensions = devExts.data();
    nrdDeviceDesc.vkExtensions.deviceExtensionNum = static_cast<uint32_t>(devExts.size());
    nrdDeviceDesc.vkInstance = instance;
    nrdDeviceDesc.vkDevice = g_dev;
    nrdDeviceDesc.vkPhysicalDevice = g_pd;
    nrdDeviceDesc.queueFamilies = &nrdQueueFamily;
    nrdDeviceDesc.queueFamilyNum = 1;
    nrdDeviceDesc.minorVersion = 2;
    nrd::Integration nrdDIIntegration, nrdGIIntegration;
    nrd::IntegrationCreationDesc nrdDIIntegrationDesc = nrdIntegrationDesc;
    nrdDIIntegrationDesc.resourceWidth = static_cast<uint16_t>(diW);
    nrdDIIntegrationDesc.resourceHeight = static_cast<uint16_t>(diH);
    nrd::Result nrdResult = nrdDIIntegration.RecreateVK(nrdDIIntegrationDesc, nrdDIInstanceDesc, nrdDeviceDesc);
    if (nrdResult != nrd::Result::SUCCESS) {
        std::fprintf(stderr, "NRD DI initialization failed (%u)\n", static_cast<uint32_t>(nrdResult));
        return 1;
    }
    nrdResult = nrdGIIntegration.RecreateVK(nrdIntegrationDesc, nrdGIInstanceDesc, nrdDeviceDesc);
    if (nrdResult != nrd::Result::SUCCESS) {
        std::fprintf(stderr, "NRD GI initialization failed (%u)\n", static_cast<uint32_t>(nrdResult));
        return 1;
    }
    nrd::RelaxSettings nrdDISettings{};
    nrdDISettings.enableAntiFirefly = true;
    nrdDISettings.diffuseMaxAccumulatedFrameNum = 18;
    nrdDISettings.diffuseMaxFastAccumulatedFrameNum = 1;
    nrdDISettings.historyFixFrameNum = 1;
    nrdDISettings.specularMaxAccumulatedFrameNum = 18;
    nrdDISettings.specularMaxFastAccumulatedFrameNum = 1;
    nrdDISettings.specularPrepassBlurRadius = 30.0f;
    nrdDISettings.specularPhiLuminance = 1.5f;
    nrdDISettings.atrousIterationNum = 4;
    nrdDISettings.antilagSettings.accelerationAmount = 0.8f; // default (0.7f is also aggressive, test both)
    nrdDISettings.antilagSettings.spatialSigmaScale  = 4.5f; // was 0.1f
    nrdDISettings.antilagSettings.temporalSigmaScale = 0.3f; // was 0.2f
    nrdDISettings.antilagSettings.resetAmount        = 0.8f; // uncomment to force stronger resets on large changes

    nrd::ReblurSettings nrdGISettings{};
    nrdGISettings.maxAccumulatedFrameNum = 18;
    nrdGISettings.maxFastAccumulatedFrameNum = 5;
    nrdGISettings.maxStabilizedFrameNum = 3;
    nrdResult = nrdDIIntegration.SetDenoiserSettings(nrdDIId, &nrdDISettings);
    if (nrdResult != nrd::Result::SUCCESS) {
        std::fprintf(stderr, "NRD DI configuration failed (%u)\n", static_cast<uint32_t>(nrdResult));
        return 1;
    }
    nrdResult = nrdGIIntegration.SetDenoiserSettings(nrdGIId, &nrdGISettings);
    if (nrdResult != nrd::Result::SUCCESS) {
        std::fprintf(stderr, "NRD GI configuration failed (%u)\n", static_cast<uint32_t>(nrdResult));
        return 1;
    }
    auto makeNrdResource = [](Image& image, VkFormat format) {
        nrd::Resource resource{};
        resource.vk.image = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(image.img));
        resource.vk.format = static_cast<int32_t>(format);
        resource.state = {nri::AccessBits::SHADER_RESOURCE_STORAGE,
                          nri::Layout::SHADER_RESOURCE_STORAGE,
                          nri::StageBits::COMPUTE_SHADER};
        resource.userArg = &image;
        return resource;
    };

    
    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cbai.commandPool = g_pool; cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cbai.commandBufferCount = 1;
    VkCommandBuffer cmd;
    VK(vkAllocateCommandBuffers(g_dev, &cbai, &cmd));
    VkSemaphoreCreateInfo semi{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore imageAvail;
    VK(vkCreateSemaphore(g_dev, &semi, nullptr, &imageAvail));
    std::vector<VkSemaphore> renderDone(scCount);
    for (auto& s : renderDone) VK(vkCreateSemaphore(g_dev, &semi, nullptr, &s));
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    VkFence fence;
    VK(vkCreateFence(g_dev, &fi, nullptr, &fence));
    VkQueryPoolCreateInfo qpi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qpi.queryType = VK_QUERY_TYPE_TIMESTAMP; qpi.queryCount = NSTAT + 1;
    VkQueryPool qpool;
    VK(vkCreateQueryPool(g_dev, &qpi, nullptr, &qpool));

    
    Camera cam, lastCam;
    cam.pos = world.camPos;
    cam.yaw = world.camYaw * kPi / 180.0f;
    cam.pitch = std::clamp(world.camPitch * kPi / 180.0f, -1.55f, 1.55f);
    lastCam = cam;
    bool temporal = true, spatial = true;
    constexpr uint32_t SOLARI_DI_MODE = 3u;
    uint32_t lightMode = 3;  
    float exposure = 1.0f;
    uint32_t dbg = 0, giBounces = 1, candIdx = 1;  
    const uint32_t candTable[6] = {1, 4, 8, 12, 16, 32};
    uint32_t frame = 0, numLights = 0, numTris = 0, nDir = 0;
    bool fogWasOn = false;
    uint32_t numFullTris = 0, numProxyTris = 0;
    RtProxyParams rtProxyParams;                         
    bool nrdWasEnabled = false;
    uint64_t layoutHash = 0;                             
    uint32_t cacheEntries = 0, cacheCursor = 0;          
    bool cacheClear = true;
    float gridMinV[3] = {-1, -1, -1}, gridInvV[3] = {12, 12, 12};
    double totalPower = 1.0;
    double lastTime = glfwGetTime(), titleTime = lastTime, mx = 0, my = 0;
    bool firstMouse = true;
    std::array<bool, GLFW_KEY_LAST + 1> keyWas{}, edge{};
    bool mouseWasDown = false;
    float grabDistance = 2.0f;
    double passAcc[NSTAT] = {};
    int accFrames = 0;
    const float tanHalf = std::tan(0.5f * 45.0f * kPi / 180.0f);
    const float aspect = float(W) / float(H);
    const uint32_t gx = (renderW + 7) / 8, gy = (renderH + 7) / 8;
#ifdef RTENGINE_HAS_DLSS
    auto halton = [](uint32_t index, uint32_t base) {
        float value = 0.0f, fraction = 1.0f;
        while (index) {
            fraction /= float(base);
            value += fraction * float(index % base);
            index /= base;
        }
        return value;
    };
    float lastJitterX = 0.0f, lastJitterY = 0.0f;
    sl::FrameToken* dlssFrameToken = nullptr;
#endif
    const std::vector<int> scriptKeys = [&] { return script.keys(); }();
    (void)scriptKeys;

    double lastBvhLogTime = -10.0;
    double lastRtProxyLogTime = -10.0;
    
    auto rebuildWorld = [&]() -> bool {
        Scene sc;
        sc.cellSize = world.cacheCellSize;
        sc.proxyMode = true;                             
        buildScene(world, sc);
        if (sc.truncated) std::fprintf(stderr, "warning: scene truncated (max %u triangles / %u lights)\n", MAX_TRIS, MAX_LIGHTS);
        std::vector<float> proxyVerts;
        RtProxyStats proxyStats = appendRtProxy(sc, proxyVerts, rtProxyParams);
        numFullTris = proxyStats.srcTris;
        numProxyTris = proxyStats.proxyTris;
        numTris = (uint32_t)sc.tris.size();              
        const double rtProxyLogTime = glfwGetTime();
        if (rtProxyLogTime - lastRtProxyLogTime >= 10.0) {
            std::printf("RT proxy: %u -> %u triangles\n", numFullTris, numProxyTris);
            lastRtProxyLogTime = rtProxyLogTime;
        }
        std::memcpy(vbuf.map, sc.verts.data(), sc.verts.size() * sizeof(float));
        std::memcpy(vbufRT.map, proxyVerts.data(), proxyVerts.size() * sizeof(float));
        inst[1].instanceCustomIndex = numFullTris;
        std::memcpy(instBuf.map, inst, sizeof(inst));
        std::memcpy(triBuf.map, sc.tris.data(), sc.tris.size() * sizeof(GpuTri));
        uint32_t nl = (uint32_t)sc.lights.size();
        auto mid = std::stable_partition(sc.lights.begin(), sc.lights.end(),
                                 [](const GpuLight& L) { return L.type == LIGHT_DIR; });
nDir = (uint32_t)(mid - sc.lights.begin());
        if (nl) std::memcpy(lightBuf.map, sc.lights.data(), nl * sizeof(GpuLight));
        std::vector<float> power, aprob;
        std::vector<uint32_t> aidx;
        double tp = 0;
        for (auto& L : sc.lights) { power.push_back(L.power); tp += L.power; }
        buildAlias(power, aprob, aidx);
        uint32_t* d = (uint32_t*)aliasBuf.map;
        for (uint32_t i = 0; i < nl; ++i) { std::memcpy(&d[2 * i], &aprob[i], 4); d[2 * i + 1] = aidx[i]; }
        
        std::vector<GpuBVHNode> bvhNodes;
        std::vector<GpuLight> rest(sc.lights.begin() + nDir, sc.lights.end());
buildLightBVH(rest, bvhNodes);
for (auto& nd : bvhNodes)                         
    if (nd.rightOrLeaf == 0xFFFFFFFFu) nd.leftOrLight += nDir;
    if (!bvhNodes.empty()) {
        const double now = glfwGetTime();
        if (now - lastBvhLogTime >= 10.0) {
            std::printf("BVH: %zu nodes, root power=%.4f, bmin=(%.2f,%.2f,%.2f), bmax=(%.2f,%.2f,%.2f)\n",
                    bvhNodes.size(), bvhNodes[0].power,
                    bvhNodes[0].bmin[0], bvhNodes[0].bmin[1], bvhNodes[0].bmin[2],
                    bvhNodes[0].bmax[0], bvhNodes[0].bmax[1], bvhNodes[0].bmax[2]);
            lastBvhLogTime = now;
        }
    }
    std::memcpy(lightBvhBuf.map, bvhNodes.data(), bvhNodes.size() * sizeof(GpuBVHNode));
        totalPower = tp > 0 ? tp : 1.0;
        
        std::memcpy(cacheOffBuf.map, sc.cacheOffsets.data(), sc.cacheOffsets.size() * sizeof(uint32_t));
        cacheEntries = sc.cacheTexels * 2;
        if (sc.layoutHash != layoutHash) { layoutHash = sc.layoutHash; cacheClear = true; }
        const float lo[3] = {sc.bmin.x, sc.bmin.y, sc.bmin.z}, hi[3] = {sc.bmax.x, sc.bmax.y, sc.bmax.z};
        for (int a = 0; a < 3; ++a) {
            float ext = std::max(hi[a] - lo[a], 0.1f);
            gridMinV[a] = lo[a] - ext * 0.01f;
            gridInvV[a] = float(GRID) / (ext * 1.02f);
        }
        bool structural = nl != numLights;
        numLights = nl;
        return structural;
    };
    auto flushTextures = [&]() {
        for (auto& up : world.pendingTex) uploadTexture(texArray, up);
        world.pendingTex.clear();
    };

    struct GpuCustom { VkPipeline pipe = VK_NULL_HANDLE; std::filesystem::file_time_type stamp{}; };
    std::map<std::string, GpuCustom> customGpu;
    double lastShaderPoll = 0;
    auto syncCustomShaders = [&](bool poll) {       
        for (auto it = customGpu.begin(); it != customGpu.end();) {          
            bool alive = std::any_of(world.shaders.begin(), world.shaders.end(), [&](const CustomShader& s) { return s.id == it->first; });
            if (!alive) { vkDestroyPipeline(g_dev, it->second.pipe, nullptr); it = customGpu.erase(it); } else ++it;
        }
        for (auto& s : world.shaders) {
            GpuCustom& g = customGpu[s.id];
            std::error_code ec;
            auto stamp = std::filesystem::last_write_time(s.path, ec);
            if (poll && !ec && stamp != g.stamp) s.recompile = true;         
            if (!s.recompile) continue;
            s.recompile = false;
            if (!ec) g.stamp = stamp;
            CompileResult r = compileGlsl(s.path, shaderDir, exeDir / "shader_cache", s.id);
            if (!r.ok) { std::fprintf(stderr, "shader '%s' failed to compile:\n%s\n", s.id.c_str(), r.log.c_str()); continue; }   
            VkPipeline p = makeComputePipeline(playout, r.spv);
            if (!p) { std::fprintf(stderr, "shader '%s': pipeline creation failed\n", s.id.c_str()); continue; }
            if (g.pipe) vkDestroyPipeline(g_dev, g.pipe, nullptr);
            g.pipe = p;
            std::printf("shader '%s' compiled\n", s.id.c_str());
        }
    };

    flushTextures();
    syncCustomShaders(false);
    std::printf("Controls: WASD/QE move, mouse look, left mouse grab, F5 reload script, N GI mode, L area lights, H GI rate (screen fallback 1/8), M light sampling (global/tile/BVH), T/Y reuse, G bounces (path mode), C candidates, 1/2/3 view, -/= exposure\n");

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();
        if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS) break;

        double now = glfwGetTime();
        float dt = float(now - lastTime);
        lastTime = now;

        
        for (int k = GLFW_KEY_SPACE; k <= GLFW_KEY_LAST; ++k) {
            bool down = glfwGetKey(window, k) == GLFW_PRESS;
            edge[k] = down && !keyWas[k];
            keyWas[k] = down;
        }
        const bool mouseDown = glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
        const bool mousePressed = mouseDown && !mouseWasDown;
        const bool mouseReleased = !mouseDown && mouseWasDown;
        mouseWasDown = mouseDown;
        double cx, cy;
        glfwGetCursorPos(window, &cx, &cy);
        if (firstMouse) { mx = cx; my = cy; firstMouse = false; }
        auto down = [&](int k) { return glfwGetKey(window, k) == GLFW_PRESS; };
        if (!world.camLocked) {
            cam.yaw += float(cx - mx) * 0.0025f;
            cam.pitch = std::clamp(cam.pitch - float(cy - my) * 0.0025f, -1.55f, 1.55f);
            if (world.playerController) {
                world.updatePlayer(dt, down(GLFW_KEY_W), down(GLFW_KEY_S), down(GLFW_KEY_A),
                                   down(GLFW_KEY_D), edge[GLFW_KEY_SPACE],
                                   down(GLFW_KEY_LEFT_SHIFT), down(GLFW_KEY_E),
                                   down(GLFW_KEY_Q), cam.yaw, cam.pitch);
                cam.pos = world.camPos;
            } else {
                Basis b = basisOf(cam);
                float speed = (glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ? 6.0f : 2.0f) * dt;
                const V3 camBefore = cam.pos;
                if (down(GLFW_KEY_W)) cam.pos = cam.pos + b.fwd * speed;
                if (down(GLFW_KEY_S)) cam.pos = cam.pos - b.fwd * speed;
                if (down(GLFW_KEY_D)) cam.pos = cam.pos + b.right * speed;
                if (down(GLFW_KEY_A)) cam.pos = cam.pos - b.right * speed;
                if (down(GLFW_KEY_E)) cam.pos.y += speed;
                if (down(GLFW_KEY_Q)) cam.pos.y -= speed;
                if (world.camCollide) cam.pos = world.moveCamera(camBefore, cam.pos); 
            }
        }
        const Basis grabBasis = basisOf(cam);
        if (mouseReleased && world.physics.isGrabbing()) {
            const float forward[3] = {grabBasis.fwd.x, grabBasis.fwd.y, grabBasis.fwd.z};
            world.physics.releaseGrab(forward);
        }
        if (mousePressed && !world.physics.isGrabbing()) {
            const float origin[3] = {cam.pos.x, cam.pos.y, cam.pos.z};
            const float direction[3] = {grabBasis.fwd.x, grabBasis.fwd.y, grabBasis.fwd.z};
            std::string grabbedName;
            float hitDistance = 0.0f;
            if (world.physics.raycast(origin, direction, 5.0f, grabbedName, hitDistance)) {
                grabDistance = std::max(hitDistance, 0.5f);
                const float target[3] = {
                    cam.pos.x + grabBasis.fwd.x * grabDistance,
                    cam.pos.y + grabBasis.fwd.y * grabDistance,
                    cam.pos.z + grabBasis.fwd.z * grabDistance
                };
                world.physics.beginGrab(grabbedName, target);
            }
        }
        if (world.physics.isGrabbing()) {
            const float target[3] = {
                cam.pos.x + grabBasis.fwd.x * grabDistance,
                cam.pos.y + grabBasis.fwd.y * grabDistance,
                cam.pos.z + grabBasis.fwd.z * grabDistance
            };
            world.physics.updateGrab(target);
        }
        mx = cx; my = cy;
        if (edge[GLFW_KEY_1]) dbg = 0;
        if (edge[GLFW_KEY_2]) dbg = 1;
        if (edge[GLFW_KEY_3]) dbg = 2;
        if (edge[GLFW_KEY_T]) temporal = !temporal;
        if (edge[GLFW_KEY_Y]) spatial = !spatial;
        if (edge[GLFW_KEY_G]) giBounces = (giBounces + 1) % 4;
        if (edge[GLFW_KEY_C]) candIdx = (candIdx + 1) % 6;
        if (edge[GLFW_KEY_M]) {
            lightMode = (lightMode + 1) % (SOLARI_DI_MODE + 1);
            frame = 0;
        }
        if (edge[GLFW_KEY_N]) world.giMode = (world.giMode + 1) % 3;                  
        if (edge[GLFW_KEY_H]) {
            if (world.giMode == 2) world.giOffscreenRate = world.giOffscreenRate == 1 ? 8 : 1;
            else world.giRate = world.giRate == 1 ? 2 : 1;
        }
        if (edge[GLFW_KEY_L]) { world.areaLights = !world.areaLights; world.dirty = true; }   
        if (edge[GLFW_KEY_B]) world.denoise = world.denoise > 0.0f ? 0.0f : 1.0f;     
        if (edge[GLFW_KEY_K]) world.camCollide = !world.camCollide;                   
        if (down(GLFW_KEY_EQUAL)) exposure *= std::exp(dt);
        if (down(GLFW_KEY_MINUS)) exposure /= std::exp(dt);

        
        VK(vkWaitForFences(g_dev, 1, &fence, VK_TRUE, UINT64_MAX));
        if (frame > 0 && tsBits > 0) {
            uint64_t ts[NSTAT + 1];
            if (vkGetQueryPoolResults(g_dev, qpool, 0, NSTAT + 1, sizeof(ts), ts, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
                for (int i = 0; i < NSTAT; ++i) passAcc[i] += double((ts[i + 1] - ts[i]) & tsMask) * tsPeriod * 1e-6;
                ++accFrames;
            }
        }

        
        world.time = float(now); world.dt = dt; world.frame = frame;
        world.camPos = cam.pos; world.camYaw = cam.yaw * 180.0f / kPi; world.camPitch = cam.pitch * 180.0f / kPi;
        world.camChanged = false;
        if (edge[GLFW_KEY_F5]) {
            std::printf("reloading script...\n");
            world.clearScene();
            Script fresh(world);
            if (!script.name.empty() && script.name != "<built-in>" && fresh.loadFile(script.name)) { script.events = fresh.events; script.runStart(); }
            else { script.loadText(kDefaultScript, "<built-in>"); script.runStart(); }
            if (world.dlssMode != activeDlssMode) {
                std::fprintf(stderr, "DLSS mode changes require restarting the renderer; keeping the active mode\n");
                world.dlssMode = activeDlssMode;
            }
            frame = 0;
        }
        for (int k : script.keys()) if (k != GLFW_KEY_F5 && edge[k]) script.fireKey(k);
        script.update(dt);
        UiGpuFrameData uiData{};
        uiData.fontEnabled = g_uiFontAtlasReady ? 1u : 0u;
        const uint32_t uiSourceCount = static_cast<uint32_t>(
            std::min<size_t>(world.ui.size(), MAX_UI_ELEMENTS));
        auto fillUiElement = [&](UiGpuElement& target, const UiElement& source,
                                 const char* text, size_t textLength,
                                 float x, float y, float height,
                                 float r, float g, float b) {
            target.rect[0] = x;
            target.rect[1] = y;
            target.rect[2] = source.type == UiElementType::Panel ? source.width : height;
            target.rect[3] = height;
            target.color[0] = r;
            target.color[1] = g;
            target.color[2] = b;
            target.color[3] = source.alpha;
            target.meta[0] = source.type == UiElementType::Text ? 1u :
                             source.type == UiElementType::GpuStats ? 2u : 0u;
            target.meta[1] = 1u;
            target.meta[2] = static_cast<uint32_t>(std::min<size_t>(textLength, MAX_UI_TEXT_CHARS));
            float textAdvance = 0.0f;
            for (uint32_t c = 0; c < target.meta[2]; ++c) {
                target.chars[c] = static_cast<unsigned char>(text[c]);
                uint32_t glyph = target.chars[c] >= UI_FONT_FIRST_CHAR &&
                                 target.chars[c] < UI_FONT_FIRST_CHAR + UI_FONT_GLYPH_COUNT
                    ? target.chars[c] - UI_FONT_FIRST_CHAR
                    : static_cast<uint32_t>('?' - UI_FONT_FIRST_CHAR);
                target.advances[c] = g_uiFontAtlasReady ? g_uiFontAdvances[glyph] : 6u;
                textAdvance += static_cast<float>(target.advances[c]);
            }
            if (source.type != UiElementType::Panel) {
                float textWidthInFontUnits = g_uiFontAtlasReady
                    ? textAdvance / static_cast<float>(UI_FONT_HEIGHT)
                    : 6.0f / 7.0f * static_cast<float>(target.meta[2]);
                target.rect[3] = height * textWidthInFontUnits *
                                 float(renderH) / float(renderW);
            }
        };
        for (uint32_t i = 0; i < uiSourceCount; ++i) {
            const UiElement& source = world.ui[i];
            if (!source.visible) continue;
            if (source.type == UiElementType::GpuStats) {
                if (uiData.count + 1 >= MAX_UI_ELEMENTS) continue;
                char fps[32];
                char ms[32];
                const float fpsValue = world.gpuFrameMs > 0.0f
                    ? 1000.0f / world.gpuFrameMs : 0.0f;
                std::snprintf(fps, sizeof(fps), "%.0f FPS", fpsValue);
                std::snprintf(ms, sizeof(ms), "%.2f ms", world.gpuFrameMs);
                UiGpuElement& fpsTarget = uiData.elements[uiData.count++];
                fillUiElement(fpsTarget, source, fps, std::strlen(fps),
                              source.x, source.y, source.height,
                              source.color.x, source.color.y, source.color.z);
                UiGpuElement& msTarget = uiData.elements[uiData.count++];
                fillUiElement(msTarget, source, ms, std::strlen(ms),
                              source.x, source.y + source.height * 1.45f,
                              source.height * 0.55f,
                              0.45f, 0.48f, 0.52f);
                continue;
            }
            UiGpuElement& target = uiData.elements[uiData.count++];
            const char* text = source.text.c_str();
            size_t textLength = source.text.size();
            fillUiElement(target, source, text, textLength,
                          source.x, source.y, source.height,
                          source.color.x, source.color.y, source.color.z);
        }
        const size_t uiFrameDataSize = offsetof(UiGpuFrameData, elements) +
                                       uiData.count * sizeof(UiGpuElement);
        std::memcpy(uiBuf.map, &uiData, uiFrameDataSize);

        // World-space text, sorted far to near so transparent text blends correctly.
        WorldTextFrameData textData{};
        for (uint32_t g = 0; g < UI_FONT_GLYPH_COUNT; ++g)
            textData.advances[g] = g_uiFontAtlasReady ? g_uiFontAdvances[g] : 6u;
        std::vector<const TextDef*> sortedTexts;
        for (const TextDef& x : world.texts)
            if (x.visible && x.alpha > 0.0f && !x.text.empty()) sortedTexts.push_back(&x);
        std::sort(sortedTexts.begin(), sortedTexts.end(), [&](const TextDef* a, const TextDef* b) {
            if (a->onTop != b->onTop) return b->onTop;
            return length(a->pos - cam.pos) > length(b->pos - cam.pos);
        });
        for (const TextDef* x : sortedTexts) {
            if (textData.count >= MAX_WORLD_TEXTS) break;
            WorldTextGpu& g = textData.texts[textData.count++];
            const V3 right = rotateEuler({1, 0, 0}, x->rot), up = rotateEuler({0, 1, 0}, x->rot);
            const uint32_t n = static_cast<uint32_t>(std::min<size_t>(x->text.size(), MAX_WORLD_TEXT_CHARS));
            float width = 0.0f;
            for (uint32_t c = 0; c < n; ++c) {
                uint32_t ch = static_cast<unsigned char>(x->text[c]);
                if (ch < UI_FONT_FIRST_CHAR || ch >= UI_FONT_FIRST_CHAR + UI_FONT_GLYPH_COUNT) ch = '?';
                g.chars[c / 4] |= ch << ((c % 4) * 8);
                width += static_cast<float>(textData.advances[ch - UI_FONT_FIRST_CHAR]);
            }
            const float origin[4] = {x->pos.x, x->pos.y, x->pos.z, x->size};
            const float axisX[4] = {right.x, right.y, right.z, width};
            const float axisY[4] = {up.x, up.y, up.z, x->emission};
            const float color[4] = {x->color.x, x->color.y, x->color.z, x->alpha};
            std::memcpy(g.origin, origin, sizeof(origin));
            std::memcpy(g.right, axisX, sizeof(axisX));
            std::memcpy(g.up, axisY, sizeof(axisY));
            std::memcpy(g.color, color, sizeof(color));
            g.meta[0] = n;
            g.meta[1] = x->billboard ? 1u : 0u;
            g.meta[2] = x->onTop ? 1u : 0u;
        }
        std::memcpy(static_cast<uint8_t*>(uiBuf.map) + offsetof(UiGpuBuffer, world), &textData,
                    offsetof(WorldTextFrameData, texts) + textData.count * sizeof(WorldTextGpu));
        
        for (auto& s : world.sounds) {
            if (!s.spatial || !world.audio.isPlaying(s.name)) continue;
            V3 delta = s.pos - cam.pos;
            float dist = length(delta);
            float r = std::max(s.range, 0.01f);
            float atten = 1.0f / (1.0f + (dist / r) * (dist / r));
            Basis sb = basisOf(cam);
            float pan = dist > 1e-4f ? std::clamp(dot(delta * (1.0f / dist), sb.right), -1.0f, 1.0f) : 0.0f;
            world.audio.setVolume(s.name, s.volume * atten);
            world.audio.setPan(s.name, pan);
        }
        world.updatePhysics(dt);
        world.updateAnimations(dt);
        if (world.camChanged) {                          
            cam.pos = world.camPos;
            cam.yaw = world.camYaw * kPi / 180.0f;
            cam.pitch = std::clamp(world.camPitch * kPi / 180.0f, -1.55f, 1.55f);
            lastCam = cam;
            frame = 0;
        }
        flushTextures();
        bool rebuilt = false;
        if (world.dirty) {
            if (rebuildWorld()) frame = 0;               
            world.dirty = false;
            rebuilt = true;
        }
        const bool pollShaders = now - lastShaderPoll > 0.5;
        if (pollShaders) lastShaderPoll = now;
        syncCustomShaders(pollShaders);

        VK(vkResetFences(g_dev, 1, &fence));
        uint32_t imageIndex;
        VkResult ar = vkAcquireNextImageKHR(g_dev, swapchain, UINT64_MAX, imageAvail, VK_NULL_HANDLE, &imageIndex);
        if (ar == VK_ERROR_OUT_OF_DATE_KHR) break;

        
        Basis cb_ = basisOf(cam), pb = basisOf(lastCam);
        FrameUBO u{};
        setV(u.camPos, cam.pos);   setV(u.camFwd, cb_.fwd);
        setV(u.camRight, cb_.right * (tanHalf * aspect)); setV(u.camUp, cb_.up * tanHalf);
        setV(u.prevPos, lastCam.pos); setV(u.prevFwd, pb.fwd);
        setV(u.prevRight, pb.right * (tanHalf * aspect)); setV(u.prevUp, pb.up * tanHalf);
        u.misc0[0] = renderW; u.misc0[1] = renderH; u.misc0[2] = frame; u.misc0[3] = (temporal ? 1u : 0u) | (spatial ? 2u : 0u);
        u.misc1[0] = numLights; u.misc1[1] = dbg; u.misc1[2] = giBounces; u.misc1[3] = candTable[candIdx];
        u.params[0] = exposure; u.params[1] = 32.0f; u.params[2] = 12.0f; u.params[3] = 10.0f;   
        u.misc2[0] = tilesX; u.misc2[1] = lightMode == SOLARI_DI_MODE ? 2u : lightMode; u.misc2[2] = nDir;
        u.misc2[3] = lightMode == SOLARI_DI_MODE ? 1u : 0u;
        u.params2[0] = float(1.0 / totalPower); u.params2[1] = tileCutoff; u.params2[2] = 16.0f;
        u.params2[3] = 2.0f * tanHalf / float(renderH);    
        for (int a = 0; a < 3; ++a) { u.gridMin[a] = gridMinV[a]; u.gridInvCell[a] = gridInvV[a]; u.gridDim[a] = GRID; }
        const uint32_t cacheBudget = std::min(cacheEntries, std::min(131072u, std::max(8192u, cacheEntries / 6u)));   
        u.misc3[0] = (uint32_t)world.giMode; u.misc3[1] = (uint32_t)world.giRate;
        u.misc3[2] = 2; u.misc3[3] = world.giOffscreenRate;                       
        u.misc4[0] = cacheBudget; u.misc4[1] = cacheCursor; u.misc4[2] = cacheEntries; u.misc4[3] = numTris;
                const bool nrdEnabled = world.denoise > 0.0f;
        u.params3[0] = 2.5f; u.params3[1] = 12.0f; u.params3[2] = world.denoise; u.params3[3] = world.ssrBlur;
        u.ssrParams[0] = world.ssrOpacity; u.ssrParams[1] = world.ssrEdgeFade; u.ssrParams[2] = world.ssrTemporal; u.ssrParams[3] = world.ssrRt;
        u.motionBlurParams[0] = world.motionBlur; u.motionBlurParams[1] = 24.0f;
        setV(u.skyZenith,  world.skyZenith  * world.skyIntensity);
        setV(u.skyHorizon, world.skyHorizon * world.skyIntensity);                                 
#ifdef RTENGINE_HAS_DLSS
        float jitterX = 0.0f, jitterY = 0.0f;
        if (dlssActive) {
            jitterX = halton(frame + 1, 2) - 0.5f;
            jitterY = halton(frame + 1, 3) - 0.5f;
        }
        u.jitter[0] = jitterX; u.jitter[1] = jitterY;
        u.jitter[2] = frame == 0 ? jitterX : lastJitterX;
        u.jitter[3] = frame == 0 ? jitterY : lastJitterY;
        if (dlssActive) {
            if (slGetNewFrameToken(dlssFrameToken, &frame) != sl::Result::eOk || !dlssFrameToken) {
                std::fprintf(stderr, "DLSS frame-token creation failed\n");
                return 1;
            }
            sl::Constants constants = makeDLSSConstants(cam, tanHalf, aspect, {jitterX, jitterY}, frame == 0);
            if (slSetConstants(constants, *dlssFrameToken, dlssViewport) != sl::Result::eOk) {
                std::fprintf(stderr, "DLSS camera constants were rejected\n");
                return 1;
            }
        }
#endif
        const bool fogOn = world.fogEnabled && world.fogDensity > 0.0f;
        setV(u.fogColor, world.fogColor); u.fogColor[3] = world.fogIntensity;
        u.fogParams[0] = world.fogDensity; u.fogParams[1] = world.fogAnisotropy;
        u.fogParams[2] = world.fogHeightFalloff; u.fogParams[3] = world.fogBaseHeight;
        u.fogParams2[0] = world.fogDistance; u.fogParams2[1] = float(world.fogSteps);
        u.fogParams2[2] = world.fogTemporal; u.fogParams2[3] = world.fogAmbient;
        u.fogParams3[0] = fogOn ? 1.0f : 0.0f;
        u.fogParams3[1] = fogOn && fogWasOn ? 1.0f : 0.0f;
        fogWasOn = fogOn;
        std::memcpy(uboBuf.map, &u, sizeof(u));

        if (nrdEnabled) {
            nrdDIIntegration.NewFrame();
            nrdGIIntegration.NewFrame();
            auto setNrdCommon = [&](nrd::CommonSettings& settings, uint32_t width, uint32_t height) {
                setViewToClip(settings.viewToClipMatrix, tanHalf, aspect);
                std::memcpy(settings.viewToClipMatrixPrev, settings.viewToClipMatrix, sizeof(settings.viewToClipMatrix));
                setWorldToView(settings.worldToViewMatrix, cam);
                setWorldToView(settings.worldToViewMatrixPrev, lastCam);
                settings.resourceSize[0] = settings.resourceSizePrev[0] = static_cast<uint16_t>(width);
                settings.resourceSize[1] = settings.resourceSizePrev[1] = static_cast<uint16_t>(height);
                settings.rectSize[0] = settings.rectSizePrev[0] = static_cast<uint16_t>(width);
                settings.rectSize[1] = settings.rectSizePrev[1] = static_cast<uint16_t>(height);
                settings.motionVectorScale[0] = settings.motionVectorScale[1] = 1.0f;
                settings.motionVectorScale[2] = 0.0f;
                settings.isMotionVectorInWorldSpace = false;
                settings.cameraJitter[0] = u.jitter[0];
                settings.cameraJitter[1] = u.jitter[1];
                settings.cameraJitterPrev[0] = u.jitter[2];
                settings.cameraJitterPrev[1] = u.jitter[3];
                settings.denoisingRange = 50000.0f;
                settings.timeDeltaBetweenFrames = dt * 1000.0f;
                settings.frameIndex = frame;
                settings.accumulationMode = (!nrdWasEnabled || frame == 0)
                    ? nrd::AccumulationMode::CLEAR_AND_RESTART : nrd::AccumulationMode::CONTINUE;
            };
            nrd::CommonSettings nrdDICommon{}, nrdGICommon{};
            setNrdCommon(nrdDICommon, diW, diH);
            setNrdCommon(nrdGICommon, renderW, renderH);
            if (nrdDIIntegration.SetCommonSettings(nrdDICommon) != nrd::Result::SUCCESS ||
                nrdGIIntegration.SetCommonSettings(nrdGICommon) != nrd::Result::SUCCESS) {
                std::fprintf(stderr, "NRD common settings rejected\n");
                return 1;
            }
            nrd::CommonSettings common = {};  // or your existing variable
common.disocclusionThreshold = 0.01f;
        }

        // Solar DI writes its history in spatial, so route it directly to the ping-pong target.
        const uint32_t frameIdx = frame & 1u;
        const bool solarDi = lightMode == SOLARI_DI_MODE;
        VkDescriptorImageInfo diReservoirInfos[4] = {
            {VK_NULL_HANDLE, solarDi ? resT[frameIdx].view : resInit.view, VK_IMAGE_LAYOUT_GENERAL},
            {VK_NULL_HANDLE, solarDi ? resInit.view : resT[frameIdx].view, VK_IMAGE_LAYOUT_GENERAL},
            {VK_NULL_HANDLE, solarDi ? resTS[frameIdx].view : resInitS.view, VK_IMAGE_LAYOUT_GENERAL},
            {VK_NULL_HANDLE, solarDi ? resInitS.view : resTS[frameIdx].view, VK_IMAGE_LAYOUT_GENERAL}
        };
        const uint32_t diReservoirBindings[4] = {7, 8, 50, 51};
        VkWriteDescriptorSet diReservoirWrites[4]{};
        for (uint32_t i = 0; i < 4; ++i) {
            diReservoirWrites[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            diReservoirWrites[i].dstSet = sets[frameIdx];
            diReservoirWrites[i].dstBinding = diReservoirBindings[i];
            diReservoirWrites[i].descriptorCount = 1;
            diReservoirWrites[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            diReservoirWrites[i].pImageInfo = &diReservoirInfos[i];
        }
        vkUpdateDescriptorSets(g_dev, 4, diReservoirWrites, 0, nullptr);

        VK(vkResetCommandBuffer(cmd, 0));
        VkCommandBufferBeginInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK(vkBeginCommandBuffer(cmd, &cbi));
        vkCmdResetQueryPool(cmd, qpool, 0, NSTAT + 1);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, playout, 0, 1, &sets[frame & 1], 0, nullptr);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, qpool, 0);

        if (rebuilt) {                                   
            recordBuild(cmd, blas, blasGeom, numFullTris);
            recordBuild(cmd, blasRT, blasGeomRT, numProxyTris);
            VkMemoryBarrier asb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            asb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
            asb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                                 0, 1, &asb, 0, nullptr, 0, nullptr);
            recordBuild(cmd, tlas, tlasGeom, 2);
            asb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 0, 1, &asb, 0, nullptr, 0, nullptr);
        }

        if (cacheClear) {                                
            vkCmdFillBuffer(cmd, cacheIrr.buf, 0, VK_WHOLE_SIZE, 0);
            vkCmdFillBuffer(cmd, cacheRes.buf, 0, VK_WHOLE_SIZE, 0);
            VkMemoryBarrier fb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            fb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            fb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &fb, 0, nullptr, 0, nullptr);
            cacheClear = false;
        }

        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        auto runCustom = [&](int stage) {
    for (auto& s : world.shaders) {
        if (s.stage != stage) continue;
        auto it = customGpu.find(s.id);
        if (it == customGpu.end() || !it->second.pipe) { s.runOnce = 0; continue; }
        if (!s.enabled && s.runOnce == 0) continue;
        if (s.runOnce > 0) --s.runOnce;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, it->second.pipe);
        vkCmdPushConstants(cmd, playout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(s.pc), s.pc);
        if (s.customGroups) vkCmdDispatch(cmd, s.groups[0], s.groups[1], s.groups[2]);
        else vkCmdDispatch(cmd, gx, gy, 1);
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    }
};
        for (int i = 0; i < NP; ++i) {
            if (i == 9) {   
                VkDescriptorSet ssrSet = nrdEnabled ? compositeSets[frame & 1] : sets[frame & 1];   
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, ssrPipe);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, playout, 0, 1, &ssrSet, 0, nullptr);
                vkCmdDispatch(cmd, (diW + 7) / 8, (diH + 7) / 8, 1);
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
                for (int dir = 0; dir < 3; ++dir) {   
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, ssrBlurPipe[dir]);
                    vkCmdDispatch(cmd, (diW + 7) / 8, (diH + 7) / 8, 1);
                    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
                }
            }
            if (i == 9 && fogOn) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, fogPipe);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, playout, 0, 1, &sets[frame & 1], 0, nullptr);
                // One texel per 16x16 pixels, 8x8 texels per group.
                vkCmdDispatch(cmd, (renderW + 127) / 128, (renderH + 127) / 128, 1);
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
            }
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipes[i]);
        VkDescriptorSet passSet = i == 9 && nrdEnabled ? compositeSets[frame & 1] : sets[frame & 1];
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, playout, 0, 1, &passSet, 0, nullptr);
            if (i == 1) { if (rebuilt) vkCmdDispatch(cmd, GRID, GRID, GRID); }          
            else if (i == 2) { if (lightMode == 1) vkCmdDispatch(cmd, tilesX, tilesY, 1); } 
            else if (i == 6) { if (world.giMode > 0 && cacheBudget > 0) vkCmdDispatch(cmd, (cacheBudget + 63) / 64, 1, 1); }   
            else vkCmdDispatch(cmd, gx, gy, 1);
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
            if (i == 5) {
                for (VkPipeline specPipe : specPipes) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, specPipe);
                    vkCmdDispatch(cmd, gx, gy, 1);
                    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb,
                                         0, nullptr, 0, nullptr);
                }
            }
        if (i == 0) runCustom(0);          
        if (i == 8) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qpool, 9);
        else if (i == 9) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qpool, 11);
        else vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qpool, (uint32_t)i + 1);
#ifdef RTENGINE_HAS_DLSS
        if (i == 8 && dlssActive && !nrdEnabled) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, nrdPrepPipe);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, playout, 0, 1, &sets[frame & 1], 0, nullptr);
            vkCmdDispatch(cmd, gx, gy, 1);
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 0, 1, &mb, 0, nullptr, 0, nullptr);
        }
#endif
        if (i == 8 && nrdEnabled) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, nrdPrepPipe);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, playout, 0, 1, &sets[frame & 1], 0, nullptr);
            vkCmdDispatch(cmd, gx, gy, 1);
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 0, 1, &mb, 0, nullptr, 0, nullptr);

            nrd::ResourceSnapshot diSnapshot;
            nrd::ResourceSnapshot giSnapshot;
            diSnapshot.restoreInitialState = giSnapshot.restoreInitialState = true;
            diSnapshot.SetResource(nrd::ResourceType::IN_MV, makeNrdResource(nrdDIHalfMotion, VK_FORMAT_R16G16_SFLOAT));
            diSnapshot.SetResource(nrd::ResourceType::IN_NORMAL_ROUGHNESS,
                                   makeNrdResource(nrdDIHalfNormalRoughness, VK_FORMAT_A2B10G10R10_UNORM_PACK32));
            diSnapshot.SetResource(nrd::ResourceType::IN_VIEWZ, makeNrdResource(nrdDIHalfViewZ, VK_FORMAT_R32_SFLOAT));
            diSnapshot.SetResource(nrd::ResourceType::IN_DIFF_RADIANCE_HITDIST, makeNrdResource(nrdDIHalfInput, F16));
            diSnapshot.SetResource(nrd::ResourceType::OUT_DIFF_RADIANCE_HITDIST, makeNrdResource(nrdDIHalfOutput, F16));
            diSnapshot.SetResource(nrd::ResourceType::IN_SPEC_RADIANCE_HITDIST, makeNrdResource(nrdDIHalfSpecInput, F16));
            diSnapshot.SetResource(nrd::ResourceType::OUT_SPEC_RADIANCE_HITDIST, makeNrdResource(nrdDIHalfSpecOutput, F16));
            nrd::Resource motion = makeNrdResource(nrdMotion, VK_FORMAT_R16G16_SFLOAT);
            nrd::Resource normalRoughness = makeNrdResource(nrdNormalRoughness, VK_FORMAT_A2B10G10R10_UNORM_PACK32);
            nrd::Resource viewZ = makeNrdResource(nrdViewZ, VK_FORMAT_R32_SFLOAT);
            giSnapshot.SetResource(nrd::ResourceType::IN_MV, motion);
            giSnapshot.SetResource(nrd::ResourceType::IN_NORMAL_ROUGHNESS, normalRoughness);
            giSnapshot.SetResource(nrd::ResourceType::IN_VIEWZ, viewZ);
            giSnapshot.SetResource(nrd::ResourceType::IN_DIFF_RADIANCE_HITDIST, makeNrdResource(nrdGIInput, F16));
            giSnapshot.SetResource(nrd::ResourceType::OUT_DIFF_RADIANCE_HITDIST, makeNrdResource(nrdGIOutput, F16));

            nri::CommandBufferVKDesc nrdCommandBuffer{};
            nrdCommandBuffer.vkCommandBuffer = cmd;
            nrdCommandBuffer.queueType = nri::QueueType::GRAPHICS;
            nrdDIIntegration.DenoiseVK(&nrdDIId, 1, nrdCommandBuffer, diSnapshot);
            nrdGIIntegration.DenoiseVK(&nrdGIId, 1, nrdCommandBuffer, giSnapshot);
            VkMemoryBarrier diUpsampleBarrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            diUpsampleBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            diUpsampleBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 0, 1, &diUpsampleBarrier, 0, nullptr, 0, nullptr);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, nrdDIUpsamplePipe);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, playout, 0, 1, &compositeSets[frame & 1], 0, nullptr);
            vkCmdDispatch(cmd, gx, gy, 1);
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 0, 1, &mb, 0, nullptr, 0, nullptr);
        }
        if (i == 8) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qpool, 10);
    }
    runCustom(1);                          

    if (world.motionBlur > 0.0f) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, motionBlurPipe);
        VkDescriptorSet motionBlurSet = sets[frame & 1];
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, playout, 0, 1, &motionBlurSet, 0, nullptr);
        vkCmdDispatch(cmd, gx, gy, 1);
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             0, 1, &mb, 0, nullptr, 0, nullptr);
    }

#ifdef RTENGINE_HAS_DLSS
        VkImage sourceImage = world.motionBlur > 0.0f ? motionBlurImg.img : finalImg.img;
        VkDeviceMemory sourceMemory = world.motionBlur > 0.0f ? motionBlurImg.mem : finalImg.mem;
        VkImageView sourceView = world.motionBlur > 0.0f ? motionBlurImg.view : finalImg.view;
        uint32_t sourceWidth = renderW, sourceHeight = renderH;
        if (dlssActive) {
            sl::Resource colorIn{sl::ResourceType::eTex2d, reinterpret_cast<void*>(sourceImage),
                                 reinterpret_cast<void*>(sourceMemory), reinterpret_cast<void*>(sourceView),
                                 VK_IMAGE_LAYOUT_GENERAL};
            sl::Resource colorOut{sl::ResourceType::eTex2d, reinterpret_cast<void*>(dlssOutput.img),
                                  reinterpret_cast<void*>(dlssOutput.mem), reinterpret_cast<void*>(dlssOutput.view),
                                  VK_IMAGE_LAYOUT_GENERAL};
            sl::Resource depth{sl::ResourceType::eTex2d, reinterpret_cast<void*>(nrdViewZ.img),
                               reinterpret_cast<void*>(nrdViewZ.mem), reinterpret_cast<void*>(nrdViewZ.view),
                               VK_IMAGE_LAYOUT_GENERAL};
            sl::Resource motion{sl::ResourceType::eTex2d, reinterpret_cast<void*>(nrdMotion.img),
                                reinterpret_cast<void*>(nrdMotion.mem), reinterpret_cast<void*>(nrdMotion.view),
                                VK_IMAGE_LAYOUT_GENERAL};
            auto describeResource = [](sl::Resource& resource, uint32_t width, uint32_t height, VkFormat format, VkImageUsageFlags usage) {
                resource.width = width;
                resource.height = height;
                resource.nativeFormat = static_cast<uint32_t>(format);
                resource.mipLevels = 1;
                resource.arrayLayers = 1;
                resource.usage = usage;
            };
            describeResource(colorIn, renderW, renderH, R8,
                             VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
            describeResource(colorOut, W, H, R8,
                             VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            describeResource(depth, renderW, renderH, VK_FORMAT_R32_SFLOAT,
                             VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
            describeResource(motion, renderW, renderH, VK_FORMAT_R16G16_SFLOAT,
                             VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
            const sl::Extent inputExtent{0, 0, renderW, renderH};
            const sl::Extent outputExtent{0, 0, W, H};
            sl::ResourceTag dlssTags[] = {
                {&colorIn, sl::kBufferTypeScalingInputColor, sl::eOnlyValidNow, &inputExtent},
                {&colorOut, sl::kBufferTypeScalingOutputColor, sl::eOnlyValidNow, &outputExtent},
                {&depth, sl::kBufferTypeLinearDepth, sl::eOnlyValidNow, &inputExtent},
                {&motion, sl::kBufferTypeMotionVectors, sl::eOnlyValidNow, &inputExtent}
            };
            if (slSetTagForFrame(*dlssFrameToken, dlssViewport, dlssTags, 4,
                                     reinterpret_cast<sl::CommandBuffer*>(cmd)) != sl::Result::eOk) {
                std::fprintf(stderr, "DLSS input tagging failed\n");
                return 1;
            }
            const sl::BaseStructure* dlssInputs[] = {&dlssViewport};
            if (slEvaluateFeature(sl::kFeatureDLSS, *dlssFrameToken, dlssInputs, 1,
                                      reinterpret_cast<sl::CommandBuffer*>(cmd)) != sl::Result::eOk) {
                std::fprintf(stderr, "DLSS evaluation failed\n");
                return 1;
            }
            sourceImage = dlssOutput.img;
            sourceWidth = W;
            sourceHeight = H;
        }
#else
        VkImage sourceImage = world.motionBlur > 0.0f ? motionBlurImg.img : finalImg.img;
        uint32_t sourceWidth = renderW, sourceHeight = renderH;
#endif

        auto imgBarrier = [&](VkImage im, VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst) {
            VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            ib.oldLayout = from; ib.newLayout = to; ib.srcAccessMask = src; ib.dstAccessMask = dst;
            ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            ib.image = im; ib.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            return ib;
        };
        VkImage sc = scImages[imageIndex];
        VkImageMemoryBarrier toBlit[2] = {
            imgBarrier(sourceImage, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
            imgBarrier(sc, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT)};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 2, toBlit);

        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.srcOffsets[1] = {(int32_t)sourceWidth, (int32_t)sourceHeight, 1};
        blit.dstOffsets[1] = {(int32_t)ext.width, (int32_t)ext.height, 1};
        vkCmdBlitImage(cmd, sourceImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sc, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);

        VkImageMemoryBarrier fromBlit[2] = {
            imgBarrier(sourceImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT),
            imgBarrier(sc, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_WRITE_BIT, 0)};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                             0, 0, nullptr, 0, nullptr, 2, fromBlit);
        VK(vkEndCommandBuffer(cmd));

        VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.waitSemaphoreCount = 1; si.pWaitSemaphores = &imageAvail; si.pWaitDstStageMask = &waitStage;
        si.commandBufferCount = 1; si.pCommandBuffers = &cmd;
        si.signalSemaphoreCount = 1; si.pSignalSemaphores = &renderDone[imageIndex];
        VK(vkQueueSubmit(g_queue, 1, &si, fence));

        VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        pi.waitSemaphoreCount = 1; pi.pWaitSemaphores = &renderDone[imageIndex];
        pi.swapchainCount = 1; pi.pSwapchains = &swapchain; pi.pImageIndices = &imageIndex;
        vkQueuePresentKHR(g_queue, &pi);

#ifdef RTENGINE_HAS_DLSS
        lastJitterX = jitterX;
        lastJitterY = jitterY;
#endif
        lastCam = cam;
        world.capturePreviousTransforms();
        ++frame;
        nrdWasEnabled = nrdEnabled;
        if (world.giMode > 0 && cacheEntries > 0) cacheCursor = (cacheCursor + cacheBudget) % cacheEntries;

        
        if (now - titleTime > 1.0 && accFrames > 0) {
            double total = 0;
            for (double a : passAcc) total += a;
            world.gpuFrameMs = static_cast<float>(total / accFrames);
            char title[300];
            std::snprintf(title, sizeof(title),
                          "game - GPU %.2f ms %zu objects %u lights (area:%s), DI:%s GI:%s rate:%d temporal:%s spatial:%s DI cand:%u bounces:%u view:%u",
                          total / accFrames, world.objects.size(), numLights, world.areaLights ? "on" : "off",
            (lightMode == 0 ? "global" : lightMode == 1 ? "tile/grid" : lightMode == 2 ? "BVH" : "solaridi"),
                          world.giMode == 0 ? "path" : world.giMode == 1 ? "surface cache" : "screen+BVH",
                          world.giMode == 2 ? (int)world.giOffscreenRate : world.giRate,
                          temporal ? "on" : "off", spatial ? "on" : "off", candTable[candIdx], giBounces, dbg);
            glfwSetWindowTitle(window, title);
            std::printf("GPU ms (avg of %d):", accFrames);
            for (int i = 0; i < NSTAT; ++i) std::printf("  %s %.2f", passNames[i], passAcc[i] / accFrames);
            std::printf("\n");
            for (double& a : passAcc) a = 0;
            accFrames = 0;
            titleTime = now;
        }
    }

    vkDeviceWaitIdle(g_dev);
    world.audio.shutdown();
#ifdef RTENGINE_HAS_DLSS
    if (streamlineInitialized && slShutdown() != sl::Result::eOk)
        std::fprintf(stderr, "Streamline shutdown reported an error\n");
#endif
    glfwTerminate();
    return 0;
}