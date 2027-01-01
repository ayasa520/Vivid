#pragma once

#include "Video/Upscale.hpp"

#include <cstdint>

struct VideoUpscalePlan
{
    VkRect2D input;
    VkExtent2D target;
};

inline int32_t
project_video_edge(int32_t edge, uint32_t size, uint32_t target)
{
    return static_cast<int32_t>((int64_t(edge) * target + size / 2) / size);
}

inline VideoUpscalePlan
compute_video_upscale_plan(int mode, VkExtent2D frame, VkRect2D crop, VkExtent2D draw)
{
    using wallpaper::video::Upscale;
    const auto visible = crop.extent;
    const auto target = Upscale::Target(mode, frame,
        double(frame.width) * draw.width / visible.width,
        double(frame.height) * draw.height / visible.height);
    // Cover normally keeps the full image so the scaler sees neighbors beyond
    // the crop. Rounding the two projected edges independently can leave one
    // pixel too many or too few, forcing another resize across the whole draw.
    // Only FSR and NIS can instead reconstruct the visible input directly at
    // an arbitrary 1x to 2x draw size on each axis.
    if (mode >= Upscale::Easu && mode <= Upscale::Nis80 &&
        (visible.width != frame.width || visible.height != frame.height) &&
        draw.width >= visible.width && draw.width <= 2ull * visible.width &&
        draw.height >= visible.height && draw.height <= 2ull * visible.height) {
        const auto span = [](int32_t start, uint32_t length, uint32_t size, uint32_t output) {
            const auto end = start + static_cast<int32_t>(length);
            return static_cast<uint32_t>(project_video_edge(end, size, output) -
                                         project_video_edge(start, size, output));
        };
        if (span(crop.offset.x, visible.width, frame.width, target.width) != draw.width ||
            span(crop.offset.y, visible.height, frame.height, target.height) != draw.height)
            return { crop, draw };
    }
    return { { {}, frame }, target };
}
