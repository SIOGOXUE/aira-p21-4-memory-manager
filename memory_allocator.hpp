#pragma once

#include "coalesce_allocator.hpp"
#include "fsa_allocator.hpp"
#include "large_allocator.hpp"

#include <cassert>
#include <cstddef>

#ifndef NDEBUG
#include <iostream>
#endif

class MemoryAllocator
{
public:
    MemoryAllocator()
        : m_initialized( false )
    {}

    virtual ~MemoryAllocator()
    {
        assert( !m_initialized && "destroy() must be called before destruction" );
    }

    MemoryAllocator( const MemoryAllocator& ) = delete;
    MemoryAllocator& operator=( const MemoryAllocator& ) = delete;

    virtual void init()
    {
        assert( !m_initialized && "already initialized" );
        m_fsa.init();
        m_coalesce.init();
        m_large.init();
        m_initialized = true;
    }

    virtual void destroy()
    {
        assert( m_initialized && "init() must be called first" );
        assert( usedBlocks() == 0 && "memory leak detected" );
        m_fsa.destroy();
        m_coalesce.destroy();
        m_large.destroy();
        m_initialized = false;
    }

    virtual void* alloc( std::size_t size )
    {
        assert( m_initialized && "init() must be called first" );
        if ( size == 0 )
            return nullptr;

        if ( size <= FsaAllocator::MAX_BLOCK_SIZE )
            return m_fsa.alloc( size );
        if ( size > LARGE_BLOCK_THRESHOLD )
            return m_large.alloc( size );
        return m_coalesce.alloc( size );
    }

    virtual void free( void* p )
    {
        assert( m_initialized && "init() must be called first" );
        if ( p == nullptr )
            return;

        if ( m_fsa.free( p ) || m_coalesce.free( p ) || m_large.free( p ) )
            return;
        assert( false && "pointer does not belong to this allocator" );
    }

#ifndef NDEBUG
    virtual void dumpStat() const
    {
        assert( m_initialized && "init() must be called first" );

        const AllocatorStats total = m_fsa.stats() + m_coalesce.stats() + m_large.stats();
        const std::size_t usedBlockCount = usedBlocks();
        const std::size_t freeBlockCount = freeBlocks();
        const std::size_t osBlockCount = m_fsa.osBlockCount() + m_coalesce.osBlockCount() +
                                         m_large.osBlockCount();
        const std::size_t osBytes = m_fsa.osBytes() + m_coalesce.osBytes() + m_large.osBytes();

        std::cout << "MemoryAllocator statistics\n";
        std::cout << "  requests: " << total.requests << " (" << total.requestedBytes
                  << " bytes), frees: " << total.frees << " (" << total.freedBytes
                  << " bytes)\n";
        std::cout << "  total blocks: " << usedBlockCount << " used, " << freeBlockCount
                  << " free\n";

        m_fsa.dumpStat();
        m_coalesce.dumpStat();
        m_large.dumpStat();

        std::cout << "  OS blocks: " << osBlockCount << " (" << osBytes << " bytes)\n";
        m_fsa.dumpOsBlocks();
        m_coalesce.dumpOsBlocks();
        m_large.dumpOsBlocks();
    }

    virtual void dumpBlocks() const
    {
        assert( m_initialized && "init() must be called first" );
        std::cout << "Allocated blocks: " << usedBlocks() << '\n';
        m_fsa.dumpBlocks();
        m_coalesce.dumpBlocks();
        m_large.dumpBlocks();
    }
#endif

private:
    static constexpr std::size_t LARGE_BLOCK_THRESHOLD = 10 * 1024 * 1024;

    std::size_t usedBlocks() const
    {
        return m_fsa.usedBlocks() + m_coalesce.usedBlocks() + m_large.usedBlocks();
    }

    std::size_t freeBlocks() const
    {
        return m_fsa.freeBlocks() + m_coalesce.freeBlocks();
    }

private:
    bool m_initialized;
    FsaAllocator m_fsa;
    CoalesceAllocator m_coalesce;
    LargeAllocator m_large;
};
