#pragma once
#include "graphics.hpp"
#include "timing.h"
namespace ass::graphics
{
inline ag_display_timing timing(const Object &display)
{
    ag_display_timing result{sizeof(result), 1};
    check(ag_display_timing_get(display.handle(), &result));
    return result;
}
inline ag_display_timing_policy timing_policy(const Object &display)
{
    ag_display_timing_policy result{sizeof(result), 1};
    check(ag_display_timing_policy_get(display.handle(), &result));
    return result;
}
inline void timing_policy(const Object &display, ag_timing_mode mode, uint32_t interval)
{
    ag_display_timing_policy value{sizeof(value), 1, uint32_t(mode), interval};
    check(ag_display_timing_policy_set(display.handle(), &value));
}
} // namespace ass::graphics
