#include "brocompositor/linux/cpu_mapping.h"

#include "linux/drm_util.h"

#include <drm_fourcc.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace brocompositor::wl {

std::unique_ptr<CpuMapping> CpuMapping::map(const SharedImage& image, bool write) {
    if (image.planes.size() != 1) return nullptr;
    if (image.width == 0 || image.height == 0 || image.width > 16384 || image.height > 16384) return nullptr;
    if (image.type == ImageHandleType::DmaBuf && image.drm_modifier != DRM_FORMAT_MOD_LINEAR) return nullptr;
    if (image.type != ImageHandleType::DmaBuf && image.type != ImageHandleType::ShmFd) return nullptr;
    uint32_t fourcc = image.drm_format;
    if (bytes_per_pixel(fourcc) != 4) return nullptr;
    if (image.planes[0].handle.value > uint64_t(INT32_MAX)) return nullptr;
    int fd = int(image.planes[0].handle.value);
    if (fd < 0) return nullptr;
    const SharedPlane& p = image.planes[0];
    const size_t rowBytes = size_t(image.width) * 4;
    if (size_t(p.stride) < rowBytes) return nullptr;
    if (size_t(p.stride) > (SIZE_MAX - size_t(p.offset)) / size_t(image.height)) return nullptr;
    const size_t need = size_t(p.offset) + size_t(p.stride) * size_t(image.height);
    if (need == 0) return nullptr;
    size_t length = 0;
    if (image.type == ImageHandleType::ShmFd) {
        struct stat st {};
        if (fstat(fd, &st) != 0 || st.st_size < 0 || size_t(st.st_size) < need) return nullptr;
        length = size_t(st.st_size);
    } else {
        off_t end = lseek(fd, 0, SEEK_END);
        if (end < 0 || size_t(end) < need) return nullptr;
        length = size_t(end);
    }
    int prot = PROT_READ | (write ? PROT_WRITE : 0);
    void* base = mmap(nullptr, length, prot, MAP_SHARED, fd, 0);
    if (base == MAP_FAILED) return nullptr;
    int syncFd = -1;
    if (image.type == ImageHandleType::DmaBuf) {
        syncFd = fcntl(fd, F_DUPFD_CLOEXEC, 3);
        if (syncFd < 0) {
            munmap(base, length);
            return nullptr;
        }
    }
    auto m = std::unique_ptr<CpuMapping>(new CpuMapping());
    m->base_ = base;
    m->length_ = length;
    m->data_ = static_cast<uint8_t*>(base) + p.offset;
    m->stride_ = p.stride;
    m->width_ = image.width;
    m->height_ = image.height;
    m->fourcc_ = fourcc;
    m->write_ = write;
    if (syncFd >= 0) {
        m->sync_fd_ = syncFd;
        dma_buf_sync s{};
        s.flags = DMA_BUF_SYNC_START | (write ? DMA_BUF_SYNC_RW : DMA_BUF_SYNC_READ);
        ioctl(syncFd, DMA_BUF_IOCTL_SYNC, &s);
    }
    return m;
}

CpuMapping::~CpuMapping() {
    if (sync_fd_ >= 0) {
        dma_buf_sync s{};
        s.flags = DMA_BUF_SYNC_END | (write_ ? DMA_BUF_SYNC_RW : DMA_BUF_SYNC_READ);
        ioctl(sync_fd_, DMA_BUF_IOCTL_SYNC, &s);
        ::close(sync_fd_);
    }
    if (base_) munmap(base_, length_);
}

uint32_t CpuMapping::argb(uint32_t x, uint32_t y) const {
    if (x >= width_ || y >= height_) return 0;
    uint32_t v;
    std::memcpy(&v, data_ + size_t(y) * stride_ + size_t(x) * 4, 4);
    switch (fourcc_) {
        case DRM_FORMAT_ARGB8888: return v;
        case DRM_FORMAT_XRGB8888: return v | 0xFF000000u;
        case DRM_FORMAT_ABGR8888:
        case DRM_FORMAT_XBGR8888: {
            uint32_t r = v & 0xFF, g = (v >> 8) & 0xFF, b = (v >> 16) & 0xFF;
            uint32_t a = fourcc_ == DRM_FORMAT_XBGR8888 ? 0xFF : v >> 24;
            return a << 24 | r << 16 | g << 8 | b;
        }
        default: return v;
    }
}

void CpuMapping::fill_rect(const Rect& r, uint32_t argb) {
    uint32_t v = argb;
    if (fourcc_ == DRM_FORMAT_ABGR8888 || fourcc_ == DRM_FORMAT_XBGR8888) {
        uint32_t a = argb >> 24, rr = (argb >> 16) & 0xFF, g = (argb >> 8) & 0xFF, b = argb & 0xFF;
        v = a << 24 | b << 16 | g << 8 | rr;
    }
    int32_t x0 = std::max(0, r.x), y0 = std::max(0, r.y);
    int32_t x1 = std::min<int32_t>(int32_t(width_), r.right()), y1 = std::min<int32_t>(int32_t(height_), r.bottom());
    for (int32_t y = y0; y < y1; ++y) {
        uint8_t* row = data_ + size_t(y) * stride_;
        for (int32_t x = x0; x < x1; ++x) std::memcpy(row + size_t(x) * 4, &v, 4);
    }
}

void CpuMapping::fill(uint32_t argb) { fill_rect(Rect{0, 0, int32_t(width_), int32_t(height_)}, argb); }

}  // namespace brocompositor::wl
