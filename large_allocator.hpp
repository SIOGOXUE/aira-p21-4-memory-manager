#pragma once

#include "allocator_stats.hpp"
#include "os_memory.hpp"

#include <cassert>
#include <cstddef>
#include <new>

#ifndef NDEBUG
#include <iostream>
#endif

class LargeAllocator
{
public:
    LargeAllocator() = default;

    ~LargeAllocator()
    {
        assert( !m_initialized && "destroy() must be called before destruction" );
    }

    LargeAllocator( const LargeAllocator& ) = delete;
    LargeAllocator& operator=( const LargeAllocator& ) = delete;

    void init()
    {
        assert( !m_initialized && "large allocator is already initialized" );
        m_initialized = true;
    }

    void destroy()
    {
        assert( m_initialized && "large allocator is not initialized" );
        assert( m_usedBlocks == 0 && "large OS block memory leak detected" );
        
        for ( LargeBlock* block = m_blocks; block != nullptr; )
        {
            LargeBlock* const next = block->next;
            os_memory::release( block, block->size );
            block = next;
        }
        m_blocks = nullptr;
        m_usedBlocks = 0;
        m_stats = AllocatorStats();

        m_initialized = false;
    }

    void* alloc( std::size_t size )
    {
        assert( m_initialized && "large allocator is not initialized" );
        assert( size > 0 );

        const std::size_t osSize = os_memory::alignUp( sizeof( LargeBlock ) + size, os_memory::pageSize() );
        LargeBlock* const block = static_cast<LargeBlock*>( os_memory::allocate( osSize ) );
        if ( block == nullptr )
            return nullptr;

        block->next = m_blocks;
        block->size = osSize;
        block->requestedSize = size;
        m_blocks = block;
        ++m_usedBlocks;
        ++m_stats.requests;
        m_stats.requestedBytes += size;
        return block + 1;
    }

    bool free( void* p )
    {
        assert( m_initialized && "large allocator is not initialized" );
        if ( p == nullptr )
            return false;

        for ( LargeBlock** link = &m_blocks; *link != nullptr; link = &( *link )->next )
        {
            LargeBlock* const block = *link;
            if ( p == static_cast<void*>( block + 1 ) )
            {
                *link = block->next;
                const std::size_t requestedSize = block->requestedSize;
                os_memory::release( block, block->size );
                --m_usedBlocks;
                ++m_stats.frees;
                m_stats.freedBytes += requestedSize;
                return true;
            }
        }
        return false;
    }

    std::size_t usedBlocks() const
    {
        return m_usedBlocks;
    }

    std::size_t freeBlocks() const
    {
        return 0;
    }

    AllocatorStats stats() const
    {
        return m_stats;
    }

    std::size_t osBlockCount() const
    {
        return m_usedBlocks;
    }

    std::size_t osBytes() const
    {
        std::size_t bytes = 0;
        for ( const LargeBlock* block = m_blocks; block != nullptr; block = block->next )
            bytes += block->size;
        return bytes;
    }

#ifndef NDEBUG
    void dumpStat() const
    {
        assert( m_initialized && "large allocator is not initialized" );
        std::size_t usedBytes = 0;
        for ( const LargeBlock* block = m_blocks; block != nullptr; block = block->next )
            usedBytes += block->requestedSize;

        std::cout << "  Large OS blocks (> 10 MiB):\n";
        std::cout << "    blocks: " << m_usedBlocks << " (" << usedBytes << " bytes)\n";
        std::cout << "    requests: " << m_stats.requests << " (" << m_stats.requestedBytes
                  << " bytes), frees: " << m_stats.frees << " (" << m_stats.freedBytes
                  << " bytes)\n";
    }

    void dumpBlocks() const
    {
        assert( m_initialized && "large allocator is not initialized" );
        for ( const LargeBlock* block = m_blocks; block != nullptr; block = block->next )
        {
            std::cout << "    " << static_cast<const void*>(
                             reinterpret_cast<const char*>( block ) + sizeof( LargeBlock ) )
                      << ' ' << block->requestedSize << " large OS\n";
        }
    }

    void dumpOsBlocks() const
    {
        assert( m_initialized && "large allocator is not initialized" );
        for ( const LargeBlock* block = m_blocks; block != nullptr; block = block->next )
        {
            std::cout << "    " << static_cast<const void*>( block ) << ' ' << block->size
                      << " large\n";
        }
    }
#endif

private:
    struct alignas( 8 ) LargeBlock
    {
        LargeBlock* next;
        std::size_t size;
        std::size_t requestedSize;
    };

private:
    bool m_initialized = false;
    LargeBlock* m_blocks = nullptr;
    std::size_t m_usedBlocks = 0;
    AllocatorStats m_stats;
};
