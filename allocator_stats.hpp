#pragma once

#include <cstddef>

struct AllocatorStats
{
    std::size_t requests = 0;
    std::size_t frees = 0;
    std::size_t requestedBytes = 0;
    std::size_t freedBytes = 0;
};

inline AllocatorStats operator+( const AllocatorStats& lhs, const AllocatorStats& rhs )
{
    return AllocatorStats{ lhs.requests + rhs.requests,
                           lhs.frees + rhs.frees,
                           lhs.requestedBytes + rhs.requestedBytes,
                           lhs.freedBytes + rhs.freedBytes };
}
