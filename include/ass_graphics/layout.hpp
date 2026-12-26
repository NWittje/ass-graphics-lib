#pragma once
#include "graphics.hpp"
#include "layout.h"
namespace ass::graphics
{
using Placement = ag_placement;
// Borrow the object only for the synchronous place call.
inline Placement placement(const Object &object, ag_rect bounds) noexcept
{
    return {object.handle(), bounds};
}
inline void place(std::span<const Placement> placements)
{
    check(ag_bounds_set_many(placements.data(), uint32_t(placements.size())));
}
} // namespace ass::graphics
