#include "../vivid_video_upscale.hpp"

#include <cstdio>

using wallpaper::video::Upscale;

int main()
{
    constexpr VkExtent2D hd { 1920, 1080 };
    constexpr VkRect2D wide { { 96, 0 }, { 1728, 1080 } };
    constexpr VkRect2D short_frame { { 0, 54 }, { 1920, 972 } };
    constexpr VkRect2D tall { { 0, 656 }, { 1080, 608 } };
    constexpr struct {
        int mode;
        VkExtent2D frame;
        VkRect2D crop;
        VkExtent2D draw;
        bool crop_input;
        VkExtent2D target;
    } cases[] {
        // Independent rounding would miss a column, lose a row or add a row.
        { Upscale::Easu, hd, wide, {1920, 1200}, true, {1920, 1200} },
        { Upscale::Rcas05, hd, wide, {1920, 1200}, true, {1920, 1200} },
        { Upscale::Nis20, hd, short_frame, {2160, 1092}, true, {2160, 1092} },
        { Upscale::Nis50, {1080, 1920}, tall, {1920, 1080}, true, {1920, 1080} },
        // Keep the complete input whenever the projected crop already fits,
        // when the draw exceeds the scaler's range, or for a different model.
        { Upscale::Nis80, hd, wide, {3200, 2000}, false, {3556, 2000} },
        { Upscale::Easu, hd, wide, {1440, 900}, false, hd },
        { Upscale::Nis0, hd, wide, {3840, 2400}, false, {3840, 2160} },
        { Upscale::Cunny3x12, hd, wide, {1920, 1200}, false, {3840, 2160} },
    };
    for (const auto& c : cases) {
        const auto [input, target] = compute_video_upscale_plan(c.mode, c.frame, c.crop, c.draw);
        const auto expected = c.crop_input ? c.crop : VkRect2D { {}, c.frame };
        if (input.offset.x != expected.offset.x || input.offset.y != expected.offset.y ||
            input.extent.width != expected.extent.width ||
            input.extent.height != expected.extent.height ||
            target.width != c.target.width || target.height != c.target.height) {
            std::fprintf(stderr, "Unexpected plan for mode %d, draw %ux%u\n",
                         c.mode, c.draw.width, c.draw.height);
            return 1;
        }
    }
}
