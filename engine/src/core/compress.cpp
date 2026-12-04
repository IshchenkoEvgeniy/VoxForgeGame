#include "core/compress.h"

#include <format>
#include <zstd.h>

namespace vf::compress {

std::string zstd_compress(std::string_view src, i32 level) {
    std::string out(ZSTD_compressBound(src.size()), '\0');
    ZSTD_CCtx* ctx = ZSTD_createCCtx();
    ZSTD_CCtx_setParameter(ctx, ZSTD_c_compressionLevel, level);
    ZSTD_CCtx_setParameter(ctx, ZSTD_c_checksumFlag, 1);
    ZSTD_CCtx_setParameter(ctx, ZSTD_c_contentSizeFlag, 1);
    const size_t n = ZSTD_compress2(ctx, out.data(), out.size(), src.data(), src.size());
    ZSTD_freeCCtx(ctx);
    out.resize(ZSTD_isError(n) ? 0 : n); // compressBound guarantees room: an error here is a bug
    return out;
}

bool zstd_decompress(std::string_view src, usize max_size, std::string* out, std::string* error) {
    const unsigned long long size = ZSTD_getFrameContentSize(src.data(), src.size());
    if (size == ZSTD_CONTENTSIZE_ERROR || size == ZSTD_CONTENTSIZE_UNKNOWN) {
        *error = "not a zstd frame (or a frame without content size)";
        return false;
    }
    if (size > max_size) {
        *error = std::format("compressed data expands to {} bytes, the limit is {}", size, max_size);
        return false;
    }
    out->resize(static_cast<usize>(size));
    const size_t n = ZSTD_decompress(out->data(), out->size(), src.data(), src.size());
    if (ZSTD_isError(n) || n != size) {
        *error = std::format("corrupt compressed data: {}",
                             ZSTD_isError(n) ? ZSTD_getErrorName(n) : "size mismatch");
        return false;
    }
    return true;
}

} // namespace vf::compress
